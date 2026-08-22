// APSIS — parachutes and landing legs, implementation. Phase 6.
//
// The reasoning lives in mechanics.h next to each constant it produced; this file only
// sequences it. Everything here is a handful of flops per deployed actuator per call —
// the state machine is two comparisons and the forces are one quadratic each — because
// phys/craftbody.c calls both from inside the fixed substep, where 4.5's drag already
// pays for the altitude sample and the velocity rotate that these reuse.

#include "sim/mechanics.h"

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

void mechChuteUpdate(MechChuteState *cs, float dt)
{
	if (!cs)
		return;

	// Only DROGUE has anywhere to go. PACKED stays packed no matter how long the clock
	// runs — deployment is a command's job, not time's — and FULL is terminal.
	if (cs->phase != MECH_CHUTE_DROGUE)
		return;

	cs->t_in_phase += dt;
	if (cs->t_in_phase >= MECH_CHUTE_FULL_DELAY) {
		cs->phase      = MECH_CHUTE_FULL;
		cs->t_in_phase = 0.0f;
	}
}

float mechChuteArea(const MechChuteState *cs, float full_area)
{
	if (!cs || cs->phase == MECH_CHUTE_PACKED)
		return 0.0f;
	if (cs->phase == MECH_CHUTE_DROGUE)
		return full_area * MECH_CHUTE_DROGUE_FRACTION;
	return full_area;
}

vec2 mechChuteDrag(const MechChuteState *cs, float full_area, vec2 vel, float rho)
{
	const float area = mechChuteArea(cs, full_area);
	if (area <= 0.0f || rho <= 0.0f)
		return v2(0.0f, 0.0f);

	const float speed = v2Len(vel);
	if (!(speed > 0.0f))
		return v2(0.0f, 0.0f);

	// Quadratic in speed like every other drag here; opposite the motion, so the
	// direction is the unit velocity vector scaled by minus the magnitude.
	const float mag = 0.5f * rho * speed * speed * MECH_CHUTE_CD * area;
	return v2Scale(vel, -mag / speed);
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
