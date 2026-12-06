#!/usr/bin/env python3
"""Writes 3ds/art/jingle.wav, the sound the HOME Menu plays over Clamshell's banner.

  python3 tools/make_jingle.py [out.wav]

A shell popping open, a bouncy run up to a sparkle, and a warm closing chord,
made from the same bell and marimba sounds as the app's own (app/sfx.cpp).
Stereo 16-bit, 32 kHz, under 3 s: the HOME Menu wants exactly two channels and
at most 3 s, and plays anything else as beeps (3dbrew, BCWAV).
"""
import math
import os
import struct
import sys
import wave

RATE = 32000
LENGTH = 2.5
buf = [0.0] * int(RATE * LENGTH)


def note(midi):
    return 440.0 * 2 ** ((midi - 69) / 12)


def tone(freq, start, dur, amp, partials, attack=0.004):
    """partials: (multiple of freq, level, decay seconds)"""
    a = int(start * RATE)
    n = min(int(dur * RATE), len(buf) - a)
    fade = int(0.02 * RATE)
    for i in range(n):
        t = i / RATE
        env = min(1.0, t / attack)
        if n - i < fade:
            env *= (n - i) / fade
        v = 0.0
        for mult, level, decay in partials:
            v += level * math.exp(-t / decay) * math.sin(2 * math.pi * freq * mult * t)
        buf[a + i] += amp * env * v


def bell(midi, start, dur, amp, decay=0.5):
    tone(note(midi), start, dur, amp, [(1, 1.0, decay), (2, 0.3, decay / 3), (3.01, 0.08, decay / 4)])


def marimba(midi, start, amp):
    # wooden: a quick-fading 4th partial gives the knock
    tone(note(midi), start, 0.45, amp, [(1, 1.0, 0.16), (3.99, 0.35, 0.025)], attack=0.002)


def pop(start, amp):
    """the shell opening: a quick downward bloop"""
    a = int(start * RATE)
    n = int(0.09 * RATE)
    phase = 0.0
    for i in range(n):
        k = i / n
        f = 520 * (1 - k) + 150 * k
        phase += 2 * math.pi * f / RATE
        env = math.sin(math.pi * min(1.0, k * 1.4)) ** 2
        buf[a + i] += amp * env * math.sin(phase)


C4, G4, C5, E5, G5, A5, C6, D6, E6, G6, C7, E7, G7 = 60, 67, 72, 76, 79, 81, 84, 86, 88, 91, 96, 100, 103
step = 0.105  # a sixteenth at about 143 bpm

pop(0.0, 0.55)
pop(0.11, 0.35)  # and a little echo of it
run = [(G5, 2), (C6, 3), (E6, 4), (D6, 5), (G6, 6)]
for m, i in run:
    marimba(m, 0.12 + (i - 2) * step, 0.42)
# a bass under the top of the run
marimba(C4, 0.12 + 4 * step, 0.30)
marimba(G4, 0.12 + 5 * step, 0.22)
# sparkle
for k, m in enumerate([C7, E7, G7, E7, G7]):
    bell(m, 0.78 + k * 0.045, 0.5, 0.10 - k * 0.012, decay=0.18)
# the closing chord, held and fading
chord_t = 1.02
for m, amp in [(C5, 0.20), (E5, 0.16), (G5, 0.16), (C6, 0.22), (E6, 0.10)]:
    bell(m, chord_t, LENGTH - chord_t, amp, decay=0.55)
bell(C7, chord_t + 0.02, LENGTH - chord_t, 0.05, decay=0.35)

peak = max(abs(v) for v in buf)
scale = 0.85 / peak
out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "3ds", "art", "jingle.wav")
with wave.open(out, "wb") as w:
    w.setnchannels(2)  # the same on both sides
    w.setsampwidth(2)
    w.setframerate(RATE)
    w.writeframes(b"".join(struct.pack("<hh", s, s) for s in (int(max(-1, min(1, v * scale)) * 32767) for v in buf)))
print(f"{out}: {LENGTH} s")
