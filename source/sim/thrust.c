#include "sim/thrust.h"

#include <math.h>
#include <stddef.h>

float thrustGimbalAngle(float command, float range_rad)
{
	// P24, wave 7 — BOTH guards below were the NaN spelling, and between them this
	// function was a clean pipe from a poisoned input to Box2D.
	//
	// `range_rad <= 0.0f` is FALSE for NaN, so a NaN range did not take the early return;
	// it fell through to `command * range_rad` and returned NaN. `command < -1.0f` and
	// `command > 1.0f` are BOTH false for NaN too, so the clamp underneath — which exists
	// precisely to bound this value — passed a NaN command through untouched. Either input
	// alone was enough.
	//
	// What that costs: the return value is the gimbal angle. It goes to thrustDirection,
	// which rotates the thrust unit vector by it, and the resulting direction is scaled and
	// handed to b2cBodyApplyForceLocal in craftbody.c's burnAndPush — on every substep the
	// craft is thrusting. Box2D stores a NaN force verbatim, so position and velocity are
	// NaN from that step onward and never recover. Nothing raises an error: the rocket
	// simply stops existing anywhere the renderer can draw it.
	//
	// Returning 0.0f for a bad range is what the function already did for a zero or
	// negative range, so this only extends the existing "no gimbal" answer to the third
	// way a range can be unusable. Returning 0.0f for a bad command means "centred", which
	// is the safe neutral for a steering input and matches how craftBodySetSteer (phys/
	// craftbody.c) now rejects a non-finite steer rather than inventing a direction.
	//
	// Reachability: not reachable through the two call sites that exist today —
	// scene/world.c:5031 and :5039 pass a literal D-pad value or a circle-pad reading
	// divided by a compile-time constant, and craftBodySetSteer now rejects a non-finite
	// steer before it can get here. Fixed anyway because this is a public function in a
	// header that any future caller can reach, and the failure mode is silent and total.
	// isfinite() first, then the sign test. `!(range_rad > 0.0f)` alone would have caught
	// the NaN and NOT the infinity: +inf IS greater than zero, so it sails past that
	// spelling and multiplies out to an infinite angle. Testing finiteness first makes the
	// `<= 0.0f` underneath safe, because by then the value is known to be a real number.
	if (!isfinite(range_rad) || range_rad <= 0.0f)
		return 0.0f;
	if (!isfinite(command))
		return 0.0f;
	if (command < -1.0f) command = -1.0f;
	if (command >  1.0f) command =  1.0f;
	return command * range_rad;
}

vec2 thrustDirection(float part_rot, float gimbal_rad)
{
	return v2Rot(v2(0.0f, 1.0f), part_rot + gimbal_rad);
}

Wrench thrustResultant(const ThrustPoint *tp, int n, vec2 centre)
{
	Wrench w;
	w.force  = v2(0.0f, 0.0f);
	w.torque = 0.0f;

	if (!tp || n <= 0)
		return w;

	for (int i = 0; i < n; i++) {
		const vec2 f = v2Scale(tp[i].dir, tp[i].force);
		const vec2 r = v2Sub(tp[i].at, centre);

		w.force  = v2Add(w.force, f);
		w.torque += v2Cross(r, f);
	}
	return w;
}

float thrustAxial(Wrench w)
{
	return w.force.y;
}
