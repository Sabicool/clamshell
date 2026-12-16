// Themes: a seasonal or event touch over the stock look (Settings → Theme).
// A theme tints the accent colour, puts a small icon by the screen title and
// lets a few particles drift across the menus' top screen (snow, leaves,
// petals, fireflies, fireworks, bats). Studying only gets the accent and a
// faint corner icon, so cards stay as their decks style them.
//
// Particles are drawn only over plain background, so they pass behind text and
// buttons, and each frame repaints only the few small patches they cover.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "render/canvas.h"

namespace anki {

enum class Fx { None, Snow, Leaves, Petals, Fireflies, Fireworks, Bats };
enum class Icon { None, Snowflake, Leaf, Blossom, Sun, Tree, Firework, Pumpkin };

struct SeasonTheme {
    const char* id;    // kept in settings.json
    const char* name;  // shown in Settings
    Fx fx;
    Icon icon;
    uint32_t accent_day, accent_night;  // 0: the stock accent
    uint32_t colours[4];                // particles and confetti
    bool lights;                        // fairy lights along the header (Christmas)
};

// "off", then "seasonal", then the themes in the order Settings offers them
const std::vector<SeasonTheme>& season_themes();
// The theme to show for a setting: "seasonal" picks by date and hemisphere
// (an event near its day, otherwise the season). nullptr for "off".
const SeasonTheme* resolve_theme(const std::string& id, bool southern, int month, int day);

// The theme's scene behind the deck list (hills, trees, a skyline...), drawn
// over the whole of `c` below the header and faded towards `bg` so the list
// stays easy to read. Nothing is drawn for nullptr.
// For 3D, back and mid (if given) get the scene as far as its sky, and as far
// as its middle distance: what each adds is a layer at its own depth.
void draw_scene(Canvas& c, const SeasonTheme* theme, bool night, uint32_t bg, Canvas* back = nullptr,
                Canvas* mid = nullptr);
// One eye's view of the deck screen in 3D. `top` is the screen as drawn over
// `front` (the whole scene): where they differ (the list, header, particles)
// stays at the screen; the scene's layers behind it are shifted s_* pixels.
// `base` is the screen before the particles went on: they come out of it by
// s_particles (shifted the other way), over the rest.
void compose_eye(Canvas& out, const Canvas& top, const Canvas& base, const Canvas& front, const Canvas& mid,
                 const Canvas& back, int s_particles, int s_front, int s_mid, int s_back,
                 const Rect& bar = {0, 0, 0, 0}, int s_bar = 0);  // the highlighted row, a little out of the screen

// A small icon (about 12 px) centred on cx, cy
void draw_icon(Canvas& c, Icon icon, int cx, int cy, bool night, uint8_t alpha = 255);

class Particles {
public:
    // Starts the particles for a theme (none for nullptr), spread over the screen
    void start(const SeasonTheme* theme, bool night, int w, int h);
    bool active() const { return fx_ != Fx::None; }
    // Moves them on to `ms`; false when it's too soon for another frame
    bool step(int64_t ms);
    // Repaints last frame's patches from `base` (the screen without particles),
    // then draws them where they are now, on pixels of `base` that are `bg`
    void draw(Canvas& top, const Canvas& base, uint32_t bg);
    // `base` was redrawn: nothing of the old particles is left on `top`
    void forget_patches() { patches_.clear(); }
    // The background under the screen, when it isn't one plain colour (the deck
    // list's scene): particles draw where `base` still shows it. nullptr: `bg`.
    void set_backdrop(const Canvas* b) { backdrop_ = b; }
    // In 3D the particles come out of the screen, so they drift over the list
    // too, rather than behind it
    void set_in_front(bool f) { in_front_ = f; }

private:
    struct P {
        float x, y, vx, vy, phase, size, life;
        uint32_t col;
    };
    float rnd();
    void respawn(P& p, bool anywhere);
    void burst();
    Fx fx_ = Fx::None;
    bool night_ = false;
    int w_ = 400, h_ = 240;
    const SeasonTheme* theme_ = nullptr;
    const Canvas* backdrop_ = nullptr;
    bool in_front_ = false;
    std::vector<P> ps_;
    std::vector<Rect> patches_;
    int64_t last_ms_ = -1, next_burst_ms_ = 0;
    float t_ = 0;
    uint32_t seed_ = 0x9E3779B9u;
};

}  // namespace anki
