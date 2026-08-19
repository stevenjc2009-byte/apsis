#include "sim/thrust.h"

#include <stddef.h>

float thrustGimbalAngle(float command, float range_rad)
{
	if (range_rad <= 0.0f)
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
