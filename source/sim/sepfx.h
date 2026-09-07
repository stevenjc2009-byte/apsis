// APSIS — the puff of gas a decoupler leaves behind. Phase 20.
//
// steve, 2026-08-24: *"make sure there's ... particles when you use a separator"*.
//
// WHAT WAS THERE BEFORE: NOTHING
// -------------------------------
// The whole staging path — stagingNext, stagingFire, craftBodySplit, craftBodyRebuild,
// craftBodySeparate — moved mass and applied an impulse and emitted not one triangle. A
// stage separation was therefore invisible except as a consequence: the rocket got shorter
// and something started falling away. On a 3.0-inch screen, at the zoom a launch is flown
// at, that reads as a glitch rather than as an event.
//
// WHY A SIM MODULE AND NOT A RENDERER
// ------------------------------------
// The same split sim/explosion.h took, for the same reason and in the same words:
// everything here is a number that changes over time — how far a blob of gas has travelled
// by frame n, how big it is, how transparent — and not one of those is a triangle. Put them
// in scene/world.c and the only way to find out whether a puff fades to nothing instead of
// sticking on screen for ever is to stage a rocket and watch. Put them here and the PC
// suite walks the whole life of one in a loop.
//
// WHAT A SEPARATION ACTUALLY LOOKS LIKE
// --------------------------------------
// A decoupler is a small charge in a ring around the seam. The gas leaves ACROSS the stack,
// from between the two stages, because that is the only place it can go — the rocket is in
// the way both up and down. So this is a fan of blobs to port and starboard of the seam, not
// a sphere, and its axis is the decoupler's own rotation within the craft, exactly as
// craftBodySeparate's impulse axis is.
//
// "Across" means along the part's local +-X, because craft space puts +y along the rocket's
// own up (sim/craft.h) and an inline decoupler at rot 0 shares that axis. Writing it as
// +-90 degrees instead is the bug the first emulator run caught; the note in puffAngle has
// the photograph.
//
// Each blob is born fast and small and slows as it grows, on an exponential drag — the
// visible signature of gas dumping into ambient air. In vacuum it would keep going, and
// this does not model that: the difference over a 0.55 s life is a couple of metres at a
// zoom where the rocket is forty pixels tall, and an ambient-density input would be a
// second thing to get wrong for no picture.
//
// COLOUR: white-hot at the instant of firing, cooling to pale grey smoke. Three stops,
// walked piecewise-linearly, for the reason sim/explosion.h gives — a formula would have
// to be tuned until it happened to pass through the right colours, and the stops ARE the
// tuning.
//
// NO CLOCK, NO ALLOCATION, NO RANDOMNESS
// ---------------------------------------
// `age` advances by the dt it is handed. Nothing here allocates. Nothing calls rand(): the
// blob angles are a fixed fan and the same separation draws the same puff every time, which
// is what keeps a screenshot comparison in tools/ worth anything.

#pragma once

#include <stdbool.h>

#include "sim/wvec2.h"

// Simultaneous separation events. Two is the realistic worst case (a stage-linked pair of
// decouplers firing on one press, see world.c's stage_link handling), four is that with
// room for a player mashing the button, and the pool costs 4 * 28 bytes of BSS.
#define SEPFX_MAX 4

// Blobs per event. Eight is four a side: enough that the fan reads as a spray rather than
// as two lumps, few enough that a full pool is 32 quads and not a fill-rate cliff.
#define SEPFX_PUFFS 8

// Seconds from firing to gone. Shorter than an explosion's 1.10 s because a separation is
// a bang and not a fire — a puff that lingered would read as damage.
#define SEPFX_LIFE 0.55f

// Metres per second outward at birth, for a puff of scale 1, and the exponential drag in
// reciprocal seconds that brings it to a stop. At these figures a blob travels about 2.3 m
// over its life, which is roughly one stack diameter — the seam visibly clears itself.
#define SEPFX_SPEED 9.0f
#define SEPFX_DRAG  3.0f

// Blob radius in metres at birth and at death, for a puff of scale 1. Growth is on a
// square root, so it is nearly all of its final size within the first few frames and then
// coasts — the same curve and the same reasoning as an explosion's radius.
#define SEPFX_R0 0.35f
#define SEPFX_R1 1.60f

// The fraction of the life spent fully opaque before the fade starts.
#define SEPFX_SOLID_FRAC 0.25f

// How far off the seam's perpendicular the fan spreads, in radians. Four angles a side,
// symmetric about the perpendicular.
#define SEPFX_SPREAD 0.45f

typedef struct {
	wvec2 pos;     // world metres, the seam
	float rot;     // the decoupler's rotation within the craft; gas leaves at +-90 deg to it
	float scale;   // the decoupler's width in metres; a big separator makes a big puff
	float age;     // seconds since firing; >= SEPFX_LIFE means dead
	bool  live;
} SepFx;

typedef struct {
	SepFx e[SEPFX_MAX];
} SepFxPool;

// Empty the pool. Call at world init and on load — a puff is a half-second event and
// nothing about it should survive a save, the same rule the fireball pool follows.
void sepfxInit(SepFxPool *p);

// Record a separation at `pos`, with the decoupler's `rot` and its width in metres. Returns
// the slot used, which is never -1: a full pool evicts its oldest rather than refusing, so
// a separation that happened is always a separation that was seen.
int sepfxSpawn(SepFxPool *p, wvec2 pos, float rot, float scale_m);

// Advance every live event by `dt` seconds and retire the ones that have run out. Negative
// or zero dt advances nothing, which is what a paused frame should do.
void sepfxStep(SepFxPool *p, float dt);

// How many slots are currently live. Zero on almost every frame of almost every flight,
// which is what lets scene/world.c skip the whole draw with one compare.
int sepfxLive(const SepFxPool *p);

// Read blob `k` of event `i` as the renderer wants it: centre in world metres, radius in
// metres, and a straight RGBA in 0..1. Returns false — writing nothing — for an index out
// of range or a slot that is not live, so the caller's loop is `for (i) for (k) if
// (sample) draw`.
//
// Every output pointer is optional except that asking for none of them is pointless.
bool sepfxSample(const SepFxPool *p, int i, int k,
                 wvec2 *pos, float *radius_m,
                 float *r, float *g, float *b, float *a);
