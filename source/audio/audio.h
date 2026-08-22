// APSIS -- audio runtime. PLAN.md 10.6: engine rumble, staging, ignition, UI, failure,
// budgeted against the 1.0 ms audio allocation. BRANDING.md, "Audio direction", is the
// spec this module exists to satisfy; it is quoted inline below where each function
// implements one of its five sentences.
//
// ================================================================================
// READ THIS FIRST -- ndspInit() FAILS ON REAL HARDWARE WITH NO DUMPED DSP FIRMWARE.
//
// The 3DS's audio DSP does not boot from a binary libctru ships (it is Nintendo's
// copyrighted firmware); ndsp needs it dumped to sdmc:/3ds/dspfirm.cdc by the console
// owner first. THAT IS THE NORMAL, DEFAULT STATE OF A FRESH 3DS. Nobody does this step
// unless they specifically set their console up for homebrew audio, so ndspInit()
// failing is not an edge case to shrug off -- it is closer to the common case.
//
// THIS IS A HARDWARE-ONLY FAILURE MODE. Azahar (and Citra before it) ships its own
// bundled/HLE DSP implementation and ndspInit() ALWAYS SUCCEEDS there. Testing this
// module in the emulator proves nothing about the no-firmware path -- it can only be
// exercised on real hardware with the firmware deliberately left undumped. See
// HARDWARE-TESTS.md.
//
// audioInit() treats an ndspInit() failure as EXPECTED, not as an error to propagate:
// it records an internal "no audio" flag and still returns true (the game keeps
// booting), and every other function below becomes a silent no-op for the rest of the
// process. Nothing in this file may ever take down a frame or an init path because
// audio could not start -- a rocket has never failed to reach orbit for lack of an
// engine sound.
// ================================================================================
//
// CHANNEL BUDGET -- see audio.c's CHN_* constants for the full reasoning. Short
// version: 1 channel for the looping engine voice + 4 for a round-robin one-shot pool
// = 5 of the 3DS's 24 ndsp channels. Nineteen are left completely untouched.

#pragma once

#include <stdbool.h>

#include "gen/audio_manifest.h"

// AudioSoundId (the generated enum -- AUDIO_SND_ENGINE, AUDIO_SND_IGNITION,
// AUDIO_SND_STAGE, AUDIO_SND_UI_TICK, AUDIO_SND_UI_OK, AUDIO_SND_FAIL) under the name
// this header's public API uses.
typedef AudioSoundId AudioSound;

// Sets up ndsp and copies every synthesised sound into linear memory ready to play.
//
// Returns true whenever the game may safely continue booting -- which is ALWAYS,
// including when there is no usable audio hardware. It returns false only if ndsp
// itself came up but something after that (a linear allocation) failed, which on a
// system with working audio and normal free memory is not expected to happen; even
// then the caller should carry on exactly as if audio were merely unavailable, because
// audioAvailable() already reports that correctly. There is no return value that means
// "abort the game".
bool audioInit(void);

// Tears down every channel and frees every linear buffer this module owns. Safe to
// call even if audioInit() never ran or never had real audio (a no-op in that case).
void audioExit(void);

// True once ndsp is actually driving sound; false for the rest of the process on a
// console with no dumped DSP firmware, or before audioInit() has run. Callers do not
// need to check this before calling any other function here -- every one of them is
// already a no-op when audio is unavailable -- it exists for UI code that wants to
// know whether to show an "audio unavailable" indicator, if that is ever wanted.
bool audioAvailable(void);

// Fires a one-shot sound on the round-robin pool. BRANDING.md: "Staging: a single
// sharp mechanical clack", "UI: two sounds total -- a soft tick and a lower confirm",
// "Failure: one dull crunch. No stock explosion." Passing AUDIO_SND_ENGINE is invalid
// (the engine voice is driven only by audioEngine() below) and is silently ignored --
// see audio.c for why silently rather than asserting.
void audioPlay(AudioSound id);

// Master volume, 0..1, multiplying every channel's mix. The settings store drives it;
// default 1.0 until something says otherwise.
void audioSetMaster(float m);

// Drives the looping engine voice for one frame. BRANDING.md: "Engine: a low looping
// rumble, pitch and volume driven by throttle and ambient pressure. Cuts to
// near-silence outside atmosphere."
//
//   on              false stops the voice (silences it; does not tear down the
//                   channel, so turning it back on is instant, no re-init cost).
//   throttle        0..1. Values outside that range are CLAMPED, not rejected --
//                   this is called from a per-frame sim path with nowhere to send an
//                   error, the same convention sim/plume.h's plumeShape() uses.
//   pressure_ratio  ambient density normalised 0..1 (1 = sea level, 0 = vacuum) --
//                   exactly what atmosphereDensity() returns and what sim/engine.h and
//                   sim/plume.h already consume, so the engine's throttle, its plume
//                   and its sound never disagree about what altitude the craft is at.
//
// The actual gain/pitch curve lives in ONE place in audio.c (the ENGINE_* constants)
// so it can be re-tuned in a single edit.
void audioEngine(bool on, float throttle, float pressure_ratio);

// Called once per frame by the active scene. Does not requeue the engine loop -- a
// wave buffer added with looping=true replays itself forever on the DSP side without
// help -- it is a defensive re-arm for the (not expected, not provable-impossible)
// case where the engine channel falls silent while the game still thinks it is on.
// See audio.c.
void audioUpdate(void);
