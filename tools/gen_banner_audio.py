#!/usr/bin/env python3
"""APSIS -- CIA banner audio generator (PLAN.md 10.2).

Emits gfx/banner.wav: ~2.0s of a low engine-ignition swell fading into a
quiet sustained tone, per BRANDING.md "The CIA banner" ("a short low
engine-ignition swell, ~2 seconds, fading into a quiet tone. Original,
generated or recorded -- not sampled from anything.")

Synthesised from three layered, time-shaped signals:
  - a low-pass-filtered noise burst (the ignition hiss),
  - a rumble made of a few low sine partials with slow vibrato (the engine),
  - a quiet single sustained tone that the rumble decays into.

Pure stdlib -- wave, math, struct, random -- with a FIXED random seed, so the
clip is original audio and the script is deterministic and re-runnable.

Run it from anywhere: python tools/gen_banner_audio.py
"""

import hashlib
import math
import os
import random
import struct
import sys
import wave

SAMPLE_RATE = 32000
DURATION_S = 2.0
N = int(SAMPLE_RATE * DURATION_S)
SEED = 20260819  # fixed -- determinism, not calendar significance


def smoothstep(edge0, edge1, x):
    if edge0 == edge1:
        return 0.0 if x < edge0 else 1.0
    t = (x - edge0) / (edge1 - edge0)
    t = 0.0 if t < 0.0 else (1.0 if t > 1.0 else t)
    return t * t * (3.0 - 2.0 * t)


def noise_env(t):
    """The ignition hiss: rises fast, then fades out as the rumble takes
    over."""
    rise = smoothstep(0.0, 0.35, t)
    decay = math.exp(-max(0.0, t - 0.35) * 4.0)
    return rise * decay


def rumble_env(t):
    """The engine swell: rises, sustains, then decays into the tail tone."""
    rise = smoothstep(0.1, 0.5, t)
    sustain = 1.0 if t < 1.0 else math.exp(-(t - 1.0) * 3.0)
    return rise * sustain


def tone_env(t):
    """The quiet tone the whole clip fades into, well below the rumble's
    peak level."""
    rise = smoothstep(1.2, 1.5, t)
    fall = 1.0 - smoothstep(1.85, 2.0, t)
    return rise * fall * 0.30


def synth():
    rng = random.Random(SEED)
    base_freq = 50.0
    partials = [(1.0, 1.0), (1.5, 0.5), (2.0, 0.3)]
    partial_sum = sum(amp for _, amp in partials)

    samples = [0.0] * N
    lp_state = 0.0
    lp_alpha = 0.15  # one-pole low-pass: dulls white noise into a hiss/thump

    for i in range(N):
        t = i / SAMPLE_RATE

        raw_noise = rng.uniform(-1.0, 1.0)
        lp_state += lp_alpha * (raw_noise - lp_state)
        noise = lp_state * noise_env(t)

        vibrato = 1.0 + 0.01 * math.sin(2.0 * math.pi * 5.0 * t)
        rumble = 0.0
        for mult, amp in partials:
            rumble += amp * math.sin(2.0 * math.pi * base_freq * mult * vibrato * t)
        rumble = (rumble / partial_sum) * rumble_env(t)

        tone = math.sin(2.0 * math.pi * base_freq * t) * tone_env(t)

        samples[i] = noise * 0.4 + rumble * 0.5 + tone * 0.6

    # Short fade-in / fade-out ON TOP of the phase envelopes above, so the
    # hard start/end of the buffer itself never clicks -- the envelopes
    # shape the content, this shapes the edges.
    fade_in = int(0.015 * SAMPLE_RATE)
    fade_out = int(0.03 * SAMPLE_RATE)
    for i in range(fade_in):
        samples[i] *= i / fade_in
    for i in range(fade_out):
        samples[N - 1 - i] *= i / fade_out

    peak = max(abs(s) for s in samples)
    if peak == 0.0:
        raise SystemExit("gen_banner_audio: silent buffer -- envelopes are wrong")
    target = 10.0 ** (-3.0 / 20.0)  # -3 dBFS
    gain = target / peak
    return [s * gain for s in samples]


def to_pcm16_stereo(samples):
    frames = bytearray()
    for s in samples:
        v = int(round(max(-1.0, min(1.0, s)) * 32767))
        frames += struct.pack("<hh", v, v)  # identical L/R -- format ask only
    return bytes(frames)


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    out_path = os.path.join(root, "gfx", "banner.wav")
    os.makedirs(os.path.dirname(out_path), exist_ok=True)

    samples = synth()
    frames = to_pcm16_stereo(samples)

    with wave.open(out_path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SAMPLE_RATE)
        w.writeframes(frames)

    with open(out_path, "rb") as f:
        data = f.read()
    print("wrote %-20s %7d bytes  sha1 %s"
          % (os.path.relpath(out_path, root), len(data), hashlib.sha1(data).hexdigest()[:12]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
