#include "sim/rcs.h"

#include <math.h>
#include <stddef.h>

// One thruster's torque about `centre` at full force, N*m, signed.
static float torqueOf(const RcsThruster *t, vec2 centre)
{
	const vec2 f = v2Scale(t->dir, t->force);
	const vec2 r = v2Sub(t->at, centre);
	return v2Cross(r, f);
}

int rcsSolve(const RcsThruster *t, int n, vec2 centre,
             float rotate, vec2 translate, float *out_level)
{
	if (!t || !out_level || n <= 0)
		return 0;
	if (n > RCS_MAX)
		n = RCS_MAX;

	// Only the DIRECTION of the translation demand is used — see the header on why a
	// half-deflected stick still opens the valve fully. A demand shorter than this is
	// treated as no demand at all rather than normalised into a random direction.
	const float tl2  = v2Len2(translate);
	const bool  want_t = tl2 > 1e-6f;
	const vec2  tdir   = want_t ? v2Scale(translate, 1.0f / sqrtf(tl2)) : v2(0.0f, 0.0f);

	const bool want_r = (rotate < -RCS_HELP_EPS) || (rotate > RCS_HELP_EPS);

	int open = 0;
	for (int i = 0; i < n; i++) {
		out_level[i] = 0.0f;

		// P24, wave 7: `force <= 0.0f` is false for NaN. Not reachable today — part.c
		// rejects a non-finite force at parse time, before it ever reaches a RcsThruster —
		// but widened for consistency with fuel.c/electric.c/mechanics.c/heating.c's
		// identical guards, all of which treat this as a one-line insurance policy against
		// whatever the next data-driven source of a thruster turns out to be.
		if (!(t[i].force > 0.0f))
			continue;

		bool help = false;

		if (want_r) {
			// Does this thruster twist the craft the way that was asked? The threshold is a
			// fraction of what the thruster could produce at its own moment arm, so a
			// thruster on a long arm is not held to the same absolute bar as one tucked
			// against the centre of mass.
			const float tau  = torqueOf(&t[i], centre);
			const float bar  = RCS_HELP_EPS * t[i].force * v2Len(v2Sub(t[i].at, centre));
			if (rotate > 0.0f ? (tau > bar) : (tau < -bar))
				help = true;
		}

		if (!help && want_t) {
			if (v2Dot(t[i].dir, tdir) > RCS_HELP_EPS)
				help = true;
		}

		if (help) {
			out_level[i] = 1.0f;
			open++;
		}
	}
	return open;
}

Wrench rcsResultant(const RcsThruster *t, const float *level, int n, vec2 centre)
{
	Wrench w;
	w.force  = v2(0.0f, 0.0f);
	w.torque = 0.0f;

	if (!t || n <= 0)
		return w;
	if (n > RCS_MAX)
		n = RCS_MAX;

	for (int i = 0; i < n; i++) {
		const float l = level ? level[i] : 1.0f;
		// P24, wave 7: same NaN blind spot as rcsSolve's force guard above.
		if (!(l > 0.0f))
			continue;

		const vec2 f = v2Scale(t[i].dir, t[i].force * l);
		const vec2 r = v2Sub(t[i].at, centre);

		w.force  = v2Add(w.force, f);
		w.torque += v2Cross(r, f);
	}
	return w;
}

float rcsTorqueAuthority(const RcsThruster *t, int n, vec2 centre, bool ccw)
{
	if (!t || n <= 0)
		return 0.0f;
	if (n > RCS_MAX)
		n = RCS_MAX;

	// The sum of every thruster that twists the right way, which is exactly what rcsSolve
	// would open. Anything that twists the other way is simply not fired, so it does not
	// subtract — a layout with thrusters facing both ways has full authority in both
	// directions, not zero in each.
	float sum = 0.0f;
	for (int i = 0; i < n; i++) {
		// P24, wave 7: same NaN blind spot as rcsSolve's force guard.
		if (!(t[i].force > 0.0f))
			continue;
		const float tau = torqueOf(&t[i], centre);
		if (ccw ? (tau > 0.0f) : (tau < 0.0f))
			sum += ccw ? tau : -tau;
	}
	return sum;
}
