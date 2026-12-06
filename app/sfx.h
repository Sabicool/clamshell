// Clamshell's interface sounds: short chimes and clicks made in code when the
// app starts (no sound files), played by the platform (Platform::play).
// Settings → Sounds turns them off.
#pragma once
#include <cstdint>
#include <vector>

namespace anki {

enum class Sfx {
    Move,    // the highlight moves
    Select,  // a button or item chosen
    Back,    // leaving a screen
    Toggle,  // a setting or value changed
    Flip,    // the answer shown
    Again,   // ratings
    Hard,
    Good,
    Easy,
    Finish,  // a deck finished for today
    Synced,  // a sync went through
    Error,   // something went wrong
    Count
};

constexpr int SFX_RATE = 32000;

// mono 16-bit samples at SFX_RATE
std::vector<int16_t> make_sfx(Sfx s);

}  // namespace anki
