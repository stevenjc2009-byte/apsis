// APSIS — explosions: the fireball a destroyed vehicle leaves behind. Phase 17.2.
//
// steve, 2026-08-23: *"I want them to explode and be destroyed depending on the speed."*
// sim/impact.h decides WHETHER, and this decides WHAT IT LOOKS LIKE and FOR HOW LONG.
//
// WHY A SIM MODULE AND NOT A RENDERER
// ------------------------------------
// Everything here is a number that changes over time: how big the fireball is on frame n,
// how bright, how transparent, when it stops existing. Not one of those is a triangle. Put
// them in scene/world.c and the only way to find out whether a fireball fades to nothing
// instead of sticking on screen for ever is to fly a rocket into a building and watch — put
// them here and the PC suite walks the whole life of an explosion in a loop.
//
// scene/world.c owns exactly one thing: turning `explosionSample`'s centre, radius and
// colour into ATLAS_WHITE quads, the same way the launchpad and the landing legs already
// turn architecture into quads. That is the same split sim/plume.h took, for the same
// reason, and it is why this header has no idea the PICA200 exists.
//
// THE SHAPE OF AN EXPLOSION, IN THREE NUMBERS
// --------------------------------------------
// RADIUS grows fast and then stops: `EXPLOSION_R0 + (peak - EXPLOSION_R0) * sqrt(t/life)`.
// The square root is the point — a linear growth reads as a circle being inflated by a pump,
// and a real detonation is nearly all of its final size within the first few frames and then
// coasts. sqrt is the cheapest curve with that shape and there is no ARM cost worth a table.
//
// COLOUR runs white-hot → Burn orange → Hazard amber → smoke, in that order, because that is
// the order a fireball actually cools through and because three of those four are already
// named in BRANDING.md. It is a piecewise linear walk over four stops rather than a formula:
// a formula would have to be tuned until it happened to pass through the brand colours, and
// the stops ARE the tuning.
//
// ALPHA holds at 1 for the first third and then falls to zero on a squared curve, so the
// fireball is solid while it is growing and thins out as smoke rather than dimming evenly
// from the first frame. A linear fade looks like the screen brightness being turned down.
//
// WHY THE POOL IS SIX
// --------------------
// WORLD_BODY_MAX is 8 (scene/world.c) and a crash can only destroy bodies that exist, but
// the real bound is the eye: six overlapping fireballs is already an unreadable orange smear,
// and a seventh buys nothing. Six also costs 6 * 40 bytes of BSS, which is free, and lets the
// oldest-evicted rule below be exercised by a test that spawns seven.
//
// EVICTION IS OLDEST-FIRST, and deliberately not "refuse when full": a crash that produced no
// fireball because five older ones were still fading would be a silent failure at the exact
// moment the player is looking hardest. The oldest is the faintest, so it is the one whose
// disappearance nobody can see.
//
// NO CLOCK, NO ALLOCATION, NO RANDOMNESS
// ---------------------------------------
// `age` advances by the dt it is handed, so the pool has no idea what time it is and a test
// can run a whole life in four calls. Nothing here allocates. Nothing here calls rand():
// a fireball that differed between two runs of the same crash would make every screenshot
// comparison in tools/ useless, and the shape is busy enough without it.

#pragma once

#include <stdbool.h>

#include "sim/wvec2.h"

// See WHY THE POOL IS SIX.
#define EXPLOSION_MAX 6

// Seconds from spawn to gone. Long enough to read as an event on a 60 Hz handheld (66
// frames), short enough that the wreckage it was covering is visible again before the player
// has finished reacting to it.
#define EXPLOSION_LIFE 1.10f

// Metres. The radius at t = 0 and the radius a MAXIMUM-severity fireball reaches; severity 0
// reaches EXPLOSION_R_MIN_PEAK instead, and impactSeverity interpolates between the two. A
// 12 m/s crash therefore makes a fireball about the size of the rocket, and a 45 m/s one makes
// a fireball about three times that — visibly different without either being off screen.
#define EXPLOSION_R0         1.5f
#define EXPLOSION_R_MIN_PEAK 6.0f
#define EXPLOSION_R_MAX_PEAK 20.0f

// The fraction of the life spent fully opaque before the fade starts. See ALPHA above.
#define EXPLOSION_SOLID_FRAC 0.33f

typedef struct {
	wvec2 pos;    // world metres, where the vehicle was when it stopped being one
	float sev;    // 0..1 from impactSeverity, fixed at spawn — a fireball does not change its mind
	float age;    // seconds since spawn; >= EXPLOSION_LIFE means dead
	bool  live;
} Explosion;

typedef struct {
	Explosion e[EXPLOSION_MAX];
} ExplosionPool;

// Empty the pool. Call at world init and on load — an explosion is a one-second event and
// nothing about it should survive a save (see scene/world.c's restore path, which clears the
// same class of one-frame state for the same reason).
void explosionInit(ExplosionPool *p);

// Add a fireball at `pos` with severity `sev` (clamped to 0..1). Returns the slot it went in,
// which is never -1: a full pool evicts its oldest rather than refusing. See EVICTION.
int explosionSpawn(ExplosionPool *p, wvec2 pos, float sev);

// Advance every live fireball by `dt` seconds and retire the ones that have run out.
// Negative or zero dt advances nothing, which is what a paused frame should do.
void explosionStep(ExplosionPool *p, float dt);

// How many slots are currently live. Zero on almost every frame of almost every flight.
//
// CORRECTED 2026-09-07. This comment used to claim scene/world.c calls it to "skip the whole
// draw with one compare". It does not — `grep -n explosionLive source/scene/world.c` returns
// nothing, and boomEmit (world.c) walks every slot every frame regardless. The early-out is
// an optimisation that was described here but never wired up; wiring it in is a change nobody
// has asked for, so the claim is withdrawn rather than made true. The function itself is real
// and exercised: tests/test_explosion.c calls it in seven assertions.
int explosionLive(const ExplosionPool *p);

// Read slot `i` as the renderer wants it: centre in world metres, radius in metres, and a
// premultiplied-nothing RGBA in 0..1. Returns false — writing nothing — for a slot that is
// out of range or not live, so the caller's loop is `for (i) if (sample) draw`.
//
// Every output pointer is optional except that asking for none of them is pointless.
bool explosionSample(const ExplosionPool *p, int i,
                     wvec2 *pos, float *radius_m,
                     float *r, float *g, float *b, float *a);
