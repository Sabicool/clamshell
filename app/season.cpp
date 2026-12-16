#include "season.h"

#include <algorithm>
#include <cmath>

namespace anki {

namespace {

const float PI = 3.1415927f;

// While particles draw over a scene: what the background is at each pixel
const Canvas* g_backdrop = nullptr;
bool g_over_all = false;  // in 3D: particles over everything

// Blends col (its alpha scaled by a, 0..255) onto c at x, y, but only where the
// screen without particles (base) shows `only`, or the scene behind the deck
// list (g_backdrop): particles pass behind things.
inline void plot(Canvas& c, const Canvas* base, uint32_t only, int x, int y, uint32_t col, int a) {
    if (x < 0 || y < 0 || x >= c.width() || y >= c.height() || a <= 0) return;
    if (base && !g_over_all && base->get(x, y) != (g_backdrop ? g_backdrop->get(x, y) : only)) return;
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

// ---------------------------------------------------------------- scenes

namespace {

const int SCENE_TOP = 25;  // under the header

uint32_t mix(uint32_t a, uint32_t b, float k) {
    k = std::clamp(k, 0.0f, 1.0f);
    auto ch = [&](int s) {
        float x = ((a >> s) & 0xFF) * (1 - k) + ((b >> s) & 0xFF) * k;
        return (uint32_t)std::lround(x) << s;
    };
    return 0xFF000000u | ch(16) | ch(8) | ch(0);
}

// Solid painting for the scene (it's faded as a whole afterwards)
void put(Canvas& c, int x, int y, uint32_t col, float a = 1) {
    if (x < 0 || y < SCENE_TOP || x >= c.width() || y >= c.height() || a <= 0) return;
    uint32_t& d = c.data()[(size_t)y * c.width() + x];
    d = a >= 1 ? (col | 0xFF000000u) : mix(d, col, a);
}

void sky(Canvas& c, uint32_t top_col, uint32_t bottom_col, int to) {
    for (int y = SCENE_TOP; y < to && y < c.height(); y++) {
        uint32_t col = mix(top_col, bottom_col, (y - SCENE_TOP) / (float)std::max(1, to - SCENE_TOP));
        for (int x = 0; x < c.width(); x++) put(c, x, y, col);
    }
}

struct Wave {
    float amp, period, phase;
};
template <class F>
void ground(Canvas& c, F height, uint32_t col, uint32_t lower = 0) {
    for (int x = 0; x < c.width(); x++) {
        float h = height(x + 0.5f);
        int y0 = (int)std::floor(h);
        put(c, x, y0, col, 1 - (h - y0));
        for (int y = y0 + 1; y < c.height(); y++)
            put(c, x, y, lower ? mix(col, lower, (y - h) / std::max(1.0f, c.height() - h)) : col);
    }
}

void blob(Canvas& c, float cx, float cy, float rx, float ry, uint32_t col, float a = 1) {
    for (int y = (int)(cy - ry) - 1; y <= (int)(cy + ry) + 1; y++)
        for (int x = (int)(cx - rx) - 1; x <= (int)(cx + rx) + 1; x++) {
            float dx = (x + 0.5f - cx) / rx, dy = (y + 0.5f - cy) / ry;
            float d = std::sqrt(dx * dx + dy * dy);
            float edge = (1 - d) * std::min(rx, ry);  // pixels inside the rim
            if (edge > 0) put(c, x, y, col, a * std::min(1.0f, edge + 0.5f));
        }
}

void rect(Canvas& c, int x, int y, int w, int h, uint32_t col) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) put(c, i, j, col);
}

void stroke(Canvas& c, float x0, float y0, float x1, float y1, float w, uint32_t col) {
    int n = (int)std::ceil(std::max(std::fabs(x1 - x0), std::fabs(y1 - y0))) + 1;
    for (int i = 0; i <= n; i++) {
        float k = i / (float)n;
        blob(c, x0 + (x1 - x0) * k, y0 + (y1 - y0) * k, w / 2, w / 2, col);
    }
}

// A pine: stacked triangles on a short trunk, foot at x, y
void pine(Canvas& c, float x, float y, float h, uint32_t col, uint32_t snow = 0) {
    rect(c, (int)(x - 1), (int)(y - h * 0.12f), 3, (int)(h * 0.12f) + 1, col);
    for (int tier = 0; tier < 3; tier++) {
        float top = y - h + tier * h * 0.22f, bot = y - h * 0.1f - (2 - tier) * h * 0.2f;
        float half = h * (0.22f + 0.07f * tier);
        for (int yy = (int)top; yy <= (int)bot; yy++) {
            float k = (yy - top) / std::max(1.0f, bot - top);
            float w = half * k;
            for (int xx = (int)std::floor(x - w); xx <= (int)std::ceil(x + w); xx++) {
                float cov = std::min(1.0f, w + 0.5f - std::fabs(xx + 0.5f - x));
                put(c, xx, yy, snow && k < 0.35f ? snow : col, cov);
            }
        }
    }
}

// A broad-leaved tree: trunk and a few overlapping crowns
void tree(Canvas& c, float x, float y, float h, uint32_t trunk, uint32_t leaf, uint32_t leaf2) {
    stroke(c, x, y, x, y - h * 0.55f, std::max(2.0f, h * 0.08f), trunk);
    float r = h * 0.28f;
    blob(c, x - r * 0.7f, y - h * 0.6f, r, r * 0.85f, leaf);
    blob(c, x + r * 0.7f, y - h * 0.62f, r * 0.95f, r * 0.8f, leaf);
    blob(c, x, y - h * 0.8f, r * 1.05f, r * 0.9f, leaf2);
}

void bare_tree(Canvas& c, float x, float y, float h, uint32_t col) {
    stroke(c, x, y, x + 2, y - h * 0.6f, 4, col);
    stroke(c, x + 2, y - h * 0.6f, x - h * 0.35f, y - h * 0.95f, 2.5f, col);
    stroke(c, x + 2, y - h * 0.6f, x + h * 0.3f, y - h, 2.5f, col);
    stroke(c, x - h * 0.15f, y - h * 0.78f, x - h * 0.4f, y - h * 0.7f, 1.6f, col);
    stroke(c, x + h * 0.17f, y - h * 0.8f, x + h * 0.42f, y - h * 0.78f, 1.6f, col);
    stroke(c, x + 1, y - h * 0.4f, x + h * 0.25f, y - h * 0.5f, 2, col);
}

void sun(Canvas& c, float x, float y, float r, uint32_t col, uint32_t halo) {
    blob(c, x, y, r * 2.2f, r * 2.2f, halo, 0.35f);
    blob(c, x, y, r * 1.5f, r * 1.5f, halo, 0.45f);
    blob(c, x, y, r, r, col);
}

void moon(Canvas& c, float x, float y, float r, uint32_t col, uint32_t sky_col) {
    blob(c, x, y, r * 1.8f, r * 1.8f, col, 0.12f);
    blob(c, x, y, r, r, col);
    blob(c, x + r * 0.45f, y - r * 0.25f, r * 0.85f, r * 0.85f, sky_col);  // a crescent
}

// Stars in the top of a night sky (a fixed pattern, so redraws match)
void stars(Canvas& c, uint32_t col, int bottom) {
    uint32_t seed = 12345;
    for (int i = 0; i < 40; i++) {
        seed = seed * 1103515245u + 12345u;
        int x = (seed >> 8) % c.width();
        seed = seed * 1103515245u + 12345u;
        int y = SCENE_TOP + (int)((seed >> 8) % std::max(1, bottom - SCENE_TOP));
        put(c, x, y, col, i % 3 ? 0.35f : 0.7f);
    }
}

// Santa's sleigh and four reindeer flying left, the sleigh's back at x, y
void santa(Canvas& c, float x, float y, bool night) {
    uint32_t deer = night ? rgba(0x6a, 0x50, 0x3e) : rgba(0x9a, 0x6e, 0x4c);
    uint32_t antler = night ? rgba(0x8a, 0x76, 0x60) : rgba(0xc8, 0xa8, 0x80);
    uint32_t red = night ? rgba(0xb0, 0x34, 0x30) : rgba(0xd2, 0x32, 0x2c);
    uint32_t white = night ? rgba(0xd8, 0xdc, 0xe4) : rgba(0xff, 0xff, 0xff);
    uint32_t gold = rgba(0xe2, 0xb2, 0x3a);
    uint32_t skin = rgba(0xf0, 0xc8, 0xa8);
    // the sleigh: a runner curling up at the front, and its red body
    stroke(c, x - 30, y + 6, x, y + 6, 1.4f, gold);
    stroke(c, x - 30, y + 6, x - 34, y + 1, 1.4f, gold);
    rect(c, (int)x - 24, (int)y - 3, 23, 8, red);
    blob(c, x - 25, y + 1, 5, 4, red);  // a rounded front
    blob(c, x - 2, y - 4, 3.5f, 7, red);  // the high back
    stroke(c, x - 28, y - 2, x - 1, y - 3, 1, gold);  // trim
    // Santa: coat, beard, face and hat
    blob(c, x - 11, y - 8, 5, 5, red);
    blob(c, x - 15, y - 10, 2.5f, 3, white);
    blob(c, x - 13, y - 14, 2.4f, 2.4f, skin);
    stroke(c, x - 14, y - 16, x - 9, y - 21, 2.2f, red);
    blob(c, x - 9, y - 21, 1.3f, 1.3f, white);
    blob(c, x - 5, y - 9, 4, 4, rgba(0x7a, 0x54, 0x34));  // the sack
    // the reindeer, in pairs of one, with the reins back to the sleigh
    float hx = x - 34;
    for (int i = 0; i < 4; i++) {
        float bx = hx - 12 - i * 19, by = y - 6 - i * 3.5f;  // rising as they lead
        float leg = (i % 2) ? 3 : -3;                        // galloping
        blob(c, bx, by, 6, 3, deer);
        stroke(c, bx - 5, by - 1, bx - 8, by - 6, 2, deer);  // neck
        blob(c, bx - 9, by - 7, 2.6f, 2, deer);              // head
        stroke(c, bx - 8, by - 9, bx - 6, by - 13, 1, antler);
        stroke(c, bx - 7, by - 11, bx - 10, by - 13, 1, antler);
        stroke(c, bx - 4, by + 2, bx - 7 - leg, by + 6, 1.2f, deer);
        stroke(c, bx + 4, by + 2, bx + 6 + leg, by + 6, 1.2f, deer);
        if (i == 3) blob(c, bx - 11.5f, by - 7, 1.4f, 1.4f, rgba(0xf0, 0x30, 0x30));  // Rudolph
    }
    stroke(c, hx, y - 2, hx - 12 - 3 * 19 - 6, y - 8 - 3 * 3.5f, 0.8f, gold);
}

}  // namespace

void draw_scene(Canvas& c, const SeasonTheme* t, bool night, uint32_t bg, Canvas* back, Canvas* mid) {
    // the layers for 3D: the scene as far as the sky, then the middle distance
    bool staged[2] = {false, false};
    auto stage = [&](int k) {
        if (k == 0 && back) *back = c;
        if (k == 1 && mid) *mid = c;
        staged[k] = true;
    };
    if (!t || t->fx == Fx::None) return;
    std::string id = t->id;
    const int W = c.width(), H = c.height();
    auto at = [](std::initializer_list<Wave> w, float base) {
        std::vector<Wave> v(w);
        return [v, base](float x) {
            float y = base;
            for (auto& q : v) y += q.amp * std::sin(x * 2 * PI / q.period + q.phase);
            return y;
        };
    };
    float fade = night ? 0.5f : 0.42f;  // how much of the scene shows through
    if (id == "spring") {
        sky(c, night ? rgba(0x22, 0x26, 0x3a) : rgba(0xdd, 0xec, 0xf8), bg, 170);
        if (night) stars(c, rgba(0xe8, 0xe8, 0xf4), 110);
        stage(0);
        ground(c, at({{9, 230, 0.4f}, {5, 97, 1.3f}}, 168), night ? rgba(0x2e, 0x40, 0x33) : rgba(0xb4, 0xd8, 0x9a));
        stage(1);
        tree(c, 330, 196, 70, night ? rgba(0x3a, 0x30, 0x2c) : rgba(0x8a, 0x66, 0x52),
             night ? rgba(0x7a, 0x4a, 0x64) : rgba(0xf2, 0xb4, 0xcc), night ? rgba(0x8e, 0x58, 0x74) : rgba(0xf6, 0xc6, 0xd8));
        tree(c, 372, 204, 48, night ? rgba(0x3a, 0x30, 0x2c) : rgba(0x8a, 0x66, 0x52),
             night ? rgba(0x7a, 0x4a, 0x64) : rgba(0xee, 0xa6, 0xc2), night ? rgba(0x8e, 0x58, 0x74) : rgba(0xf6, 0xc6, 0xd8));
        ground(c, at({{6, 180, 2.0f}, {3, 61, 0.2f}}, 205), night ? rgba(0x34, 0x4c, 0x36) : rgba(0x98, 0xc9, 0x7c));
    } else if (id == "summer") {
        sky(c, night ? rgba(0x1c, 0x24, 0x36) : rgba(0xd6, 0xec, 0xfa), bg, 180);
        if (night) {
            stars(c, rgba(0xe8, 0xe8, 0xf4), 120);
            moon(c, 214, 132, 11, rgba(0xf1, 0xe6, 0xc0), mix(rgba(0x1c, 0x24, 0x36), bg, 0.3f));
        } else {
            sun(c, 214, 140, 15, rgba(0xf8, 0xc8, 0x4a), rgba(0xfa, 0xdf, 0x8c));
        }
        stage(0);
        ground(c, at({{10, 260, 1.1f}, {4, 90, 0.3f}}, 170), night ? rgba(0x2a, 0x38, 0x2c) : rgba(0xcf, 0xdb, 0x8a));
        stage(1);
        ground(c, at({{7, 200, 2.4f}, {3, 70, 0.9f}}, 200), night ? rgba(0x30, 0x42, 0x30) : rgba(0xe6, 0xcf, 0x72));
    } else if (id == "autumn") {
        sky(c, night ? rgba(0x2a, 0x24, 0x2e) : rgba(0xf8, 0xe6, 0xd2), bg, 175);
        if (night) stars(c, rgba(0xe8, 0xe0, 0xd8), 110);
        stage(0);
        ground(c, at({{10, 240, 0.7f}, {4, 83, 1.9f}}, 166), night ? rgba(0x3a, 0x30, 0x2a) : rgba(0xe6, 0xc0, 0x8e));
        stage(1);
        uint32_t trunk = night ? rgba(0x34, 0x2a, 0x26) : rgba(0x7a, 0x55, 0x3c);
        tree(c, 52, 190, 58, trunk, night ? rgba(0x6a, 0x3c, 0x26) : rgba(0xe0, 0x8a, 0x3c),
             night ? rgba(0x7a, 0x46, 0x2a) : rgba(0xea, 0xa6, 0x4c));
        tree(c, 338, 196, 66, trunk, night ? rgba(0x70, 0x34, 0x28) : rgba(0xd2, 0x66, 0x3a),
             night ? rgba(0x80, 0x42, 0x2c) : rgba(0xe4, 0x8e, 0x48));
        ground(c, at({{6, 170, 0.3f}, {3, 57, 1.1f}}, 206), night ? rgba(0x42, 0x34, 0x2a) : rgba(0xd6, 0xa2, 0x6c));
    } else if (id == "winter" || (id == "christmas" && t->fx == Fx::Snow)) {
        uint32_t sky_top = night ? rgba(0x1a, 0x24, 0x38) : rgba(0xd8, 0xe6, 0xf4);
        sky(c, sky_top, bg, 175);
        if (night) {
            stars(c, rgba(0xee, 0xf2, 0xfa), 120);
            moon(c, 150, 136, 10, rgba(0xee, 0xf2, 0xfa), mix(sky_top, bg, 0.25f));
        }
        uint32_t far = night ? rgba(0x2e, 0x3a, 0x50) : rgba(0xc4, 0xd5, 0xe8);
        uint32_t near = night ? rgba(0x3c, 0x48, 0x5e) : rgba(0xe4, 0xec, 0xf6);
        uint32_t pines = night ? rgba(0x22, 0x34, 0x3a) : rgba(0x6e, 0x92, 0x9e);
        uint32_t snow = night ? rgba(0x5a, 0x66, 0x7c) : rgba(0xf6, 0xf9, 0xfc);
        stage(0);
        ground(c, at({{9, 250, 0.2f}, {4, 87, 1.4f}}, 168), far);
        if (id == "winter") {
            for (float x : {250.f, 282.f, 300.f, 330.f, 352.f, 384.f})
                pine(c, x, 176 + 6 * std::sin(x), 40 + 14 * std::fabs(std::sin(x * 1.7f)), pines, snow);
        } else {
            // a little village with lit windows
            uint32_t wall = night ? rgba(0x3a, 0x34, 0x40) : rgba(0xc9, 0xa8, 0x8e);
            uint32_t wall2 = night ? rgba(0x34, 0x3a, 0x4a) : rgba(0xb6, 0x9a, 0xa8);
            uint32_t roof = night ? rgba(0x5a, 0x66, 0x7c) : rgba(0xf8, 0xfa, 0xfd);
            uint32_t lit = night ? rgba(0xf2, 0xc8, 0x6a) : rgba(0xf6, 0xd6, 0x8a);
            struct House {
                int x, w, h;
            };
            int i = 0;
            for (House hs : {House{236, 30, 22}, House{272, 24, 30}, House{302, 34, 20}, House{342, 26, 26},
                             House{372, 30, 22}}) {
                int base = 182 + (i % 2) * 3, top = base - hs.h;
                rect(c, hs.x, top, hs.w, hs.h, i % 2 ? wall2 : wall);
                for (int r = 0; r <= hs.w / 2 + 3; r++)  // a snowy roof
                    for (int x = hs.x - 3 + r; x <= hs.x + hs.w + 2 - r; x++) put(c, x, top - r, roof);
                rect(c, hs.x + hs.w - 8, top - hs.w / 2 - 4, 4, 8, i % 2 ? wall : wall2);  // a chimney
                for (int wx = hs.x + 4; wx + 4 <= hs.x + hs.w - 3; wx += 9) rect(c, wx, top + 5, 4, 5, lit);
                i++;
            }
        }
        stage(1);
        ground(c, at({{6, 190, 1.0f}, {3, 66, 2.2f}}, 204), near);
        if (id == "christmas") {
            // a tree with a star and lights
            pine(c, 60, 210, 70, night ? rgba(0x1e, 0x40, 0x30) : rgba(0x4a, 0x8a, 0x5e));
            uint32_t star = rgba(0xf2, 0xc1, 0x2e);
            blob(c, 60, 140, 3.5f, 3.5f, star);
            const uint32_t bulbs[] = {rgba(0xe0, 0x40, 0x40), rgba(0xf2, 0xc1, 0x2e), rgba(0x40, 0x90, 0xe0)};
            int i = 0;
            for (float yy : {160.f, 176.f, 192.f})
                for (float k = -1; k <= 1.01f; k += 0.5f, i++)
                    blob(c, 60 + k * (yy - 140) * 0.32f, yy + k * 2, 1.6f, 1.6f, bulbs[i % 3]);
            // a snowman with a scarf and hat
            uint32_t body = night ? rgba(0x8a, 0x94, 0xa8) : rgba(0xff, 0xff, 0xff);
            uint32_t shade = night ? rgba(0x6a, 0x74, 0x8a) : rgba(0xd4, 0xe0, 0xee);
            uint32_t coal = night ? rgba(0x14, 0x16, 0x1c) : rgba(0x3a, 0x3c, 0x44);
            float sx = 178, sy = 224;
            blob(c, sx + 1, sy - 12, 15, 13, shade);
            blob(c, sx, sy - 13, 14, 12, body);
            blob(c, sx + 1, sy - 33, 11, 10, shade);
            blob(c, sx, sy - 34, 10, 9, body);
            blob(c, sx, sy - 50, 7.5f, 7, body);
            uint32_t scarf = night ? rgba(0x8a, 0x2a, 0x2a) : rgba(0xd2, 0x3a, 0x32);
            rect(c, (int)sx - 8, (int)sy - 44, 16, 3, scarf);
            rect(c, (int)sx + 3, (int)sy - 44, 3, 9, scarf);
            rect(c, (int)sx - 7, (int)sy - 58, 14, 2, coal);  // the hat
            rect(c, (int)sx - 5, (int)sy - 67, 10, 9, coal);
            blob(c, sx - 3, sy - 52, 1, 1, coal);
            blob(c, sx + 3, sy - 52, 1, 1, coal);
            stroke(c, sx, sy - 50, sx + 6, sy - 49, 1.4f, rgba(0xf0, 0x8a, 0x30));  // the carrot
            for (float by : {sy - 38, sy - 31, sy - 18}) blob(c, sx, by, 1.1f, 1.1f, coal);
            stroke(c, sx - 10, sy - 36, sx - 22, sy - 44, 1.4f, coal);  // twig arms
            stroke(c, sx + 10, sy - 36, sx + 21, sy - 46, 1.4f, coal);
            santa(c, 372, 104, night);
        }
    } else if (id == "christmas") {
        // the summer Christmas: a beach at the end of the day
        uint32_t sky_top = night ? rgba(0x24, 0x22, 0x36) : rgba(0xfb, 0xe2, 0xc8);
        sky(c, sky_top, bg, 160);
        if (night) {
            stars(c, rgba(0xf0, 0xec, 0xf4), 110);
            moon(c, 214, 118, 10, rgba(0xf4, 0xea, 0xc8), mix(sky_top, bg, 0.25f));
        } else {
            sun(c, 214, 146, 15, rgba(0xf6, 0xb0, 0x4a), rgba(0xf9, 0xcf, 0x8a));
        }
        uint32_t sea = night ? rgba(0x22, 0x3a, 0x50) : rgba(0x9c, 0xd2, 0xe2);
        uint32_t sea2 = night ? rgba(0x2a, 0x46, 0x5c) : rgba(0x7e, 0xc2, 0xd8);
        stage(0);
        for (int y = 150; y < H; y++)
            for (int x = 0; x < W; x++) put(c, x, y, mix(sea, sea2, (y - 150) / 60.0f));
        stage(1);
        ground(c, at({{5, 300, 0.6f}, {2, 77, 1.2f}}, 196), night ? rgba(0x4a, 0x44, 0x38) : rgba(0xf2, 0xde, 0xb0));
        // a palm, leaning over the sand
        uint32_t trunk = night ? rgba(0x4a, 0x3c, 0x30) : rgba(0xa0, 0x7c, 0x58);
        uint32_t frond = night ? rgba(0x22, 0x3e, 0x2c) : rgba(0x4e, 0x9a, 0x5a);
        float tx = 70, ty = 144;  // the crown
        for (float k = 0; k <= 1; k += 0.02f) {
            float x = 52 + (tx - 52) * k + 10 * std::sin(k * PI), y = 224 + (ty - 224) * k;
            blob(c, x, y, 3.2f - 1.2f * k, 2, trunk);
        }
        for (float ang : {-2.9f, -2.3f, -1.6f, -0.9f, -0.3f, 0.25f}) {
            // a frond: out from the crown, drooping towards its tip
            float len = 34 + 6 * std::cos(ang * 3);
            for (float k = 0; k <= 1; k += 0.025f) {
                float x = tx + std::cos(ang) * len * k, y = ty + std::sin(ang) * len * k + 22 * k * k;
                blob(c, x, y, 2.6f * (1 - k) + 0.8f, 2.6f * (1 - k) + 0.8f, frond);
                if (k > 0.15f && (int)(k * 40) % 3 == 0)  // leaflets
                    stroke(c, x, y, x + std::cos(ang + 1.2f) * 5, y + 6, 1, frond);
            }
        }
        blob(c, tx - 3, ty + 4, 3, 3, trunk);
        blob(c, tx + 3, ty + 5, 3, 3, trunk);
        // an umbrella and two loungers on the sand
        uint32_t frame = night ? rgba(0x5a, 0x50, 0x46) : rgba(0x9a, 0x7a, 0x5a);
        uint32_t stripe1 = night ? rgba(0x7a, 0x30, 0x30) : rgba(0xe0, 0x4a, 0x40);
        uint32_t stripe2 = night ? rgba(0x6a, 0x66, 0x60) : rgba(0xfa, 0xf4, 0xe8);
        uint32_t towel = night ? rgba(0x2a, 0x4a, 0x5a) : rgba(0x3a, 0x9a, 0xc0);
        stroke(c, 300, 226, 306, 176, 2, frame);  // the umbrella's pole, leaning a little
        for (int y = 168; y <= 184; y++)
            for (int x = 276; x <= 336; x++) {
                float dx = (x + 0.5f - 306) / 30.0f, dy = (y + 0.5f - 184) / 16.0f;
                if (dy <= 0 && dx * dx + dy * dy <= 1)
                    put(c, x, y, (int)std::floor((std::atan2(-dy, dx) / PI) * 6) % 2 ? stripe1 : stripe2);
            }
        auto lounger = [&](float x, float y, uint32_t cloth) {
            // legs, the flat seat and the raised back, as a beach lounger
            stroke(c, x, y, x + 2, y - 7, 1.5f, frame);
            stroke(c, x + 26, y, x + 24, y - 7, 1.5f, frame);
            stroke(c, x, y - 7, x + 26, y - 7, 2, frame);
            stroke(c, x + 26, y - 7, x + 36, y - 20, 2, frame);
            for (int i = 0; i < 4; i++) stroke(c, x + 2, y - 9 - i * 0.6f, x + 25, y - 9 - i * 0.6f, 1, cloth);
            for (float k = 0; k <= 1; k += 0.05f) blob(c, x + 26 + 9 * k, y - 9 - 11 * k, 1.6f, 1.6f, cloth);
        };
        lounger(262, 228, towel);
        lounger(316, 232, stripe1);
        santa(c, 386, 128, night);
    } else if (id == "new-year") {
        uint32_t sky_top = night ? rgba(0x1c, 0x1a, 0x34) : rgba(0xe2, 0xdc, 0xf4);
        sky(c, sky_top, bg, 190);
        if (night) stars(c, rgba(0xee, 0xec, 0xfa), 130);
        uint32_t far = night ? rgba(0x2a, 0x28, 0x46) : rgba(0xcc, 0xc8, 0xe4);
        uint32_t nearc = night ? rgba(0x22, 0x20, 0x3a) : rgba(0xb4, 0xb0, 0xd4);
        uint32_t win = night ? rgba(0xd8, 0xb8, 0x5a) : rgba(0xee, 0xee, 0xf8);
        uint32_t seed = 99;
        auto rnd = [&](int n) {
            seed = seed * 1103515245u + 12345u;
            return (int)((seed >> 8) % n);
        };
        stage(0);
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 1) stage(1);
            int x = -rnd(20);
            while (x < W) {
                int w = 18 + rnd(pass ? 26 : 20), h = pass ? 30 + rnd(50) : 45 + rnd(55);
                int y = H - h;
                rect(c, x, y, w, h, pass ? nearc : far);
                if (pass == 0 && rnd(3) == 0) rect(c, x + w / 2 - 1, y - 12, 2, 12, far);  // a mast
                if (pass)
                    for (int wy = y + 5; wy < H - 4; wy += 8)
                        for (int wx = x + 4; wx < x + w - 4; wx += 6)
                            if (rnd(3)) rect(c, wx, wy, 2, 3, win);
                x += w + (pass ? 3 + rnd(10) : rnd(6));
            }
        }
    } else if (id == "halloween") {
        uint32_t sky_top = night ? rgba(0x24, 0x1c, 0x30) : rgba(0xe8, 0xdc, 0xee);
        sky(c, sky_top, bg, 180);
        if (night) stars(c, rgba(0xee, 0xe6, 0xf4), 110);
        stage(0);
        blob(c, 214, 150, 30, 30, night ? rgba(0xf2, 0xe0, 0xa0) : rgba(0xf6, 0xe8, 0xb8), 0.18f);
        blob(c, 214, 150, 21, 21, night ? rgba(0xf2, 0xe0, 0xa0) : rgba(0xf6, 0xe6, 0xb0));
        ground(c, at({{8, 230, 0.9f}, {4, 71, 0.2f}}, 176), night ? rgba(0x34, 0x2a, 0x44) : rgba(0xc8, 0xb6, 0xd8));
        stage(1);
        uint32_t dark = night ? rgba(0x1a, 0x14, 0x22) : rgba(0x7c, 0x68, 0x8e);
        bare_tree(c, 70, 206, 90, dark);
        ground(c, at({{5, 190, 2.1f}, {2, 53, 0.4f}}, 208), night ? rgba(0x2a, 0x22, 0x36) : rgba(0xb0, 0x9c, 0xc6));
        // a fence and two pumpkins
        for (int x = 230; x < 330; x += 12) rect(c, x, 196 + (x % 3), 3, 20, dark);
        rect(c, 228, 202, 104, 2, dark);
        uint32_t orange = night ? rgba(0xb8, 0x5a, 0x1c) : rgba(0xf0, 0x92, 0x40);
        blob(c, 352, 218, 11, 8, orange);
        blob(c, 372, 222, 8, 6, orange);
        rect(c, 351, 208, 2, 3, dark);
    } else {
        return;
    }
    if (!staged[0]) stage(0);
    if (!staged[1]) stage(1);
    // fade it all towards the background, so text over it stays easy to read
    for (Canvas* l : {&c, back, mid}) {
        if (!l) continue;
        for (int y = SCENE_TOP; y < H; y++)
            for (int x = 0; x < W; x++) {
                uint32_t& d = l->data()[(size_t)y * W + x];
                d = mix(bg, d, fade);
            }
    }
}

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
    g_backdrop = backdrop_;
    g_over_all = in_front_;
    struct Reset {
        ~Reset() {
            g_backdrop = nullptr;
            g_over_all = false;
        }
    } reset;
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

namespace anki {

void compose_eye(Canvas& out, const Canvas& top, const Canvas& base, const Canvas& front, const Canvas& mid,
                 const Canvas& back, int s_particles, int s_front, int s_mid, int s_back, const Rect& bar,
                 int s_bar) {
    const int W = top.width(), H = top.height();
    out.resize(W, H);
    auto cl = [W](int x) { return x < 0 ? 0 : x >= W ? W - 1 : x; };
    for (int y = 0; y < H; y++) {
        const uint32_t *t = top.data() + (size_t)y * W, *u = base.data() + (size_t)y * W,
                       *f = front.data() + (size_t)y * W, *m = mid.data() + (size_t)y * W,
                       *b = back.data() + (size_t)y * W;
        uint32_t* o = out.data() + (size_t)y * W;
        for (int x = 0; x < W; x++) {
            int xp = cl(x - s_particles);
            if (y >= 12 && t[xp] != u[xp]) {  // a particle, out of the screen (not the header's lights)
                o[x] = t[xp];
                continue;
            }
            if (y < 12) {  // the header, with its fairy lights
                o[x] = t[x];
                continue;
            }
            bool in_bar_row = bar.h > 0 && y >= bar.y && y < bar.y + bar.h;
            if (in_bar_row && x - s_bar >= bar.x && x - s_bar < bar.x + bar.w) {  // the highlight, out a little
                o[x] = u[x - s_bar];
                continue;
            }
            bool uncovered = in_bar_row && x >= bar.x && x < bar.x + bar.w;  // where the bar moved off: the scene
            if (!uncovered && u[x] != f[x]) {  // the list: at the screen
                o[x] = u[x];
                continue;
            }
            int xf = cl(x + s_front), xm = cl(x + s_mid);
            if (f[xf] != m[xf]) o[x] = f[xf];
            else if (m[xm] != b[xm]) o[x] = m[xm];
            else o[x] = b[cl(x + s_back)];
        }
    }
}

}  // namespace anki
