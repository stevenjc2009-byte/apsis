// APSIS — the rails transition. Phase 6.1.
//
// This is C14: above the atmosphere, with nothing pushing it, a craft stops being a rigid
// body in a Box2D world and becomes four numbers and a clock. Thrust puts it back.
//
// WHY IT EXISTS
// -------------
// Two reasons, and only one of them is performance.
//
// The cheap one: a craft on rails costs one conic evaluation per frame instead of three
// 8-iteration solver substeps plus a terrain window plus a drag integral. That is what
// makes 6.6 (several craft at once) and 6.4 (time warp) affordable at all — 100,000x warp
// is free precisely because nothing is being STEPPED.
//
// The expensive one, which matters more: a float integrator cannot hold an orbit. Box2D
// positions are 32-bit, the physics frame is re-planted every kilometre, and every step
// adds a rounding error to the velocity. Integrate that for the forty minutes a low orbit
// takes and the periapsis walks. An orbit evaluated from elements does not drift, because
// there is nothing to accumulate: the state at t+2400 s is computed from the same elements
// as the state at t+1 s.
//
// WHAT "NO DISCONTINUITY" MEANS, AND WHAT IT DOES NOT
// ---------------------------------------------------
// PLAN.md's verify for 6.1 is "no visible position or velocity discontinuity across the
// transition". POSITION and VELOCITY are continuous, exactly — capture reads the state
// vector and release reproduces it, and tests/test_rails.c asserts the round trip to
// millimetres and micrometres per second.
//
// ACCELERATION is NOT continuous, and that is not a bug: on rails there is no drag, and
// the boundary is placed at the atmosphere top precisely so the drag being dropped is
// already negligible. It is the same discontinuity the patched-conic SOI hand-off has, for
// the same reason, and sim/soi.h says so in the same words.
//
// ATTITUDE IS CARRIED, NOT FROZEN. A craft with a residual spin keeps spinning at that
// rate while on rails — torque-free rotation in 2D is exactly linear in time, so it costs
// one multiply and it is not an approximation. Freezing it instead would make the rocket
// visibly snap to a stop the instant it crossed 50 km, which is a discontinuity a player
// can see even though the trajectory is perfect.
//
// THE HYSTERESIS IS THE WHOLE POLICY
// -----------------------------------
// A craft coasting exactly at the boundary would otherwise capture and release on
// alternate frames, rebuilding a Box2D body sixty times a second. `margin` is the band
// either side of the atmosphere top within which the current state is kept. It is a
// property of the POLICY and not of the craft, so it lives here and is tested here.

#pragma once

#include <stdbool.h>

#include "orbit.h"
#include "wvec2.h"

typedef struct {
	// Altitude above the planet's REFERENCE RADIUS, metres, at which rails begin. The same
	// number scene/world.c calls ATMO_H — a craft is on rails when it is out of the air.
	double atmo_top;

	// Hysteresis band, metres. The craft must be `margin` ABOVE atmo_top to capture and
	// `margin` BELOW it to release, so the two thresholds never coincide and no altitude
	// exists at which the decision flips every frame.
	double margin;
} RailsPolicy;

typedef struct {
	Orbit  orbit;   // about the primary, valid only while `on`
	float  rot;     // draw rotation at capture, radians
	float  spin;    // angular rate at capture, rad/s — carried, see the header
	double t_cap;   // the time `rot` was sampled at; rotation is rot + spin*(t - t_cap)
	bool   on;
} RailsState;

// -------------------------------------------------------------------------------
// The policy
// -------------------------------------------------------------------------------

// Should the craft be on rails, given where it is and whether anything is pushing it?
//
// `on_rails` is the state it is in NOW — this is a hysteresis, so the answer depends on it.
// `alt` is metres above the reference radius. `thrusting` is true if ANY force the player
// controls is being produced: engine thrust or an open RCS nozzle. Both take the craft off
// rails immediately and without hysteresis, because a burn must be integrated and because
// the player pressing a button and nothing happening for a frame is the worst outcome here.
//
// Truth table, with H = atmo_top and m = margin:
//
//   thrusting                -> false, always
//   !on_rails, alt > H + m   -> true    (capture)
//   !on_rails, otherwise     -> false
//   on_rails,  alt < H - m   -> false   (release)
//   on_rails,  otherwise     -> true
bool railsWanted(const RailsPolicy *p, bool on_rails, double alt, bool thrusting);

// -------------------------------------------------------------------------------
// The transition
// -------------------------------------------------------------------------------

// How far the round trip below is allowed to miss before a capture is refused.
//
// One centimetre and one centimetre per second. The tightest zoom the camera reaches is
// MPP_NEAR = 0.05 m per pixel, so a centimetre is a fifth of a pixel — comfortably under
// "no VISIBLE discontinuity", which is what PLAN.md asks for. They are not delicate
// numbers: measured across the near-radial sweep in tests/test_rails.c, a state that
// converts cleanly round-trips to about 2.5e-5 m and one that does not is out by 2.5e+5 m.
// There are ten orders of magnitude between the two populations and the threshold sits in
// the middle of that gap.
#define RAILS_MAX_POS_ERR 0.01
#define RAILS_MAX_VEL_ERR 0.01

// Turn a state vector into elements. `r` and `v` are relative to the primary, `mu` is its
// gravitational parameter, `t` is now. `rot` and `spin` are the craft's attitude and
// angular rate, carried across untouched.
//
// RETURNS FALSE, HAVING SET NOTHING AND LEFT `on` CLEAR, IF THE STATE HAS NO USABLE CONIC.
// The caller must then keep integrating the craft.
//
// This is not defensive programming, it is a real hole in the element set, and it is one
// the default APSIS ascent flies straight into. A PURELY RADIAL state — straight up, no
// horizontal velocity at all — has zero angular momentum, so its semi-latus rectum is zero
// and its eccentricity is exactly 1. sim/orbit.c pushes anything within 1e-6 of e = 1 out
// of the parabolic band and recomputes `a` from `p = h^2/mu`, which for a radial state is
// zero: `a` becomes zero, the mean motion becomes infinite, and every subsequent element is
// NaN. Measured, not deduced — see scratchpad probe: r = (0, 618550), v = (0, 400) gives
// `a=-0 e=1.000001 n=inf` and a state vector of NaN.
//
// Rather than invent a rectilinear-Kepler code path (a real feature, and Phase 2's job if
// it is ever wanted), the capture PROVES ITSELF: it converts the state to elements, converts
// straight back, and refuses if the two do not agree to RAILS_MAX_*_ERR. The refusal
// criterion is therefore literally the property 6.1 promises, rather than a proxy for it,
// and it catches any future degeneracy of the same shape without knowing what it is. It
// costs one extra orbitStateAt AT THE TRANSITION ONLY — not per frame.
//
// The practical consequence: a rocket flown perfectly vertically stays in Box2D for its
// whole ballistic arc. That is correct — it has no orbit to be on — and it is invisible,
// because the craft is coasting either way.
bool railsCapture(RailsState *rs, wvec2 r, wvec2 v, double mu, double t,
                  float rot, float spin);

// Evaluate the rails state at time `t`. Any output pointer may be NULL; asking for position
// only skips the velocity work, which is what the map view will want when it draws several
// craft. `rot` comes back as `rot_at_capture + spin * (t - t_cap)`, NOT wrapped — the caller
// feeds it to a sin/cos and does not care, and wrapping it here would need a fmod per craft
// per frame to fix something nothing is broken by.
void railsEval(const RailsState *rs, double t, wvec2 *r, wvec2 *v, float *rot);
