// APSIS — time warp ceiling. Phase 6.4 step (a).
//
// WHAT THIS FILE DOES NOT DO: it does not advance any clock, touch Box2D, or know
// about the flown craft's Orbit struct. It takes a handful of scalars describing the
// world's current situation and answers one question — "how fast is it safe to run
// the clock right now" — which is what makes it host-testable, same reasoning as
// mapview.h next to it.
//
// THE LADDER is 1, 2, 5, 10, 50, 100, 1000, 10000, 100000. Nine levels, index 0..8,
// each roughly 2-5x the last so a player can walk it a step at a time without huge
// jumps, and topping out at 100,000x because that is what turns a multi-year transfer
// into something a person will actually sit through.
//
// THE TWO WAYS A WARP LEVEL GETS DENIED, IN ORDER:
//
//   1. The world itself isn't ready. If any body is still being integrated by Box2D
//      (not on rails) or the player is commanding thrust/steering/RCS, warp is refused
//      outright — level 0, real time. Fast-forwarding a body that is mid-collision or
//      a burn the player is actively flying would either desync the physics or throw
//      away the player's own input. This is a world-level gate, not a per-body one:
//      ANY body still off rails holds the whole clock down.
//
//   2. The world is ready, but the flown craft's own conic might carry it through an
//      event a fast clock would skip over. That risk splits into two cases — plus, from
//      8.3, one situation where there is no conic at all and the question does not
//      arise: the flown craft is PARKED on a surface. See `parked` below.
//
//        - The conic never dips into the atmosphere (periapsis clear of `safe_r`).
//          There is nothing on it to skip — no reentry, no atmospheric interface, not
//          even a bumpy patch of air — so it is not budgeted at all. THIS is what
//          makes 100,000x actually reachable: a stable orbit clear of the atmosphere
//          is the one situation with zero per-frame risk.
//
//        - The conic DOES dip into the air (periapsis at or below `safe_r`, or unknown
//          because the radii aren't both finite). Now a single warped frame really can
//          carry the craft straight through its own reentry — enter the atmosphere,
//          burn, and hit the ground in one unrendered step — which is exactly what an
//          unbudgeted warp does on a decaying or suborbital conic. So the per-frame
//          advance is capped to a small slice of the orbit (1/256th of the period, or
//          a flat ten minutes for an open/escaping conic with no period to slice), and
//          the level is picked to respect that cap.
//
// Level 0 is the one floor that never moves: even if 1x itself blows the budget, this
// still returns 0 rather than nothing, because a clock that refuses to advance at all
// is a frozen game, not a safe one.

#pragma once

#include <math.h>
#include <stdbool.h>

// Nine rungs on the ladder: 1, 2, 5, 10, 50, 100, 1000, 10000, 100000.
#define WARP_LEVELS 9

// At most this fraction of one orbit may pass in a single warped frame when the conic
// dips into the air. 256 is small enough that even at the top of the ladder the craft
// is re-simulated many times over the course of one lap, so a reentry interface or a
// suborbital impact cannot land inside the gap between two frames unnoticed.
#define WARP_ORBIT_STEPS 256

// A conic with no period (open / escaping) gets a flat per-frame ceiling instead,
// seconds. Ten minutes of simulated time in one frame is still enough runway for an
// unbudgeted hyperbolic pass to punch through a planet's atmosphere unrendered, so the
// open case is capped in absolute time rather than left unbounded.
#define WARP_OPEN_MAX_S 600.0

typedef struct {
	bool   all_on_rails;   // EVERY simulated body is analytic right now
	bool   commanded;      // the player is demanding thrust, steering or RCS

	// 8.3. The flown craft is parked on a surface — a sim/landing.h SurfaceFix rather
	// than a conic or a Box2D body.
	//
	// It is a SEPARATE flag and not "periapsis_r = something large", because a parked
	// craft has no conic to describe and faking one would put a number in `periapsis_r`
	// that no test could ever check against reality. The two fields below are simply
	// meaningless while this is set, and warpMaxLevel never reads them.
	//
	// A parked craft is the safest possible state to warp: nothing is being integrated,
	// so there is no per-frame risk to budget and nothing a skipped frame could miss.
	// That is the same argument rule 3 makes for an orbit clear of the atmosphere, and
	// it is a stronger version of it — an orbit at least still moves.
	bool   parked;
	double period;         // orbital period of the flown craft, seconds; <= 0 or non-finite means an open conic with no period
	double periapsis_r;    // radius at closest approach, metres from the primary's CENTRE
	double safe_r;         // radius at or above which the craft is out of the air, metres from the primary's CENTRE
	double dt;             // the frame's real timestep, seconds
} WarpLimit;

// The ladder: 1, 2, 5, 10, 50, 100, 1000, 10000, 100000. Index outside 0..WARP_LEVELS-1
// is clamped into range rather than being undefined, so a caller who mis-tracks a
// level counter gets the nearest real rate instead of reading past the table.
double warpRate(int level);

// The highest level the world may currently be warped at, 0..WARP_LEVELS-1. See the
// four-rule breakdown in the comment block at the top of this file; this function
// applies them in the exact order given there.
int warpMaxLevel(const WarpLimit *l);

// Clamp an existing level into 0..warpMaxLevel(l).
int warpClamp(int level, const WarpLimit *l);

// Step up or down by `delta` levels and clamp. Never wraps.
int warpStep(int level, int delta, const WarpLimit *l);

// How much simulated time one frame of real time `dt` is worth at `level`.
double warpAdvance(int level, double dt);
