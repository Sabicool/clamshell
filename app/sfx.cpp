#include "sfx.h"

#include <algorithm>
#include <cmath>

namespace anki {

namespace {

struct Mix {
    std::vector<float> s;
    void ensure(size_t n) {
        if (s.size() < n) s.resize(n, 0.0f);
    }
    // A soft bell-like note: a sine with a little of its octave and twelfth,
    // a 3 ms attack and an exponential decay (`decay` seconds to fall by e).
    void bell(float freq, float start, float dur, float amp, float decay, float bright = 0.25f) {
        size_t a = (size_t)(start * SFX_RATE), n = (size_t)(dur * SFX_RATE);
        ensure(a + n);
        // oscillators and decays stepped by rotation and multiplication (no
        // sin/exp per sample: this runs on the 3DS at start-up)
        struct Osc {
            float c, s, x = 1, y = 0, d, g = 1;  // rotation, state, decay per sample, gain
            Osc(float f, float tau) : c(std::cos(6.2831853f * f / SFX_RATE)), s(std::sin(6.2831853f * f / SFX_RATE)),
                                      d(std::exp(-1.0f / (tau * SFX_RATE))) {}
            float step() {
                float nx = x * c - y * s;
                y = x * s + y * c;
                x = nx;
                g *= d;
                return y * g;
            }
        };
        Osc o1(freq, decay), o2(freq * 2, decay / 3), o3(freq * 3.01f, decay / (1 / 0.3f + 1));
        const size_t attack = (size_t)(0.003f * SFX_RATE), fade = (size_t)(0.008f * SFX_RATE);
        for (size_t i = 0; i < n; i++) {
            float env = i < attack ? i / (float)attack : 1.0f;
            float tail = n - i < fade ? (n - i) / (float)fade : 1.0f;  // so nothing clicks
            float v = o1.step() + bright * o2.step() + bright * 0.3f * o3.step();
            s[a + i] += amp * env * tail * v;
        }
    }
    // a pitch sweep (for the card turning over)
    void sweep(float f0, float f1, float start, float dur, float amp) {
        size_t a = (size_t)(start * SFX_RATE), n = (size_t)(dur * SFX_RATE);
        ensure(a + n);
        float phase = 0;
        for (size_t i = 0; i < n; i++) {
            float k = i / (float)n;
            float f = f0 + (f1 - f0) * k;
            phase += 6.2831853f * f / SFX_RATE;
            float env = std::sin(3.1415927f * k);  // swells and fades
            s[a + i] += amp * env * env * std::sin(phase);
        }
    }
    std::vector<int16_t> out() const {
        std::vector<int16_t> r(s.size());
        for (size_t i = 0; i < s.size(); i++) r[i] = (int16_t)std::lround(std::clamp(s[i], -1.0f, 1.0f) * 32000);
        return r;
    }
};

// equal-tempered notes
float note(int midi) { return 440.0f * std::pow(2.0f, (midi - 69) / 12.0f); }
const int C5 = 72, D5 = 74, E5 = 76, G5 = 79, A5 = 81, C6 = 84, D6 = 86, E6 = 88, G6 = 91, A4 = 69,
          E4 = 64, A3 = 57;

}  // namespace

std::vector<int16_t> make_sfx(Sfx kind) {
    Mix m;
    switch (kind) {
        case Sfx::Move: m.bell(note(G6), 0, 0.045f, 0.16f, 0.012f, 0.1f); break;
        case Sfx::Select:
            m.bell(note(C6), 0, 0.12f, 0.20f, 0.04f);
            m.bell(note(G6), 0.045f, 0.16f, 0.18f, 0.05f);
            break;
        case Sfx::Back:
            m.bell(note(G5), 0, 0.12f, 0.18f, 0.04f);
            m.bell(note(C5), 0.045f, 0.16f, 0.18f, 0.05f);
            break;
        case Sfx::Toggle: m.bell(note(E6), 0, 0.08f, 0.18f, 0.025f); break;
        case Sfx::Flip: m.sweep(500, 1100, 0, 0.07f, 0.12f); break;
        case Sfx::Again:
            m.bell(note(A4), 0, 0.16f, 0.20f, 0.05f, 0.15f);
            m.bell(note(E4), 0.07f, 0.22f, 0.20f, 0.07f, 0.15f);
            break;
        case Sfx::Hard: m.bell(note(D6), 0, 0.22f, 0.17f, 0.07f); break;
        case Sfx::Good:
            m.bell(note(C6), 0, 0.18f, 0.16f, 0.06f);
            m.bell(note(E6), 0.06f, 0.26f, 0.16f, 0.08f);
            break;
        case Sfx::Easy:
            m.bell(note(C6), 0, 0.16f, 0.15f, 0.05f);
            m.bell(note(E6), 0.05f, 0.18f, 0.15f, 0.06f);
            m.bell(note(G6), 0.10f, 0.30f, 0.15f, 0.09f);
            break;
        case Sfx::Finish: {
            const int notes[] = {C5, E5, G5, C6, E6, G6};
            for (int i = 0; i < 6; i++) m.bell(note(notes[i]), i * 0.08f, 0.9f - i * 0.05f, 0.15f, 0.22f);
            m.bell(note(C6), 0.48f, 0.9f, 0.10f, 0.3f, 0.4f);
            break;
        }
        case Sfx::Synced:
            m.bell(note(D5), 0, 0.3f, 0.15f, 0.1f);
            m.bell(note(A5), 0.07f, 0.3f, 0.15f, 0.1f);
            m.bell(note(D6), 0.14f, 0.45f, 0.13f, 0.14f);
            break;
        case Sfx::Error:
            m.bell(note(A3), 0, 0.12f, 0.24f, 0.05f, 0.5f);
            m.bell(note(A3), 0.13f, 0.18f, 0.24f, 0.06f, 0.5f);
            break;
        default: break;
    }
    return m.out();
}

}  // namespace anki
