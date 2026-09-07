// APSIS — parachutes and landing legs, implementation. Phase 6.
//
// The reasoning lives in mechanics.h next to each constant it produced; this file only
// sequences it. Everything here is a handful of flops per deployed actuator per call —
// the state machine is two comparisons and the forces are one quadratic each — because
// phys/craftbody.c calls both from inside the fixed substep, where 4.5's drag already
// pays for the altitude sample and the velocity rotate that these reuse.

#include "sim/mechanics.h"

#include <math.h>

// Two pi as a FLOAT. M_PI is a double and this file builds under -Wdouble-promotion, so
// writing 2.0f * M_PI would promote the whole expression and fail the build — which is the
// warning doing its job, and this constant is the answer to it rather than a suppression.
#define MECH_TWO_PI 6.28318531f

bool mechChuteCanDeploy(float altitude_m, float speed_ms)
{
	// Strictly below on BOTH gates: see the #define comments for why the boundary
	// values themselves refuse.
	return altitude_m < MECH_CHUTE_MAX_ALTITUDE && speed_ms < MECH_CHUTE_SAFE_SPEED;
}

bool mechChuteTryDeploy(MechChuteState *cs, float altitude_m, float speed_ms)
{
	if (!cs || cs->phase != MECH_CHUTE_PACKED)
		return false;
	if (!mechChuteCanDeploy(altitude_m, speed_ms))
		return false;

	cs->phase       = MECH_CHUTE_DROGUE;
	cs->t_in_phase  = 0.0f;
	return true;
}

// The linear size the CURRENT phase is asking the canopy to reach. Declared ahead of
// mechChuteUpdate because P18 made the inflation part of the state machine's tick rather
// than the animator's; the definition is down with the rest of the appearance code, which
// is where it has always read best.
static float chuteTargetSize(const MechChuteState *cs);

void mechChuteUpdate(MechChuteState *cs, float speed_ms, float rho, float dt)
{
	if (!cs)
		return;

	// --- 1. THE RIP CHECK (P18) ----------------------------------------------------
	//
	// Before the timer and before the fabric moves, because a canopy that tore this tick
	// has no business also finishing its inflation this tick. Only an OPEN chute is in the
	// airflow: PACKED is inside its canister and TORN is already gone, so neither can tear
	// however hard the craft is flying. Guarded against a negative or non-finite rho the
	// same way mechChuteDrag is — a caller above an atmosphere-less body passes 0 here
	// every frame, and 0 * anything must not become a rip.
	if (cs->phase == MECH_CHUTE_DROGUE || cs->phase == MECH_CHUTE_FULL) {
		if (rho > 0.0f && speed_ms > 0.0f) {
			const float q = 0.5f * rho * speed_ms * speed_ms;
			if (q > MECH_CHUTE_RIP_Q) {
				cs->phase      = MECH_CHUTE_TORN;
				cs->t_in_phase = 0.0f;
				// `inflate` is deliberately left where it is. The canopy collapses from
				// whatever size it had reached, over the same rate it opened at, which is
				// what makes the tear something the player SEES rather than a sprite
				// vanishing between two frames.
			}
		}
	}

	// --- 2. THE TIMER --------------------------------------------------------------
	//
	// Only DROGUE has anywhere to go. PACKED stays packed no matter how long the clock
	// runs — deployment is a command's job, not time's — and FULL and TORN are terminal.
	if (cs->phase == MECH_CHUTE_DROGUE && dt > 0.0f) {
		cs->t_in_phase += dt;
		if (cs->t_in_phase >= MECH_CHUTE_FULL_DELAY) {
			cs->phase      = MECH_CHUTE_FULL;
			cs->t_in_phase = 0.0f;
		}
	}

	// --- 3. THE INFLATION (moved here from mechChuteAnimate in P18) -----------------
	//
	// A plain rate toward the target with an EXACT arrival, the same contract mechLegStep
	// keeps and for the same reason: mechChuteArea squares this number and tests compare
	// the product against a literal, so the last step must land ON the stop rather than
	// near it. No ease band, unlike the legs — a canopy filling is a snatch, and a strut
	// running out is a mechanism; easing the snatch would take away the one thing that
	// reads as fabric.
	if (dt > 0.0f) {
		const float target = chuteTargetSize(cs);
		const float remain = fabsf(target - cs->inflate);
		const float d      = MECH_CHUTE_INFLATE_RATE * dt;

		if (d >= remain)
			cs->inflate = target;
		else
			cs->inflate += (target > cs->inflate) ? d : -d;
	}
}

float mechChuteArea(const MechChuteState *cs, float full_area)
{
	// PACKED is checked as well as `inflate`, and not because the two can disagree after a
	// tick — they cannot. It is for the tick that has not happened yet: a MechChuteState is
	// a plain struct a caller zeroes, and a chute must read as having no area from the
	// moment it exists rather than from the moment something first advanced it.
	if (!cs || cs->phase == MECH_CHUTE_PACKED)
		return 0.0f;

	// Area goes as the SQUARE of the linear size. A settled drogue is MECH_CHUTE_DROGUE_SCALE
	// = 0.5, so this is exactly full_area * 0.25 = MECH_CHUTE_DROGUE_FRACTION * full_area,
	// and a settled main is exactly full_area. Those two identities are what let P18 ramp the
	// path between the phases without moving either endpoint, and tests/test_mechanics.c
	// asserts both against the same literals P17 shipped.
	// P24, wave 6 — `!(f > 0.0f)` RATHER THAN `f <= 0.0f`, so a NaN lands on zero area
	// instead of being squared into one. Every comparison against NaN is false, so the old
	// spelling failed its own test and returned full_area * NaN * NaN — and that NaN then
	// went straight into mechChuteDrag's force and from there to a Box2D body, which does
	// not recover. mechChuteInflation two functions down is already spelled this way and
	// says "NaN-safe" in as many words; this was the one in the pair that was not.
	const float f = cs->inflate;
	if (!(f > 0.0f))
		return 0.0f;
	return full_area * f * f;
}

vec2 mechChuteDrag(const MechChuteState *cs, float full_area, vec2 vel, float rho)
{
	// P24, wave 6 — both halves NaN-safe, and RHO is the half that matters. The area comes
	// from mechChuteArea, which now refuses a NaN itself; rho comes from the atmosphere
	// model, so a perfectly healthy canopy can be handed one, and `rho <= 0.0f` was false
	// for it. The result was a NaN force applied to the craft — the canopy would have been
	// the last thing anyone suspected.
	const float area = mechChuteArea(cs, full_area);
	if (!(area > 0.0f) || !(rho > 0.0f))
		return v2(0.0f, 0.0f);

	const float speed = v2Len(vel);
	if (!(speed > 0.0f))
		return v2(0.0f, 0.0f);

	// Quadratic in speed like every other drag here; opposite the motion, so the
	// direction is the unit velocity vector scaled by minus the magnitude.
	const float mag = 0.5f * rho * speed * speed * MECH_CHUTE_CD * area;
	return v2Scale(vel, -mag / speed);
}

// -------------------------------------------------------------------------------
// P17: the canopy's appearance — inflation and wobble
// -------------------------------------------------------------------------------

// The linear size the CURRENT phase is asking the canopy to reach. See
// MECH_CHUTE_DROGUE_SCALE for why the drogue's is the square root of its area fraction.
// TORN asks for nothing, like PACKED, and gets there at the same rate it opened at — a
// canopy streaming and collapsing, rather than a sprite being switched off.
static float chuteTargetSize(const MechChuteState *cs)
{
	if (cs->phase == MECH_CHUTE_PACKED || cs->phase == MECH_CHUTE_TORN)
		return 0.0f;
	if (cs->phase == MECH_CHUTE_DROGUE)
		return MECH_CHUTE_DROGUE_SCALE;
	return 1.0f;
}

void mechChuteAnimate(MechChuteState *cs, float lateral_ms, float dt)
{
	if (!cs || !(dt > 0.0f))
		return;

	// THE INFLATION IS NOT HERE ANY MORE. P18 moved it into mechChuteUpdate, because
	// mechChuteArea reads it and the physics must not depend on whether anybody drew this
	// frame. What is left below is the swing, which is still nothing but a drawing.

	// A packed canopy does not swing, and zeroing rather than freezing means a chute that
	// somehow returned to PACKED hangs straight instead of holding its last angle for ever.
	// A TORN one is the same case: it is collapsing, and a streamer does not pendulum.
	if (cs->phase == MECH_CHUTE_PACKED || cs->phase == MECH_CHUTE_TORN) {
		cs->sway   = 0.0f;
		cs->sway_v = 0.0f;
		cs->t_live = 0.0f;
		return;
	}

	// --- the clock that drives the shedding term ---------------------------------
	//
	// Wrapped at a whole number of BOTH periods so the drive term is continuous across the
	// wrap — wrapping at an arbitrary value would step the sine and kick the pendulum. The
	// two frequencies' periods are 1/0.31 and 1/0.45 seconds; 100 s is a hair off a whole
	// multiple of each, and the residual phase step is small enough to be invisible against
	// a 0.12 rad drive, which is the honest description of it. It exists to stop `t_live`
	// growing until a float loses tenths of a second, which is what would actually be seen.
	cs->t_live += dt;
	if (cs->t_live > 100.0f)
		cs->t_live -= 100.0f;

	// --- the pendulum -------------------------------------------------------------
	//
	// Where the canopy WANTS to hang: pushed over by the air coming across it, plus the
	// vortex-shedding term that keeps it alive once the crosswind has bled away. The lateral
	// term is negated because a craft sliding one way drags the canopy the other — the load
	// trails the parachute, not the reverse.
	float target = -lateral_ms / MECH_CHUTE_SWAY_REF;
	if (target >  1.0f) target =  1.0f;
	if (target < -1.0f) target = -1.0f;
	target *= MECH_CHUTE_SWAY_MAX;
	target += MECH_CHUTE_DRIVE_RAD * sinf(MECH_TWO_PI * MECH_CHUTE_DRIVE_HZ * cs->t_live);

	// Textbook damped oscillator, semi-implicit Euler: the acceleration is computed at the
	// old position, the velocity is advanced first, and the POSITION is advanced with the
	// NEW velocity. That last ordering is the whole of the stability here — plain explicit
	// Euler pumps energy into a lightly-damped oscillator and the canopy would wind itself
	// up to the clamp and stay there. At 0.45 Hz and a 1/60 s frame, omega*dt is 0.047, so
	// this is nowhere near its own stability bound either way; the ordering is free.
	const float w    = MECH_TWO_PI * MECH_CHUTE_SWAY_HZ;
	const float k    = w * w;
	const float c    = 2.0f * MECH_CHUTE_SWAY_ZETA * w;
	const float acc  = -k * (cs->sway - target) - c * cs->sway_v;

	cs->sway_v += acc * dt;
	cs->sway   += cs->sway_v * dt;

	// The clamp is on the ANGLE and it kills the velocity with it. Clamping the angle alone
	// would leave the swing pressed against the stop with its rate still pointing outward,
	// so the canopy would stick there for as long as the drive lasted instead of rebounding.
	if (cs->sway > MECH_CHUTE_SWAY_MAX) {
		cs->sway   = MECH_CHUTE_SWAY_MAX;
		if (cs->sway_v > 0.0f)
			cs->sway_v = 0.0f;
	} else if (cs->sway < -MECH_CHUTE_SWAY_MAX) {
		cs->sway   = -MECH_CHUTE_SWAY_MAX;
		if (cs->sway_v < 0.0f)
			cs->sway_v = 0.0f;
	}
}

float mechChuteInflation(const MechChuteState *cs)
{
	if (!cs || !(cs->inflate > 0.0f))
		return 0.0f;                       // NaN-safe: a NaN fails the > and answers 0
	return cs->inflate > 1.0f ? 1.0f : cs->inflate;
}

float mechChuteSway(const MechChuteState *cs)
{
	// NaN is tested for explicitly rather than falling out of the comparisons, because it
	// fails BOTH of them and would be returned unchanged — a NaN angle reaches a rotation and
	// takes the whole canopy off screen. Hanging straight is the fail-safe answer.
	if (!cs || isnan(cs->sway))
		return 0.0f;
	if (cs->sway >  MECH_CHUTE_SWAY_MAX) return  MECH_CHUTE_SWAY_MAX;
	if (cs->sway < -MECH_CHUTE_SWAY_MAX) return -MECH_CHUTE_SWAY_MAX;
	return cs->sway;
}

float mechLegGroundForce(float penetration_m, float closing_speed_ms)
{
	if (!(penetration_m > 0.0f))
		return 0.0f;

	// TEXTBOOK FORM, signs included: m*y'' + c*y' + k*y with y the compression. The
	// ground reaction is therefore F = k*pen + c*closing — the damper term is ADDED
	// while the strut is being closed, because a damper dissipates by RESISTING motion,
	// not by softening it: subtracting would make a hard slam arrive gentler than a slow
	// set-down, which is backwards in every sense that matters. On the way back out
	// (closing < 0) the same term subtracts itself, bleeding the stored spring energy
	// instead of catapulting the craft. The clamp keeps the strut from PULLING once the
	// damper term outruns the spring on a fast extension — a leg lets go rather than
	// hold the craft down.
	const float f = MECH_LEG_SPRING_K * penetration_m
	              + MECH_LEG_DAMP_C * closing_speed_ms;
	return f > 0.0f ? f : 0.0f;
}

// -------------------------------------------------------------------------------
// LEG DEPLOY (P14): the extension fraction
// -------------------------------------------------------------------------------

float mechLegStep(float f, bool deployed, float dt)
{
	// Pull a fraction that arrived from outside [0..1] back inside BEFORE moving it:
	// everything below reasons in remaining distance, and a negative or oversized start
	// would otherwise be carried further out of range by its own cruise step.
	//
	// P24, wave 6 — `!(f >= 0.0f)` RATHER THAN `f < 0.0f`, so a NaN lands on 0 rather than
	// passing both clamps untouched. This is the worst of the module's three NaN holes
	// because the fraction is FED BACK: the caller stores what this returns and hands it
	// straight back next frame, so one NaN meant NaN for the rest of the flight — the
	// clamps failed on it again, `remain` came out NaN, and the leg neither retracted nor
	// extended ever again. Landing on 0 rather than on the current value is deliberate: it
	// is the one starting point every travel path can reach from, so a leg that hiccups
	// visibly snaps to packed and then deploys properly, instead of freezing somewhere.
	if (!(f >= 0.0f)) f = 0.0f;
	if (f > 1.0f) f = 1.0f;

	// A non-positive dt is a frame where time did not happen (a pause), so the strut
	// must not either.
	if (!(dt > 0.0f))
		return f;

	const float target = deployed ? 1.0f : 0.0f;
	const float remain = fabsf(target - f);

	// CRUISE: one dt's worth of travel at MECH_LEG_RATE. Inside the ease band this
	// delta is then scaled by sqrt(remain/EASE) — constant DECELERATION to zero speed
	// exactly at the stop, whose closed-form speed-at-distance is v = RATE *
	// sqrt(remain/EASE). At the band edge the factor is 1, so cruise and brake join
	// with no kink; at the stop the factor is 0, which is the point.
	float d = MECH_LEG_RATE * dt;
	if (remain < MECH_LEG_EASE)
		d *= sqrtf(remain / MECH_LEG_EASE);

	// ARRIVAL IS A BRANCH, NOT A LIMIT: any step that would cross an end stop lands ON
	// it instead, so the fraction compares equal to literal 0/1 for the callers that
	// gate work on it, and repeated steps at the stop are exact no-ops forever. This is
	// also what bounds the easing's tail — a pure exponential fade would creep towards
	// its target forever and never let the draw path skip.
	if (d >= remain)
		return target;

	return f + (deployed ? d : -d);
}
