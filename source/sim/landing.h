// APSIS — landing detection, the landed state, and surface persistence. Phase 8.3.
//
// THE THIRD MODE
// --------------
// After 6.1 a craft is in one of two modes: stepped by Box2D, or four numbers and a clock
// (sim/rails.h). 8.3 adds the third: PARKED ON THE GROUND. It is the mirror image of rails
// and exists for the same two reasons, in the same order of importance.
//
// The expensive reason: a float integrator cannot hold a craft still. A rocket resting on
// a terrain chain is a stack of contact constraints being re-solved sixty times a second,
// each solve leaving a residual in the velocity. Warp it and the residual is integrated:
// the craft creeps downhill, sinks into the chain, or is spat out of it. Rails solved that
// for orbits by storing elements instead of a state; 8.3 solves it for the ground by
// storing WHERE ON THE BODY the craft is standing instead of a state. A `SurfaceFix` at
// t + 4 days is the same two numbers it was at t + 1 s, because there is nothing to
// accumulate.
//
// The cheap reason: a parked craft costs one sin/cos per frame instead of three solver
// substeps over a terrain window. Box2D's sleeping (C15) already gets most of that, but
// sleeping is an OPTIMISATION the solver may revoke — a passing debris contact wakes it —
// whereas parking is a DECISION the game makes and keeps.
//
// WHAT "LANDED" MEANS HERE, AND WHAT IT DOES NOT
// -----------------------------------------------
// It means: the lowest point of the craft has been within `touch_clear` of the terrain,
// moving slower than `land_speed` over the ground and turning slower than `land_spin`, for
// `dwell` seconds without interruption, with the player commanding nothing.
//
// It does NOT mean the landing was survivable. Whether the craft came apart on the way down
// is 5.3's question and was answered before this one is asked — `sim/damage.h` sees the
// impact as an acceleration and breaks joints, and a craft that shatters simply never gets
// quiet enough to satisfy the test above. There is deliberately no second impact model here
// and no separate crash threshold: two thresholds for one event would eventually disagree.
//
// THE DWELL IS THE WHOLE POLICY
// ------------------------------
// A rocket touching down bounces. Every bounce has an instant at the top of it where the
// craft is slow and an instant at the bottom where it is touching, and a test without
// memory latches on the first frame where those coincide — which is mid-bounce, metres up,
// still moving. `dwell` is the continuous time all the conditions must hold together, and
// it is reset to zero the moment any one of them fails. It is a property of the POLICY and
// not of the craft, so it lives here and is tested here, exactly as rails' `margin` does.
//
// THE RELEASE TEST IS ASYMMETRIC ON PURPOSE
// ------------------------------------------
// Touchdown is decided from the craft's measured state. LIFT-OFF IS NOT, AND CANNOT BE.
// A parked craft is not being stepped, so its clearance, its speed and its spin are all
// frozen at the values they had when it stopped and can never become anything else. This is
// the identical trap scene/world.c documents at the top of `stepOrRail` for altitude on
// rails, and it has the identical answer: the release test reads only the player's DEMAND
// (`commanded`), which is a live number because it comes from the buttons and not from the
// solver. Nothing else can unpark a craft, and nothing else should — the ground does not
// move.

#pragma once

#include <stdbool.h>

#include "wvec2.h"

typedef struct {
	// Metres. The craft's LOWEST hull point must be within this of the terrain under it —
	// see phys/craftbody.h's craftBodyGroundClearance, which is the number this is compared
	// against. Not zero: a rocket held up by contact constraints rests a fraction of a
	// centimetre proud of the chain and a settled one dips slightly into it, so the band has
	// to straddle zero.
	float touch_clear;

	// Metres per second, over the ground. The planet frame does not rotate (3.7 — the sun
	// does not move either), so surface-relative speed is just the magnitude of the craft's
	// velocity in that frame and no rotation term is needed.
	float land_speed;

	// Radians per second, absolute.
	float land_spin;

	// Seconds. How long ALL of the above must hold continuously before the craft is called
	// landed. See the header: this is what rejects a bounce.
	float dwell;
} LandingPolicy;

typedef struct {
	bool  landed;
	float dwell;   // seconds accumulated toward touchdown; meaningless while `landed`
} LandingState;

// Where a parked craft is standing, in coordinates the ground cannot argue with.
//
// POLAR AND ABSOLUTE, not "altitude above the local terrain". Storing the radius means the
// fix depends on no function at all — not terrainRadiusAt, not the hull geometry — so it
// reproduces bit-for-bit forever and cannot be invalidated by anything else changing. The
// craft is put back exactly where it stopped, which is the entire promise of "surface
// persistence".
typedef struct {
	double angle;    // polar angle of the COM in the planet frame, radians
	double radius;   // |COM| in the planet frame, metres
	float  rot;      // draw rotation at the moment it parked, radians
} SurfaceFix;

typedef enum {
	LANDING_NONE      =  0,
	LANDING_TOUCHDOWN =  1,
	LANDING_LIFTOFF   = -1
} LandingEvent;

// -------------------------------------------------------------------------------
// The policy
// -------------------------------------------------------------------------------

// Advance the landing state by one frame and report whether it changed.
//
// `clearance` is metres from the craft's lowest hull point to the terrain (negative when
// interpenetrating), `speed` is metres per second over the ground, `spin` is radians per
// second, `commanded` is true when the player is demanding thrust or RCS — the same
// `craftBodyCommanded` that sim/rails.h's `thrusting` argument takes. `dt` is the frame's
// UNWARPED seconds, because the dwell is about the craft settling and not about how fast
// the clock is being run.
//
// AT MOST ONE EVENT PER CALL, and `ls` is left holding the state that event moved it to.
// While `landed` is true every argument except `commanded` is ignored, for the reason the
// header gives: they are frozen values from a body that is not being stepped, and believing
// them would unpark the craft on the frame after it parked.
LandingEvent landingUpdate(const LandingPolicy *p, LandingState *ls,
                           float clearance, float speed, float spin,
                           bool commanded, float dt);

// -------------------------------------------------------------------------------
// The fix
// -------------------------------------------------------------------------------

// Take the fix. `com` is the craft's centre of mass in the planet frame, `rot` its draw
// rotation. A zero-length `com` is not physically reachable (the craft would be at the
// planet's centre) and would have no defined angle; it stores angle 0 rather than a NaN.
void surfaceFixCapture(SurfaceFix *fx, wvec2 com, float rot);

// Put it back. `v` always comes back exactly zero — a parked craft is not moving, which is
// what parking it asserted — and any output pointer may be NULL.
void surfaceFixEval(const SurfaceFix *fx, wvec2 *com, wvec2 *v, float *rot);
