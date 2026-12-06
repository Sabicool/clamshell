#include "ui.h"

#include <algorithm>
#include <cmath>

namespace anki::ui {

const Theme& theme(bool night) {
    static const Theme day = {
        rgba(0xf4, 0xf4, 0xf6), rgba(0xff, 0xff, 0xff), rgba(0x20, 0x22, 0x28), rgba(0x75, 0x78, 0x80),
        rgba(0x2f, 0x6f, 0xe0), rgba(0xff, 0xff, 0xff), rgba(0xdd, 0xdf, 0xe4),
        rgba(0x1e, 0x66, 0xf5), rgba(0xd2, 0x0f, 0x39), rgba(0x40, 0xa0, 0x2b),
        rgba(0xd9, 0x3b, 0x3b), rgba(0x8a, 0x8f, 0x99), rgba(0x2e, 0x9e, 0x4f), rgba(0x2f, 0x6f, 0xe0)};
    static const Theme dark = {
        rgba(0x1e, 0x1f, 0x24), rgba(0x2a, 0x2c, 0x33), rgba(0xe8, 0xe8, 0xea), rgba(0x9a, 0x9d, 0xa6),
        rgba(0x4f, 0x8c, 0xf5), rgba(0xff, 0xff, 0xff), rgba(0x3a, 0x3d, 0x46),
        rgba(0x7c, 0xb7, 0xff), rgba(0xff, 0x6b, 0x81), rgba(0x8b, 0xd5, 0x6a),
        rgba(0xd9, 0x4c, 0x4c), rgba(0x6f, 0x74, 0x7f), rgba(0x37, 0xa8, 0x5b), rgba(0x4f, 0x8c, 0xf5)};
    static Theme day_x = day, dark_x = dark;
    return night ? dark_x : day_x;
}

void set_accent(uint32_t day_accent, uint32_t night_accent) {
    // theme() hands out these copies: change them in place
    Theme& d = const_cast<Theme&>(theme(false));
    Theme& n = const_cast<Theme&>(theme(true));
    d.accent = day_accent ? day_accent : rgba(0x2f, 0x6f, 0xe0);
    n.accent = night_accent ? night_accent : rgba(0x4f, 0x8c, 0xf5);
}

void text(Canvas& c, FontLib& f, float x, float y, const std::string& s, float px, uint32_t col, FaceId face) {
    f.draw(c, face, px, x, y, s.c_str(), col);
}

float text_w(FontLib& f, const std::string& s, float px, FaceId face) { return f.text_width(face, px, s.c_str()); }

void text_centered(Canvas& c, FontLib& f, const Rect& r, const std::string& s, float px, uint32_t col, FaceId face) {
    float w = text_w(f, s, px, face);
    FontMetricsPx m = f.metrics(face, px);
    float x = r.x + (r.w - w) / 2;
    float y = r.y + (r.h - (m.ascent + m.descent)) / 2;
    text(c, f, x, y, s, px, col, face);
}

std::string fit(FontLib& f, const std::string& s, float px, float max_w, FaceId face) {
    if (text_w(f, s, px, face) <= max_w) return s;
    std::string t = s;
    while (!t.empty()) {
        // drop one UTF-8 code point from the end
        do t.pop_back();
        while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80);
        if (text_w(f, t + "…", px, face) <= max_w) return t + "…";
    }
    return "…";
}

std::vector<std::string> wrap(FontLib& f, const std::string& s, float px, float max_w, FaceId face) {
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= s.size()) {
        size_t nl = s.find('\n', start);
        std::string para = s.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        std::string line;
        size_t i = 0;
        while (i < para.size()) {
            size_t sp = para.find(' ', i);
            std::string word = para.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
            std::string cand = line.empty() ? word : line + " " + word;
            if (!line.empty() && text_w(f, cand, px, face) > max_w) {
                lines.push_back(line);
                line = word;
            } else {
                line = cand;
            }
            if (sp == std::string::npos) break;
            i = sp + 1;
        }
        lines.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    return lines;
}

float paragraph(Canvas& c, FontLib& f, float x, float y, float max_w, const std::string& s, float px, uint32_t col,
                FaceId face, float line_h) {
    for (auto& l : wrap(f, s, px, max_w, face)) {
        text(c, f, x, y, l, px, col, face);
        y += px * line_h;
    }
    return y;
}

namespace {
Press g_press;
struct Drawn {
    Button b;
    bool night, pressed;
    uint32_t bg;  // what's around it, to clear it with
};
std::vector<Drawn> g_drawn;

uint32_t shade(uint32_t c, float k) {  // k < 1 darker, > 1 lighter (towards white)
    int r = (c >> 16) & 0xFF, g = (c >> 8) & 0xFF, b = c & 0xFF;
    auto f = [&](int v) {
        float o = k <= 1 ? v * k : v + (255 - v) * (k - 1);
        return (uint8_t)std::clamp((int)std::lround(o), 0, 255);
    };
    return rgba(f(r), f(g), f(b), (c >> 24) & 0xFF);
}

uint32_t mix(uint32_t a, uint32_t b, float k) {
    auto ch = [&](int s) {
        float x = ((a >> s) & 0xFF) * (1 - k) + ((b >> s) & 0xFF) * k;
        return (uint32_t)std::lround(x) << s;  // alpha too, for the gloss
    };
    return ch(24) | ch(16) | ch(8) | ch(0);
}

// a rounded rectangle shaded from `top` to `bot`
void gradient_round_rect(Canvas& c, int x, int y, int w, int h, int radius, uint32_t top, uint32_t bot) {
    radius = std::min(radius, std::min(w, h) / 2);
    for (int yy = 0; yy < h; yy++) {
        int inset = 0;
        int dy = yy < radius ? radius - yy : (yy >= h - radius ? yy - (h - radius - 1) : 0);
        if (dy > 0) inset = radius - (int)std::lround(std::sqrt((double)radius * radius - (double)dy * dy));
        c.fill_rect(x + inset, y + yy, w - 2 * inset, 1, mix(top, bot, h > 1 ? yy / (float)(h - 1) : 0));
    }
}

bool is_pressed(const Button& b) {
    if (!g_press.on) return false;
    if (g_press.touching && b.r.contains(g_press.tx, g_press.ty)) return true;
    return !b.hint.empty() && std::find(g_press.hints.begin(), g_press.hints.end(), b.hint) != g_press.hints.end();
}

void draw_button(Canvas& c, FontLib& f, const Button& b, bool night, bool down) {
    const Theme& t = theme(night);
    uint32_t col = b.color ? b.color : t.accent;
    const int lip = 3;  // the darker edge under a raised button
    Rect r = b.r;
    if (down) r.y += lip - 1;
    if (!down) {
        c.fill_round_rect(r.x, r.y + lip + 1, r.w, r.h, 9, rgba(0, 0, 0, night ? 70 : 35));  // shadow
        c.fill_round_rect(r.x, r.y + lip, r.w, r.h, 9, shade(col, 0.68f));                  // lip
    } else {
        c.fill_round_rect(r.x, r.y + 1, r.w, r.h, 9, shade(col, 0.6f));
    }
    c.fill_round_rect(r.x, r.y, r.w, r.h, 9, shade(col, 0.55f));  // outline
    if (!down) {
        gradient_round_rect(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 8, shade(col, 1.22f), col);
        // gloss on the upper half, and a thin highlight along the top edge
        gradient_round_rect(c, r.x + 2, r.y + 2, r.w - 4, (r.h - 4) / 2, 7, rgba(255, 255, 255, 70),
                            rgba(255, 255, 255, 18));
        c.fill_rect(r.x + 9, r.y + 1, r.w - 18, 1, rgba(255, 255, 255, 110));
    } else {
        gradient_round_rect(c, r.x + 1, r.y + 1, r.w - 2, r.h - 2, 8, shade(col, 0.78f), shade(col, 0.9f));
    }
    bool has_sub = !b.sub.empty();
    Rect main = r;
    if (has_sub) {
        main.h = r.h * 6 / 10;
        main.y += r.h / 10;
    }
    // embossed: a faint shadow under the label
    Rect sh = main;
    sh.y += 1;
    text_centered(c, f, sh, b.label, has_sub ? 15 : 16, rgba(0, 0, 0, 60), FACE_SANS_BOLD);
    text_centered(c, f, main, b.label, has_sub ? 15 : 16, t.accent_text, FACE_SANS_BOLD);
    if (has_sub) {
        Rect sub{r.x, r.y + r.h * 6 / 10, r.w, r.h * 3 / 10};
        text_centered(c, f, sub, b.sub, 13, rgba(255, 255, 255, 220));
    }
    if (!b.hint.empty()) {
        // the console's own button glyphs: a white disc for A B X Y L R, a pill for the rest
        uint32_t ink = shade(col, 0.8f);
        if (b.hint.size() == 1) {
            bool narrow = r.w < 100;  // the rating buttons: keep clear of the label
            int rad = narrow ? 6 : 8, cx = r.x + rad + 4, cy = r.y + rad + 4;
            float px = narrow ? 9.0f : 11.0f;
            c.fill_circle(cx, cy + 1, rad, rgba(0, 0, 0, 50));
            c.fill_circle(cx, cy, rad, rgba(255, 255, 255, 235));
            float w = text_w(f, b.hint, px, FACE_SANS_BOLD);
            text(c, f, cx - w / 2, cy - px * 0.62f, b.hint, px, ink, FACE_SANS_BOLD);
        } else {
            float w = text_w(f, b.hint, 10, FACE_SANS_BOLD) + 10;
            c.fill_round_rect(r.x + 5, r.y + 6, (int)w, 15, 7, rgba(0, 0, 0, 50));
            c.fill_round_rect(r.x + 5, r.y + 5, (int)w, 15, 7, rgba(255, 255, 255, 235));
            text(c, f, r.x + 10, r.y + 6, b.hint, 10, ink, FACE_SANS_BOLD);
        }
    }
}
}  // namespace

void button(Canvas& c, FontLib& f, const Button& b, bool night) {
    // the background just outside its corner, for redrawing it on a press
    int bx = std::clamp(b.r.x, 0, c.width() - 1), by = std::clamp(b.r.y, 0, c.height() - 1);
    Drawn d{b, night, is_pressed(b), c.get(bx, by)};
    draw_button(c, f, b, night, d.pressed);
    g_drawn.push_back(d);
}

void set_press(const Press& p) { g_press = p; }
void begin_buttons() { g_drawn.clear(); }

bool update_pressed(Canvas& c, FontLib& f, Button* began) {
    bool any = false;
    for (auto& d : g_drawn) {
        bool now = is_pressed(d.b);
        if (now == d.pressed) continue;
        d.pressed = now;
        if (now && began && !any) *began = d.b;
        c.fill_rect(d.b.r.x, d.b.r.y, d.b.r.w, d.b.r.h + 5, d.bg);
        draw_button(c, f, d.b, d.night, now);
        any = true;
    }
    return any;
}

bool hit(const Rect& r, int x, int y) { return r.contains(x, y); }

}  // namespace anki::ui
