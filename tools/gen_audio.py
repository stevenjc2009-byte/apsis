#!/usr/bin/env python3
"""APSIS -- the audio generator (Phase 10.6).

Emits every sound in the game from ONE deterministic pass of pure-stdlib synthesis:
NOTHING is sampled, recorded, or downloaded -- every waveform here is built out of sine
partials, seeded noise and simple filters, the same standing rule BRANDING.md states for
the atlas ("Everything here is original work"). See BRANDING.md, "Audio direction", for
the five-sentence spec this file exists to satisfy.

Emits:
    data/snd_engine.bin      seamlessly looping engine rumble, neutral reference pitch
    data/snd_ignition.bin    rising hiss into the rumble
    data/snd_stage.bin       sharp mechanical clack
    data/snd_ui_tick.bin     soft short tick
    data/snd_ui_ok.bin       lower confirm
    data/snd_fail.bin        dull crunch (deliberately NOT an explosion)
    source/gen/audio_manifest.h   sample counts / durations, GENERATED, so audio.c never
                                   hardcodes a buffer length

Run it from anywhere:      python3 tools/gen_audio.py
Check it without writing:  python3 tools/gen_audio.py --check

WHY .bin AND NOT .pcm
----------------------
The obvious extension for raw PCM is .pcm. It is NOT used here. The Makefile task for
this file was "add source/audio to SOURCES -- that is the ONLY Makefile line you may
add", and the project's own Makefile only defines a bin2s embedding rule for two
extensions: %.bin.o %_bin.h : %.bin (used by data/parts_atlas.bin) and the equivalent
for .txt. There is no generic "any extension in data/" rule -- devkitPro's base_rules
and the project's own Makefile both pattern-match on the literal extension -- so a
data/snd_engine.pcm would fail to build ("No rule to make target 'snd_engine.pcm.o'")
without a second Makefile line, which was explicitly out of scope. Using .bin instead
reuses the EXACT rule parts_atlas.bin already goes through: same bin2s mechanism, same
DATA := data wiring, zero new Makefile surface. source/audio/audio.c documents the
resulting symbol names (bin2s turns "snd_engine.bin" into "snd_engine_bin" /
"snd_engine_bin_size", the same way "parts_atlas.bin" became "parts_atlas_bin" for
source/gfx/atlas.c).

DETERMINISM
-----------
Every random draw goes through `random.Random(SEED)` with a fixed, sound-specific seed,
every trig argument is computed directly from integer sample/cycle indices rather than
accumulated in a running float phase (accumulation drifts; direct computation from `n`
does not), and floats are only ever rounded down to int16 at the very last step. Two runs
of this script byte-for-byte agree -- verified below with --check and with sha256.
"""

import argparse
import hashlib
import math
import os
import random
import struct
import sys

# --------------------------------------------------------------------------------------
# Format. 32000 Hz because that is the 3DS DSP's native rate (AUDIO_SAMPLE_RATE in the
# manifest mirrors NDSP_SAMPLE_RATE) -- playing back at the native rate means the "neutral
# pitch" reference the engine loop is synthesised at needs no resampling at throttle 0.
# --------------------------------------------------------------------------------------
SAMPLE_RATE = 32000
PEAK_DBFS = -3.0
PEAK_TARGET = 10.0 ** (PEAK_DBFS / 20.0)


# --------------------------------------------------------------------------------------
# Small DSP toolbox. No numpy -- these sounds are a few hundred milliseconds each, so a
# plain Python loop is well under a second even for the longest one, and stdlib-only is
# the standing rule.
# --------------------------------------------------------------------------------------
def clamp(x, lo, hi):
    return lo if x < lo else (hi if x > hi else x)


def lerp(a, b, t):
    return a + (b - a) * t


def normalize_peak(samples, target=PEAK_TARGET):
    """Scales so the loudest sample sits at `target` (linear, not dB). A silent buffer
    (peak ~0) is returned unchanged rather than divided by near-zero."""
    peak = max((abs(s) for s in samples), default=0.0)
    if peak <= 1e-9:
        return list(samples)
    g = target / peak
    return [s * g for s in samples]


def apply_fade(samples, fade_in_ms, fade_out_ms, rate=SAMPLE_RATE):
    """Linear in/out ramp over the given millisecond windows, so nothing clicks on its
    own front or back edge. NOT used on the engine loop -- see gen_engine()."""
    n = len(samples)
    out = list(samples)
    fin = int(round(rate * fade_in_ms / 1000.0))
    for i in range(min(fin, n)):
        out[i] *= i / fin
    fout = int(round(rate * fade_out_ms / 1000.0))
    for i in range(min(fout, n)):
        out[n - 1 - i] *= i / fout
    return out


def circular_box_blur(x, window, passes):
    """A box-car low-pass applied with WRAPPED (modulo) indices, `passes` times (three
    box passes approximate a Gaussian well enough for a noise texture and stay integer-
    cheap). Because every tap wraps at len(x) instead of reading past the end, the
    filtered signal is exactly as periodic as the input -- an ordinary running-average
    IIR has state that does not know where the loop point is and would leave a seam.
    This is what makes the engine's noise TEXTURE loop-safe, on top of the tonal
    partials' own exact-cycle-count trick below."""
    n = len(x)
    y = list(x)
    half = window // 2
    for _ in range(passes):
        z = [0.0] * n
        acc = sum(y[(i) % n] for i in range(-half, half + 1))
        z[0] = acc / window
        for i in range(1, n):
            acc += y[(i + half) % n] - y[(i - half - 1) % n]
            z[i] = acc / window
        y = z
    return y


def to_pcm16(samples):
    out = bytearray(len(samples) * 2)
    off = 0
    for s in samples:
        v = int(round(clamp(s, -1.0, 1.0) * 32767.0))
        struct.pack_into("<h", out, off, v)
        off += 2
    return bytes(out)


def print_ascii_envelope(name, samples, rate, width=60, height=10):
    """A cheap stand-in for gfx/audio_proof.png. Rendering an actual waveform PNG would
    need a small rasteriser on top of the zlib-only PNG writer gen_atlas.py already has,
    which is more machinery than "can a human see the shape" needs -- an ASCII peak
    envelope answers that with no new code at all, which is the option the task
    explicitly allows in place of a PNG."""
    n = len(samples)
    cols = min(width, n) if n else 0
    print("  %s  (%d samples, %.1f ms)" % (name, n, 1000.0 * n / rate))
    if cols == 0:
        print("    (empty)")
        return
    block = n / cols
    peaks = []
    for c in range(cols):
        lo = int(c * block)
        hi = max(lo + 1, int((c + 1) * block))
        seg = samples[lo:hi]
        peaks.append(max(abs(s) for s in seg) if seg else 0.0)
    for row in range(height, 0, -1):
        thresh = row / height
        line = "".join("#" if p >= thresh else (":" if p >= thresh * 0.5 else " ") for p in peaks)
        print("    |%s|" % line)
    print("    +" + "-" * cols + "+")


# --------------------------------------------------------------------------------------
# ENGINE -- a seamlessly looping low rumble. BRANDING.md: "a low looping rumble, pitch
# and volume driven by throttle and ambient pressure." This buffer is the NEUTRAL
# reference pitch; source/audio/audio.c's ENGINE_RATE_MIN/MAX bend it away from here.
#
# HOW THE LOOP IS GUARANTEED CLICK-FREE
# --------------------------------------
# Pick an exact integer sample count for the loop, `loop_samples`. Every tonal partial's
# phase is then computed directly as
#
#     phase(n) = 2*pi * cycles * n / loop_samples          (cycles: a whole integer)
#
# rather than by accumulating a running phase increment sample by sample (accumulation
# compounds float error over thousands of samples; this formula recomputes fresh from n
# every time, so its only error is one float division and one sin() call, independent of
# how far into the loop n is). Because `cycles` is an integer, the natural continuation
# of that formula at n = loop_samples gives phase = 2*pi*cycles*(exact integer number of
# full turns) = phase(0) modulo 2*pi -- i.e. sample loop_samples of the UNBOUNDED periodic
# signal is (up to float rounding of pi itself, ~1e-16 relative) identical to sample 0.
# The sequence "...,buffer[loop_samples-1], buffer[0], buffer[1],..." is therefore exactly
# what continuous, non-looping generation would have produced at
# "...,loop_samples-1, loop_samples, loop_samples+1,...": there is no seam to click on.
#
# The noise TEXTURE layered under the tones is made loop-safe the same way in spirit: it
# is filtered with circular_box_blur(), whose wrapped taps make the filtered noise exactly
# periodic too, instead of an ordinary IIR whose internal state has no idea where the loop
# point is.
#
# Consequently this buffer gets NO fade-in/out. Fading would multiply an exactly periodic
# signal by a non-periodic envelope, which (a) is not needed -- the wrap is already
# continuous by construction -- and (b) would make the loop audibly swell and die every
# cycle instead of sounding like a steady-state engine, which defeats the point of a loop.
# --------------------------------------------------------------------------------------
def gen_engine():
    duration_s = 0.6
    loop_samples = int(round(duration_s * SAMPLE_RATE))  # 19200

    # unit_hz is what one whole cycle over the loop is worth in Hz; any integer multiple
    # of it closes an exact number of cycles by the end of the buffer.
    unit_hz = SAMPLE_RATE / loop_samples  # 32000/19200 = 1.6667 Hz

    fundamental_cycles = 33  # 33 * unit_hz = 55.0 Hz exactly -- a low rumble register
    partials = [
        (fundamental_cycles, 1.00),        # 55.00 Hz -- the body of the rumble
        (fundamental_cycles + 1, 0.55),    # 56.67 Hz -- beats against the fundamental at
                                            # ~1.67 Hz, the slow "wobble" a real engine has
        (fundamental_cycles * 2, 0.35),    # 110.00 Hz -- first harmonic, gives it body
        (fundamental_cycles * 3, 0.12),    # 165.00 Hz -- second harmonic, thin and high
    ]

    # cos(), not sin(): every partial's cycle count is an integer, so ANY constant phase
    # offset still closes exactly at loop_samples -- periodicity only needs the FREQUENCY
    # to be an integer number of cycles/loop, not any particular starting phase. Starting
    # each partial at cos(0) = a peak, rather than sin(0) = a zero-crossing, means n=0's
    # derivative is zero for every partial individually. That matters because the loop
    # seam sits exactly at n=0: a zero-crossing is where a sine is changing FASTEST, so
    # starting there (as sin() would) puts the seam at the steepest part of the whole
    # waveform, and a first attempt at this file measured a seam delta 54% of the largest
    # interior delta as a result -- not a bug in the periodicity math, just a bad choice of
    # where in the cycle to put the cut. cos() puts the seam at the FLATTEST part instead,
    # which is what "click-free" actually wants: small delta, not just an exact one.
    tonal = [0.0] * loop_samples
    for cycles, amp in partials:
        w = 2.0 * math.pi * cycles / loop_samples
        for n in range(loop_samples):
            tonal[n] += amp * math.cos(w * n)

    rng = random.Random(0x4E67)
    noise = [rng.uniform(-1.0, 1.0) for _ in range(loop_samples)]
    texture = circular_box_blur(noise, window=9, passes=3)

    mixed = [tonal[n] * 0.75 + texture[n] * 0.35 for n in range(loop_samples)]
    mixed = normalize_peak(mixed)
    return mixed  # NO apply_fade() -- see the block comment above.


# --------------------------------------------------------------------------------------
# IGNITION -- "a rising hiss into the rumble." Broadband noise, brightest and quietest at
# the start, sweeping darker as it swells, with the engine's own 55 Hz fundamental fading
# in underneath for the last part of the sound so it audibly hands off into the engine
# loop's own register rather than just stopping. A one-shot, so (unlike the engine) it
# gets ordinary edge fades.
# --------------------------------------------------------------------------------------
def gen_ignition():
    duration_s = 0.8
    n = int(round(duration_s * SAMPLE_RATE))
    rng = random.Random(0x16171)
    noise = [rng.uniform(-1.0, 1.0) for _ in range(n)]

    out = [0.0] * n
    lp_state = 0.0
    for i in range(n):
        t = i / (n - 1) if n > 1 else 0.0
        # One-pole low-pass coefficient sweeping DOWN over the sound's lifetime: a big
        # alpha tracks the noise closely (bright hiss), a small one smooths it heavily
        # (dark/rumbling). The HIGH-passed residual (noise minus its own low-pass) is
        # the actual "hiss" component.
        alpha = lerp(0.85, 0.03, t)
        lp_state += alpha * (noise[i] - lp_state)
        hiss = noise[i] - lp_state
        env = t ** 1.5  # rising crescendo, BRANDING's "rising"

        engine_blend = 0.0
        if t > 0.55:
            bt = (t - 0.55) / 0.45
            engine_blend = (bt * bt) * 0.5 * math.sin(2.0 * math.pi * 55.0 * i / SAMPLE_RATE)

        out[i] = env * hiss * 0.9 + engine_blend

    out = normalize_peak(out)
    out = apply_fade(out, fade_in_ms=3.0, fade_out_ms=12.0)
    return out


# --------------------------------------------------------------------------------------
# STAGE -- "a single sharp mechanical clack." A fast-decaying broadband impact transient
# plus two short, INHARMONIC ringing partials. Inharmonic (not integer multiples of one
# another) is what reads as struck metal instead of a musical note.
# --------------------------------------------------------------------------------------
def gen_stage():
    duration_s = 0.15
    n = int(round(duration_s * SAMPLE_RATE))
    rng = random.Random(0x57A6E)
    out = [0.0] * n

    tau_click = 0.006  # 6 ms -- the impact itself
    for i in range(n):
        t = i / SAMPLE_RATE
        out[i] += rng.uniform(-1.0, 1.0) * math.exp(-t / tau_click)

    for freq, amp, tau in ((1800.0, 0.5, 0.020), (2750.0, 0.3, 0.014)):
        w = 2.0 * math.pi * freq / SAMPLE_RATE
        for i in range(n):
            t = i / SAMPLE_RATE
            out[i] += amp * math.sin(w * i) * math.exp(-t / tau)

    out = normalize_peak(out)
    out = apply_fade(out, fade_in_ms=0.5, fade_out_ms=5.0)
    return out


# --------------------------------------------------------------------------------------
# UI TICK -- "a soft tick." A couple of cycles of a mid-high tone, fast decay, soft
# attack so it never reads as a click.
# --------------------------------------------------------------------------------------
def gen_ui_tick():
    duration_s = 0.05
    n = int(round(duration_s * SAMPLE_RATE))
    freq = 1400.0
    tau = 0.012
    w = 2.0 * math.pi * freq / SAMPLE_RATE
    out = [math.sin(w * i) * math.exp(-(i / SAMPLE_RATE) / tau) for i in range(n)]
    out = normalize_peak(out)
    out = apply_fade(out, fade_in_ms=2.0, fade_out_ms=8.0)
    return out


# --------------------------------------------------------------------------------------
# UI OK -- "a lower confirm." Two short low notes, the second higher than the first (a
# rising interval reads as affirmative), both lower in pitch and a little longer than the
# tick so the two are never confused for one another.
# --------------------------------------------------------------------------------------
def gen_ui_ok():
    duration_s = 0.12
    n = int(round(duration_s * SAMPLE_RATE))
    notes = [(520.0, 0.000, 0.05), (700.0, 0.045, 0.07)]  # freq, start_s, note_dur_s
    out = [0.0] * n
    for freq, start_s, note_dur in notes:
        start_i = int(round(start_s * SAMPLE_RATE))
        tau = note_dur * 0.5
        w = 2.0 * math.pi * freq / SAMPLE_RATE
        for i in range(start_i, n):
            t = (i - start_i) / SAMPLE_RATE
            out[i] += math.sin(w * (i - start_i)) * math.exp(-t / tau)
    out = normalize_peak(out)
    out = apply_fade(out, fade_in_ms=2.0, fade_out_ms=10.0)
    return out


# --------------------------------------------------------------------------------------
# FAIL -- "one dull crunch. No stock explosion." Heavily low-passed noise (that is the
# "dull"), a quick 4 ms attack so the front edge is not itself a click, and a short
# exponential decay -- explicitly NOT the long low boom + ringing tail that would read as
# a stock explosion sound.
# --------------------------------------------------------------------------------------
def gen_fail():
    duration_s = 0.4
    n = int(round(duration_s * SAMPLE_RATE))
    rng = random.Random(0xFA17)
    noise = [rng.uniform(-1.0, 1.0) for _ in range(n)]

    filtered = [0.0] * n
    lp = 0.0
    alpha = 0.06  # heavy smoothing -- "dull", not bright/crackly
    for i, x in enumerate(noise):
        lp += alpha * (x - lp)
        filtered[i] = lp

    tau = 0.09
    out = [0.0] * n
    for i in range(n):
        t = i / SAMPLE_RATE
        attack = min(1.0, t / 0.004)
        env = math.exp(-t / tau)
        out[i] = filtered[i] * env * attack

    out = normalize_peak(out)
    out = apply_fade(out, fade_in_ms=0.0, fade_out_ms=15.0)
    return out


# --------------------------------------------------------------------------------------
# Manifest. Mirrors source/gen/atlas_uv.h's house style: a GENERATED header the C side
# includes so a size can never be hand-typed out of sync with what was actually emitted.
# --------------------------------------------------------------------------------------
SOUNDS = [
    # (id, generator, loops)
    ("engine",   gen_engine,   True),
    ("ignition", gen_ignition, False),
    ("stage",    gen_stage,    False),
    ("ui_tick",  gen_ui_tick,  False),
    ("ui_ok",    gen_ui_ok,    False),
    ("fail",     gen_fail,     False),
]


def write_manifest(built):
    L = []
    A = L.append
    A("// APSIS -- audio asset manifest. GENERATED by tools/gen_audio.py -- DO NOT EDIT.")
    A("//")
    A("// Re-run the script instead. Every sound's sample count and duration are computed")
    A("// once, here, at generation time, so source/audio/audio.c never hardcodes a buffer")
    A("// length -- the same reasoning as source/gen/atlas_uv.h for the part atlas.")
    A("//")
    A("// The raw PCM bytes are NOT in this file. They are embedded straight into .rodata")
    A("// by bin2s from data/snd_*.bin (see the Makefile's DATA rule and tools/gen_audio.py's")
    A('// "WHY .bin AND NOT .pcm" note), and source/audio/audio.c #includes each of those')
    A('// bin2s-generated headers directly -- e.g. "snd_engine_bin.h" -- exactly as')
    A('// source/gfx/atlas.c does for "parts_atlas_bin.h".')
    A("")
    A("#pragma once")
    A("")
    A("#include <stdbool.h>")
    A("")
    A("// The 3DS DSP's native rate. Every emitted .bin is PCM16 mono at this rate; the")
    A("// engine loop is synthesised at throttle-0 neutral pitch and audio.c bends the")
    A("// PLAYBACK rate away from here to change pitch with throttle.")
    A("#define AUDIO_SAMPLE_RATE %d" % SAMPLE_RATE)
    A("")
    A("typedef enum {")
    for sound_id, _, _ in built:
        A("\tAUDIO_SND_%s," % sound_id.upper())
    A("\tAUDIO_SND_COUNT")
    A("} AudioSoundId;")
    A("")
    A("typedef struct {")
    A("\tconst char *name;")
    A("\tunsigned    samples;   // sample COUNT, not bytes -- matches ndspWaveBuf::nsamples")
    A("\tfloat       seconds;")
    A("\tbool        loops;     // true only for AUDIO_SND_ENGINE")
    A("} AudioAssetInfo;")
    A("")
    A("static const AudioAssetInfo audio_assets[AUDIO_SND_COUNT] = {")
    for sound_id, n_samples, loops in built:
        seconds = n_samples / float(SAMPLE_RATE)
        A('\t{ "%s", %d, %.6ff, %s },' % (sound_id, n_samples, seconds, "true" if loops else "false"))
    A("};")
    A("")
    return "\n".join(L) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--check", action="store_true",
                     help="generate in memory and compare against the files on disk; "
                          "exit 1 if they differ. Writes nothing.")
    args = ap.parse_args()

    # Self-locating, so the script can be run from anywhere -- the pattern used by
    # code-vault/wiki-search.py and tools/gen_atlas.py on this machine.
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    built = []       # (id, n_samples, loops) for the manifest
    pcm_targets = []  # (path, bytes) for the .bin files
    print("APSIS audio synthesis -- %d Hz, peak target %.1f dBFS" % (SAMPLE_RATE, PEAK_DBFS))
    print()
    for sound_id, generator, loops in SOUNDS:
        samples = generator()
        pcm = to_pcm16(samples)
        built.append((sound_id, len(samples), loops))
        pcm_targets.append((os.path.join(root, "data", "snd_%s.bin" % sound_id), pcm))
        print_ascii_envelope("snd_%s.bin" % sound_id, samples, SAMPLE_RATE)
        print()

    manifest = write_manifest(built)
    targets = pcm_targets + [
        (os.path.join(root, "source", "gen", "audio_manifest.h"), manifest.encode("utf-8")),
    ]

    if args.check:
        bad = 0
        for path, data in targets:
            try:
                with open(path, "rb") as f:
                    on_disk = f.read()
            except OSError:
                print("MISSING  %s" % os.path.relpath(path, root))
                bad += 1
                continue
            if on_disk != data:
                print("DIFFERS  %s" % os.path.relpath(path, root))
                bad += 1
            else:
                print("same     %s  (%d bytes, sha256 %s)"
                      % (os.path.relpath(path, root), len(data),
                         hashlib.sha256(data).hexdigest()[:16]))
        return 1 if bad else 0

    total = 0
    for path, data in targets:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        print("wrote %-28s %7d bytes  sha256 %s"
              % (os.path.relpath(path, root), len(data),
                 hashlib.sha256(data).hexdigest()[:16]))
        if path.endswith(".bin"):
            total += len(data)

    print()
    print("total PCM going into the binary: %d bytes (%.1f KB)" % (total, total / 1024.0))
    return 0


if __name__ == "__main__":
    sys.exit(main())
