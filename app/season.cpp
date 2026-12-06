#include "season.h"

#include <algorithm>
#include <cmath>

namespace anki {

namespace {

const float PI = 3.1415927f;

// Blends col (its alpha scaled by a, 0..255) onto c at x, y, but only where the
// screen without particles (base) shows `only`: particles pass behind things.
inline void plot(Canvas& c, const Canvas* base, uint32_t only, int x, int y, uint32_t col, int a) {
    if (x < 0 || y < 0 || x >= c.width() || y >= c.height() || a <= 0) return;
    if (base && base->get(x, y) != only) return;
    a = a * (int)(col >> 24) / 255;
    uint32_t* d = c.data() + (size_t)y * c.width() + x;
    uint32_t p = *d;
    uint32_t rb = (((p & 0xFF00FF) * (256 - a) + (col & 0xFF00FF) * a) >> 8) & 0xFF00FF;
    uint32_t g = (((p & 0xFF00) * (256 - a) + (col & 0xFF00) * a) >> 8) & 0xFF00;
    *d = 0xFF000000u | rb | g;
}

void disc(Canvas& c, const Canvas* base, uint32_t only, float cx, float cy, float rx, float ry, uint32_t col, int a) {
    int x0 = (int)std::floor(cx - rx), x1 = (int)std::ceil(cx + rx);
    int y0 = (int)std::floor(cy - ry), y1 = (int)std::ceil(cy + ry);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            float dx = (x + 0.5f - cx) / std::max(rx, 0.5f), dy = (y + 0.5f - cy) / std::max(ry, 0.5f);
            float d = dx * dx + dy * dy;
            if (d <= 1) plot(c, base, only, x, y, col, d > 0.6f ? a * 3 / 5 : a);
        }
}

void line(Canvas& c, float x0, float y0, float x1, float y1, uint32_t col, int a) {
    int n = (int)std::ceil(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
    for (int i = 0; i <= n; i++) {
        float k = i / (float)n;
        plot(c, nullptr, 0, (int)std::lround(x0 + (x1 - x0) * k), (int)std::lround(y0 + (y1 - y0) * k), col, a);
    }
}

uint32_t snow_col(bool night, int i) {
    if (night) return i % 3 ? rgba(0xff, 0xff, 0xff) : rgba(0xcf, 0xe2, 0xf5);
    return i % 3 ? rgba(0x9d, 0xb7, 0xd5) : rgba(0x7f, 0xa3, 0xcc);
}

const char* const BAT_UP[] = {"x.......x", ".xx...xx.", "...xxx...", "....x...."};
const char* const BAT_DOWN[] = {"...xxx...", ".xxxxxxx.", "xx..x..xx", "x.......x"};

}  // namespace

const std::vector<SeasonTheme>& season_themes() {
    static const std::vector<SeasonTheme> list = {
        {"off", "Off", Fx::None, Icon::None, 0, 0, {0, 0, 0, 0}, false},
        {"seasonal", "Seasonal", Fx::None, Icon::None, 0, 0, {0, 0, 0, 0}, false},
        {"spring", "Spring", Fx::Petals, Icon::Blossom, rgba(0xc2, 0x47, 0x7f), rgba(0xd9, 0x6a, 0x9c),
         {rgba(0xe9, 0x8f, 0xb0), rgba(0xd9, 0x73, 0x9c), rgba(0xf0, 0xa8, 0xc4), rgba(0x8c, 0xc0, 0x6b)}, false},
        {"summer", "Summer", Fx::Fireflies, Icon::Sun, rgba(0xc2, 0x6a, 0x12), rgba(0xe0, 0x8f, 0x32),
         {rgba(0xf0, 0xb4, 0x29), rgba(0xe8, 0x96, 0x2a), rgba(0xf5, 0xc5, 0x42), rgba(0x2b, 0xb6, 0xd9)}, false},
        {"autumn", "Autumn", Fx::Leaves, Icon::Leaf, rgba(0xb0, 0x52, 0x26), rgba(0xd2, 0x74, 0x3c),
         {rgba(0xd9, 0x76, 0x2b), rgba(0xb8, 0x44, 0x2c), rgba(0x9a, 0x6a, 0x2f), rgba(0xd9, 0xa6, 0x2b)}, false},
        {"winter", "Winter", Fx::Snow, Icon::Snowflake, rgba(0x35, 0x72, 0xa5), rgba(0x5f, 0x9c, 0xd0),
         {rgba(0x9d, 0xb7, 0xd5), rgba(0x5f, 0x9c, 0xd0), rgba(0x35, 0x72, 0xa5), rgba(0xb9, 0xcd, 0xe3)}, false},
        {"christmas", "Christmas", Fx::Snow, Icon::Tree, rgba(0xb8, 0x32, 0x2a), rgba(0xd9, 0x52, 0x45),
         {rgba(0xc0, 0x39, 0x2b), rgba(0x2e, 0x8b, 0x57), rgba(0xd4, 0xaf, 0x37), rgba(0x7f, 0xa3, 0xcc)}, true},
        {"new-year", "New Year", Fx::Fireworks, Icon::Firework, rgba(0x6c, 0x4b, 0xd1), rgba(0x7d, 0x62, 0xe0),
         {rgba(0xf2, 0xc1, 0x2e), rgba(0xe8, 0x6a, 0xd0), rgba(0x2b, 0xb6, 0xd9), rgba(0xe8, 0x4b, 0x4b)}, false},
        {"halloween", "Halloween", Fx::Bats, Icon::Pumpkin, rgba(0xc8, 0x5a, 0x17), rgba(0xf0, 0x8a, 0x3c),
         {rgba(0xf0, 0x8a, 0x3c), rgba(0x8a, 0x4f, 0xd1), rgba(0x6c, 0xbf, 0x3a), rgba(0x3a, 0x2f, 0x45)}, false},
    };
    return list;
}

static const SeasonTheme* find_theme(const std::string& id) {
    for (auto& t : season_themes())
        if (id == t.id) return &t;
    return nullptr;
}

// Christmas in the southern hemisphere is in summer: red and gold blossoms
// (Christmas bush, pōhutukawa) drift down instead of snow, under the same lights
static const SeasonTheme SUMMER_CHRISTMAS = {
    "christmas", "Summer Christmas", Fx::Petals, Icon::Tree, rgba(0xb8, 0x32, 0x2a), rgba(0xd9, 0x52, 0x45),
    {rgba(0xc8, 0x36, 0x2b), rgba(0xa8, 0x23, 0x1c), rgba(0xe0, 0xb0, 0x3a), rgba(0x2e, 0x8b, 0x57)}, true};

static const SeasonTheme* for_hemisphere(const SeasonTheme* t, bool southern) {
    if (southern && t && std::string(t->id) == "christmas") return &SUMMER_CHRISTMAS;
    return t;
}

const SeasonTheme* resolve_theme(const std::string& id, bool southern, int month, int day) {
    if (id != "seasonal") {
        const SeasonTheme* t = find_theme(id);
        return t && t->fx != Fx::None ? for_hemisphere(t, southern) : nullptr;
    }
    if ((month == 12 && day == 31) || (month == 1 && day == 1)) return find_theme("new-year");
    if (month == 10 && day >= 25) return find_theme("halloween");
    if (month == 12 && day <= 26) return for_hemisphere(find_theme("christmas"), southern);
    int m = southern ? (month + 5) % 12 + 1 : month;  // the northern month with the same season
    if (m >= 3 && m <= 5) return find_theme("spring");
    if (m >= 6 && m <= 8) return find_theme("summer");
    if (m >= 9 && m <= 11) return find_theme("autumn");
    return find_theme("winter");
}

void draw_icon(Canvas& c, Icon icon, int cx, int cy, bool night, uint8_t alpha) {
    int a = alpha;
    switch (icon) {
        case Icon::None: break;
        case Icon::Snowflake: {
            uint32_t col = night ? rgba(0xcf, 0xe2, 0xf5) : rgba(0x4f, 0x8a, 0xc0);
            for (int i = 0; i < 3; i++) {
                float ang = i * PI / 3 + PI / 2;
                float dx = std::cos(ang) * 6, dy = std::sin(ang) * 6;
                line(c, cx - dx, cy - dy, cx + dx, cy + dy, col, a);
                for (int s : {-1, 1}) {  // little branches near each tip
                    float tx = cx + s * dx * 0.6f, ty = cy + s * dy * 0.6f;
                    float bx = std::cos(ang + 0.7f) * 2.2f, by = std::sin(ang + 0.7f) * 2.2f;
                    float bx2 = std::cos(ang - 0.7f) * 2.2f, by2 = std::sin(ang - 0.7f) * 2.2f;
                    line(c, tx, ty, tx + s * bx, ty + s * by, col, a);
                    line(c, tx, ty, tx + s * bx2, ty + s * by2, col, a);
                }
            }
            break;
        }
        case Icon::Leaf: {
            uint32_t col = rgba(0xd2, 0x6a, 0x2a), vein = rgba(0x8a, 0x3e, 0x16);
            for (int y = -6; y <= 6; y++)
                for (int x = -6; x <= 6; x++) {
                    // a leaf along the diagonal: an ellipse in rotated coordinates
                    float u = (x + y) * 0.7071f, v = (x - y) * 0.7071f;
                    if ((u * u) / 36.0f + (v * v) / 9.0f <= 1) plot(c, nullptr, 0, cx + x, cy + y, col, a);
                }
            line(c, cx - 5, cy + 5, cx + 4, cy - 4, vein, a);
            break;
        }
        case Icon::Blossom: {
            uint32_t petal = rgba(0xf0, 0x8f, 0xb4), mid = rgba(0xf2, 0xc1, 0x2e);
            for (int i = 0; i < 5; i++) {
                float ang = i * 2 * PI / 5 - PI / 2;
                disc(c, nullptr, 0, cx + 0.5f + std::cos(ang) * 3.4f, cy + 0.5f + std::sin(ang) * 3.4f, 2.7f, 2.7f,
                     petal, a);
            }
            disc(c, nullptr, 0, cx + 0.5f, cy + 0.5f, 1.6f, 1.6f, mid, a);
            break;
        }
        case Icon::Sun: {
            uint32_t col = rgba(0xf0, 0xa8, 0x20);
            disc(c, nullptr, 0, cx + 0.5f, cy + 0.5f, 3.5f, 3.5f, col, a);
            for (int i = 0; i < 8; i++) {
                float ang = i * PI / 4;
                line(c, cx + std::cos(ang) * 5, cy + std::sin(ang) * 5, cx + std::cos(ang) * 7,
                     cy + std::sin(ang) * 7, col, a);
            }
            break;
        }
        case Icon::Tree: {
            uint32_t green = rgba(0x2e, 0x8b, 0x57), trunk = rgba(0x8a, 0x5a, 0x2b), star = rgba(0xf2, 0xc1, 0x2e);
            for (int y = -4; y <= 4; y++) {
                int half = (y + 5) * 6 / 9;
                for (int x = -half; x <= half; x++) plot(c, nullptr, 0, cx + x, cy + y, green, a);
            }
            for (int y = 5; y <= 6; y++)
                for (int x = -1; x <= 1; x++) plot(c, nullptr, 0, cx + x, cy + y, trunk, a);
            plot(c, nullptr, 0, cx, cy - 6, star, a);
            plot(c, nullptr, 0, cx - 1, cy - 5, star, a);
            plot(c, nullptr, 0, cx + 1, cy - 5, star, a);
            plot(c, nullptr, 0, cx, cy - 5, star, a);
            plot(c, nullptr, 0, cx - 2, cy + 1, rgba(0xe0, 0x40, 0x40), a);
            plot(c, nullptr, 0, cx + 2, cy - 1, rgba(0xf2, 0xc1, 0x2e), a);
            plot(c, nullptr, 0, cx + 1, cy + 3, rgba(0x40, 0x90, 0xe0), a);
            break;
        }
        case Icon::Firework: {
            const uint32_t cols[] = {rgba(0xf2, 0xc1, 0x2e), rgba(0xe8, 0x6a, 0xd0), rgba(0x2b, 0xb6, 0xd9)};
            for (int i = 0; i < 12; i++) {
                float ang = i * PI / 6;
                line(c, cx + std::cos(ang) * 2.5f, cy + std::sin(ang) * 2.5f, cx + std::cos(ang) * 6.5f,
                     cy + std::sin(ang) * 6.5f, cols[i % 3], a);
            }
            break;
        }
        case Icon::Pumpkin: {
            uint32_t orange = rgba(0xe8, 0x7a, 0x1e), dark = rgba(0xb8, 0x56, 0x10), stem = rgba(0x4a, 0x7a, 0x2a);
            disc(c, nullptr, 0, cx - 1.5f, cy + 1.5f, 3.5f, 4.5f, orange, a);
            disc(c, nullptr, 0, cx + 2.5f, cy + 1.5f, 3.5f, 4.5f, orange, a);
            disc(c, nullptr, 0, cx + 0.5f, cy + 1.5f, 3.0f, 4.8f, dark, a);
            disc(c, nullptr, 0, cx + 0.5f, cy + 1.5f, 2.2f, 4.6f, orange, a);
            for (int y = -5; y <= -3; y++) plot(c, nullptr, 0, cx + (y == -5 ? 1 : 0), cy + y, stem, a);
            break;
        }
    }
}

// ---------------------------------------------------------------- particles

float Particles::rnd() {
    seed_ ^= seed_ << 13;
    seed_ ^= seed_ >> 17;
    seed_ ^= seed_ << 5;
    return (seed_ & 0xFFFFFF) / (float)0x1000000;
}

void Particles::start(const SeasonTheme* theme, bool night, int w, int h) {
    theme_ = theme;
    fx_ = theme ? theme->fx : Fx::None;
    night_ = night;
    w_ = w;
    h_ = h;
    ps_.clear();
    patches_.clear();
    last_ms_ = -1;
    t_ = 0;
    int n = 0;
    switch (fx_) {
        case Fx::Snow: n = theme->lights ? 26 : 38; break;
        case Fx::Leaves: n = 12; break;
        case Fx::Petals: n = 16; break;
        case Fx::Fireflies: n = 11; break;
        case Fx::Bats: n = 5; break;
        default: break;
    }
    ps_.resize(n);
    for (auto& p : ps_) respawn(p, true);
    next_burst_ms_ = 0;
}

void Particles::respawn(P& p, bool anywhere) {
    p.phase = rnd() * 2 * PI;
    p.life = 1;
    switch (fx_) {
        case Fx::Snow:
            p.x = rnd() * w_;
            p.y = anywhere ? rnd() * h_ : -4;
            p.size = rnd() < 0.3f ? 2 : 1;
            p.vy = (p.size == 2 ? 16 : 10) + rnd() * 10;
            p.vx = 0;
            p.col = snow_col(night_, (int)(rnd() * 3));
            break;
        case Fx::Leaves:
        case Fx::Petals:
            p.x = anywhere ? rnd() * w_ : rnd() * (w_ + 60) - 60;
            p.y = anywhere ? rnd() * h_ : -6;
            p.vy = (fx_ == Fx::Leaves ? 16 : 11) + rnd() * 10;
            p.vx = 5 + rnd() * 10;
            p.size = fx_ == Fx::Leaves ? 3.2f + rnd() * 1.4f : 1.8f + rnd() * 0.8f;
            p.col = theme_->colours[(int)(rnd() * (fx_ == Fx::Leaves ? 4 : 3))];
            break;
        case Fx::Fireflies:
            p.x = rnd() * w_;
            p.y = 30 + rnd() * (h_ - 40);
            p.vx = (rnd() - 0.5f) * 14;
            p.vy = (rnd() - 0.5f) * 10;
            p.size = 1;
            p.col = night_ ? rgba(0xdc, 0xf0, 0x6e) : rnd() < 0.5f ? rgba(0xe8, 0x9a, 0x1a) : rgba(0xd9, 0x80, 0x10);
            break;
        case Fx::Bats: {
            bool left = rnd() < 0.5f;
            p.x = anywhere ? rnd() * w_ : left ? -12 : w_ + 12;
            p.y = 40 + rnd() * (h_ - 70);
            p.vx = (left ? 1 : -1) * (28 + rnd() * 22);
            p.vy = 0;
            p.size = 1;
            p.col = night_ ? rgba(0xb9, 0xa6, 0xd6) : rgba(0x3a, 0x2f, 0x45);
            break;
        }
        default: break;
    }
}

void Particles::burst() {
    float cx = 50 + rnd() * (w_ - 100), cy = 50 + rnd() * 90;
    uint32_t col = theme_->colours[(int)(rnd() * 4)];
    int n = 28;
    for (int i = 0; i < n; i++) {
        P p;
        float ang = i * 2 * PI / n + rnd() * 0.2f;
        float speed = 55 + rnd() * 25;
        p.x = cx;
        p.y = cy;
        p.vx = std::cos(ang) * speed;
        p.vy = std::sin(ang) * speed;
        p.life = 1;
        p.size = 1;
        p.phase = 0;
        p.col = i % 5 == 0 ? rgba(0xff, 0xf0, 0xc0) : col;
        ps_.push_back(p);
    }
}

bool Particles::step(int64_t ms) {
    if (fx_ == Fx::None) return false;
    if (last_ms_ >= 0 && ms - last_ms_ < 33) return false;  // about 30 frames a second
    float dt = last_ms_ < 0 ? 0 : std::min<int64_t>(ms - last_ms_, 100) / 1000.0f;
    last_ms_ = ms;
    t_ += dt;
    switch (fx_) {
        case Fx::Snow:
            for (auto& p : ps_) {
                p.y += p.vy * dt;
                p.x += std::cos(t_ * 0.9f + p.phase) * 6 * dt;
                if (p.y > h_ + 3) respawn(p, false);
                if (p.x < -3) p.x += w_ + 6;
                if (p.x > w_ + 3) p.x -= w_ + 6;
            }
            break;
        case Fx::Leaves:
        case Fx::Petals:
            for (auto& p : ps_) {
                p.y += p.vy * dt;
                p.x += (p.vx + std::sin(t_ * 1.3f + p.phase) * 14) * dt;
                if (p.y > h_ + 6 || p.x > w_ + 8) respawn(p, false);
            }
            break;
        case Fx::Fireflies:
            for (auto& p : ps_) {
                // wander: turn a little each frame
                float turn = (rnd() - 0.5f) * 3 * dt;
                float c = std::cos(turn), s = std::sin(turn);
                float vx = p.vx * c - p.vy * s, vy = p.vx * s + p.vy * c;
                p.vx = vx, p.vy = vy;
                p.x += p.vx * dt;
                p.y += p.vy * dt;
                if (p.x < 0 || p.x > w_) p.vx = -p.vx;
                if (p.y < 28 || p.y > h_ - 4) p.vy = -p.vy;
            }
            break;
        case Fx::Bats:
            for (auto& p : ps_) {
                p.x += p.vx * dt;
                p.y += std::sin(t_ * 2.4f + p.phase) * 10 * dt;
                if (p.x < -20 || p.x > w_ + 20) respawn(p, false);
            }
            break;
        case Fx::Fireworks:
            if (ms >= next_burst_ms_) {
                burst();
                next_burst_ms_ = ms + 900 + (int64_t)(rnd() * 800);
            }
            for (auto& p : ps_) {
                p.x += p.vx * dt;
                p.y += p.vy * dt;
                p.vx *= 1 - 1.2f * dt;
                p.vy = p.vy * (1 - 1.2f * dt) + 22 * dt;
                p.life -= dt / 1.4f;
            }
            ps_.erase(std::remove_if(ps_.begin(), ps_.end(), [](const P& p) { return p.life <= 0; }), ps_.end());
            break;
        default: break;
    }
    return true;
}

void Particles::draw(Canvas& top, const Canvas& base, uint32_t bg) {
    if (fx_ == Fx::None) return;
    // last frame's particles: repaint those patches as the screen was
    for (const Rect& r0 : patches_) {
        Rect r = r0.intersect({0, 0, top.width(), top.height()});
        for (int y = r.y; y < r.bottom(); y++)
            std::copy(base.data() + (size_t)y * base.width() + r.x, base.data() + (size_t)y * base.width() + r.right(),
                      top.data() + (size_t)y * top.width() + r.x);
    }
    patches_.clear();
    auto patch = [&](float x, float y, int r) {
        patches_.push_back({(int)std::floor(x) - r, (int)std::floor(y) - r, 2 * r + 2, 2 * r + 2});
    };
    if (theme_ && theme_->lights) {
        // fairy lights along the top of the header, behind its text
        uint32_t panel = base.get(0, 0);
        const uint32_t cols[] = {rgba(0xe0, 0x40, 0x40), rgba(0x30, 0xa0, 0x50), rgba(0xf2, 0xc1, 0x2e),
                                 rgba(0x40, 0x90, 0xe0)};
        uint32_t wire = night_ ? rgba(0x70, 0x74, 0x7c) : rgba(0x50, 0x6a, 0x50);
        const int gap = 20;
        for (int x = 0; x < top.width(); x++) {
            float k = (x % gap) / (float)gap;
            plot(top, &base, panel, x, (int)std::lround(1 + 2.5f * std::sin(PI * k)), wire, 200);
        }
        for (int i = 0, x = gap / 2; x < top.width(); i++, x += gap) {
            float tw = 0.55f + 0.45f * std::sin(t_ * 2.2f + i * 1.7f);
            disc(top, &base, panel, x + 0.5f, 6.5f, 1.8f, 2.4f, cols[i % 4], (int)(255 * tw));
        }
        patches_.push_back({0, 0, top.width(), 10});
    }
    for (auto& p : ps_) {
        switch (fx_) {
            case Fx::Snow: {
                int x = (int)std::lround(p.x), y = (int)std::lround(p.y);
                plot(top, &base, bg, x, y, p.col, 255);
                int arm = (int)p.size;
                for (int d = 1; d <= arm; d++) {
                    int a = d == 1 ? 170 : 110;
                    plot(top, &base, bg, x - d, y, p.col, a);
                    plot(top, &base, bg, x + d, y, p.col, a);
                    plot(top, &base, bg, x, y - d, p.col, a);
                    plot(top, &base, bg, x, y + d, p.col, a);
                }
                if (arm == 2)
                    for (int s : {-1, 1}) {
                        plot(top, &base, bg, x - 1, y + s, p.col, 90);
                        plot(top, &base, bg, x + 1, y + s, p.col, 90);
                    }
                patch(p.x, p.y, 3);
                break;
            }
            case Fx::Leaves:
            case Fx::Petals: {
                float spin = std::fabs(std::cos(t_ * (fx_ == Fx::Leaves ? 2.2f : 1.6f) + p.phase));
                float rx = 0.6f + p.size * spin, ry = fx_ == Fx::Leaves ? p.size * 0.65f : p.size * 0.6f;
                disc(top, &base, bg, p.x, p.y, rx, ry, p.col, 235);
                patch(p.x, p.y, (int)std::ceil(p.size) + 2);
                break;
            }
            case Fx::Fireflies: {
                float glow = 0.35f + 0.65f * std::max(0.0f, std::sin(t_ * 1.7f + p.phase));
                // by day a warm glint, by night a glow
                disc(top, &base, bg, p.x, p.y, 3.6f, 3.6f, p.col, (int)((night_ ? 70 : 110) * glow));
                disc(top, &base, bg, p.x, p.y, 1.8f, 1.8f, p.col, (int)(255 * glow));
                patch(p.x, p.y, 5);
                break;
            }
            case Fx::Bats: {
                bool up = std::sin(t_ * 14 + p.phase) > 0;
                const char* const* rows = up ? BAT_UP : BAT_DOWN;
                int x0 = (int)std::lround(p.x) - 4, y0 = (int)std::lround(p.y) - 2;
                for (int r = 0; r < 4; r++)
                    for (int cidx = 0; cidx < 9; cidx++)
                        if (rows[r][cidx] == 'x') plot(top, &base, bg, x0 + cidx, y0 + r, p.col, 230);
                patch(p.x, p.y, 6);
                break;
            }
            case Fx::Fireworks: {
                int a = (int)(255 * std::min(1.0f, p.life * 1.6f));
                int x = (int)std::lround(p.x), y = (int)std::lround(p.y);
                for (int dy = 0; dy < 2; dy++)
                    for (int dx = 0; dx < 2; dx++) plot(top, &base, bg, x + dx, y + dy, p.col, a);
                // a trail back towards where it came from
                for (int k = 1; k <= 3; k++)
                    plot(top, &base, bg, (int)std::lround(p.x - p.vx * 0.03f * k),
                         (int)std::lround(p.y - p.vy * 0.03f * k), p.col, a * (4 - k) / 5);
                patch(p.x, p.y, 7);
                break;
            }
            default: break;
        }
    }
}

}  // namespace anki
