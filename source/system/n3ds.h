// APSIS -- New 3DS hardware probe and speedup request. Lives in source/system because
// it is process-wide plumbing, not a subsystem: one call at boot, three trivial getters,
// nothing else. Makefile.host does not compile this folder (it globs source/sim and
// tests only), so there is no host test for it by design -- every function below is kept
// short enough to be checked by reading.
//
// ================================================================================
// THE CONTRACT WITH THE FRAME BUDGET -- read this before touching anything here.
//
// The Old 3DS, at its 268 MHz clock, is the project's PRIMARY BASELINE. Every design
// number in PLAN.md and HARDWARE-TESTS.md -- including the 13.00 ms frame-budget target
// -- was measured on Old hardware, and it must stay honest: if a frame fits the budget
// only because a New 3DS boosted itself, the measurement lies.
//
// What n3dsInit() does therefore WIDENS HEADROOM on a New 3DS and nothing more. It is
// free headroom for terrain streaming, physics catch-up, load spikes -- never something
// the per-frame work may depend on. No code outside this file may branch gameplay on
// being boosted; n3dsLabel()/n3dsIsNew() exist so a future UI can SAY which console it
// is on, not so the game can behave differently on each.
// ================================================================================
//
// DETECTION API NOTE -- the master spec says osGetModel() comparing MODEL_NINTENDO_3DS
// against MODEL_NEW_3DS. That API does not exist in the libctru this toolchain ships
// (grep C:/devkitPro/libctru/include: neither symbol is declared). APT_CheckNew3DS()
// answers the identical question -- "is this a New 3DS?" -- through the APT service,
// which libctru has already initialised before main() runs, so it is the same probe on
// this SDK and needs no service bring-up of its own. If libctru is ever upgraded past
// the version that adds osGetModel(), swapping it in changes nothing else in this file.

#pragma once

#include <stdbool.h>

// Probes the console model once and caches the answer for the life of the process; on a
// New 3DS it additionally requests the 804 MHz clock + L2 cache via osSetSpeedupEnable().
// Always returns true: like audioInit(), there is no outcome here worth stopping the boot
// over. An unknown or failed probe falls back to the Old 3DS baseline, which is the
// conservative answer -- the game is already correct without any boost.
bool n3dsInit(void);

// True only on a New 3DS, and only after n3dsInit() ran. Safe to call at any time,
// including before init: false is the conservative default and every caller treats it
// as "assume the baseline".
bool n3dsIsNew(void);

// "NEW3DS" or "OLD3DS" -- fixed string literals, no allocation, stable addresses, safe
// to print or draw at any time from anywhere. Init itself prints NOTHING (there may be
// no console at boot, and scene/editor takes the bottom screen away entirely), so this
// is how the result reaches the player: whenever some future UI wants to show it.
const char *n3dsLabel(void);
