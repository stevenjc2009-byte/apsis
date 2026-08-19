// APSIS — the floating origin (Phase 2.1).
//
// This is the ONLY sanctioned meeting point between the double world layer (wvec2.h)
// and the float local layer (vec2.h). If a double and a float meet anywhere else in
// the codebase, that is a bug.
//
// The problem it solves
// --------------------
// The system runs to Mars at 1:20 scale — world coordinates reach ~1.2e10 m. Float32
// spacing at that magnitude is roughly 1.4 km, so a craft whose position is held in
// float out there cannot be positioned, let alone simulated. But the rigid-body
// solver has to run in float, because ARM11's VFPv2 has 16 double registers, no NEON,
// and reduced double throughput.
//
// The fix: the solver never knows where it is. It works in a local frame whose origin
// follows the active craft, so its coordinates stay small no matter how far from the
// Sun the craft actually is. The world position is reconstructed as
// `origin + local`, in double, only when something outside the solver needs it.
//
// The numbers behind the threshold
// --------------------------------
// Float32 has a 24-bit mantissa. The gap between adjacent representable values at
// magnitude m is about m * 1.19e-7. So:
//
//     at    1e4 m  ->  1.19 mm     (comfortably sub-centimetre)
//     at  8.4e4 m  ->  1.0  cm     (the actual sub-centimetre boundary)
//     at    1e6 m  ->  11.9 cm     (already too coarse for landing legs)
//
// PLAN.md 2.1 requires that "physics near the origin never sees a value over ~1e4".
// ORIGIN_REBASE_M is therefore 5000 m — half that budget. The headroom is not
// decoration: the check runs once per frame, and at 1:20 scale orbital velocity is
// on the order of 1.7 km/s, so a craft covers ~28 m between checks. 5 km of slack
// against 28 m of per-frame travel means the local frame cannot overshoot 1e4 even
// if a check is missed for a hundred frames.
//
// Rebasing is not free and must not be done every frame: every existing body in the
// solver has to be translated by the shift, and Box2D has to be told. That is why
// this is a threshold and not a continuous re-centring.

#pragma once

#include <stdbool.h>

#include "vec2.h"
#include "wvec2.h"

// Rebase when the craft's local position exceeds this many metres from the local
// origin. See the arithmetic above before changing it.
#define ORIGIN_REBASE_M 5000.0

typedef struct {
	// World coordinates of local (0, 0). Double, because this is the value that
	// actually has to span the solar system.
	wvec2 world;

	// Rebase trigger distance, metres. Held per-instance rather than read from the
	// macro so a test can drive a rebase without simulating 5 km of flight.
	double threshold;

	// Diagnostics. A rebase count that climbs every frame means the threshold is too
	// tight or something is teleporting, and both are worth seeing in the CSV rather
	// than discovering as a frame-time spike.
	unsigned rebases;
} Origin;

// world_start is where local (0,0) initially sits.
void originInit(Origin *o, wvec2 world_start, double threshold);

// World -> local. The subtraction happens in DOUBLE and only the small result is
// narrowed to float; doing it the other way round would throw away exactly the
// precision this module exists to preserve.
vec2 originToLocal(const Origin *o, wvec2 world);

// Local -> world. Widening float to double is lossless, so this direction is exact.
wvec2 originToWorld(const Origin *o, vec2 local);

// True when `craft_world` has drifted far enough that the local frame should move.
bool originNeedsRebase(const Origin *o, wvec2 craft_world);

// Moves the local origin to `craft_world` and returns the SHIFT that must be added to
// every existing local position to keep it referring to the same physical place.
//
// The caller applies the shift, because this module does not own the bodies — the
// solver does. Forgetting to apply it teleports the entire world relative to the
// craft, which looks like the craft snapping to a new location. Returned as a vec2
// because it is a local-frame quantity and is always small by construction.
vec2 originRebase(Origin *o, wvec2 craft_world);
