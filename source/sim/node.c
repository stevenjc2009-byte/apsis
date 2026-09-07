#include "node.h"

// A local double constant rather than M_PI: not every libm header ships it under a
// strict standard mode, and a 90-degree rotation only needs it to double precision
// anyway, so there is nothing to gain from the system macro.
static const double NODE_HALF_PI = 1.5707963267948966192313216916398;

// Below this, r-hat and v-hat are treated as parallel: a purely (or near-purely)
// radial trajectory, where the orbit has no meaningful "away from primary" handle
// for norm to point along. |wvCross(r_hat, v_hat)| is the sine of the angle between
// them, so this is a genuine angular threshold, not an arbitrary magnitude — see the
// guard in nodeBurnBasis.
static const double NODE_RADIAL_EPS = 1e-12;

void nodeClear(ManoeuvreNode *n)
{
	if (!n)
		return;
	n->active  = false;
	n->t       = 0.0;
	n->dv_pro  = 0.0;
	n->dv_norm = 0.0;
}

void nodePlace(ManoeuvreNode *n, double t)
{
	if (!n)
		return;
	n->t       = t;
	n->dv_pro  = 0.0;
	n->dv_norm = 0.0;
	n->active  = true;
}

bool nodeBurnBasis(const Orbit *o, double t, wvec2 *pro, wvec2 *norm)
{
	if (!o || !isfinite(o->mu) || !isfinite(o->a) || !isfinite(o->e) ||
	    !isfinite(o->argp) || !isfinite(o->t0) || !isfinite(t))
		return false;

	wvec2 r, v;
	orbitStateAt(o, t, &r, &v);

	if (!isfinite(r.x) || !isfinite(r.y) || !isfinite(v.x) || !isfinite(v.y))
		return false;

	const double r_len2 = wvLen2(r);
	const double v_len2 = wvLen2(v);
	if (r_len2 <= 0.0 || v_len2 <= 0.0)
		return false;

	const wvec2 pro_hat = wvScale(v, 1.0 / sqrt(v_len2));
	const wvec2 r_hat   = wvScale(r, 1.0 / sqrt(r_len2));

	// Build the second axis from the FIRST, not from r_hat directly — that is the
	// whole point of this function, spelled out in the file-level comment in node.h.
	// Rotating either way gives a unit vector perpendicular to pro_hat; which of the
	// two rotations is "outward" depends on the orbit's direction of travel, so the
	// sign is picked here by testing against r_hat rather than assumed up front.
	wvec2 norm_hat = wvRot(pro_hat, NODE_HALF_PI);

	// On a purely radial trajectory (position and velocity parallel — zero angular
	// momentum) norm_hat ends up exactly perpendicular to r_hat as well, so the sign
	// test below has nothing but floating-point noise to decide "away from primary"
	// with. Refuse to guess: the caller needs to know there is no meaningful normal
	// handle here, not be handed a plausible-looking arbitrary one. This is a
	// direction test, not a distance test, so it is compared as an angle
	// (|cross(r_hat, pro_hat)|, the sine of the angle between them) rather than to an
	// absolute-length threshold.
	if (fabs(wvCross(r_hat, pro_hat)) < NODE_RADIAL_EPS)
		return false;

	if (wvDot(norm_hat, r_hat) < 0.0)
		norm_hat = wvNeg(norm_hat);

	if (pro)  *pro  = pro_hat;
	if (norm) *norm = norm_hat;
	return true;
}

bool nodeResultOrbit(const Orbit *o, const ManoeuvreNode *n, Orbit *out)
{
	if (!o || !n || !n->active)
		return false;
	if (!isfinite(n->t) || !isfinite(n->dv_pro) || !isfinite(n->dv_norm))
		return false;

	wvec2 pro, norm;
	if (!nodeBurnBasis(o, n->t, &pro, &norm))
		return false;

	wvec2 r, v;
	orbitStateAt(o, n->t, &r, &v);

	// Impulsive: position is untouched, only velocity picks up the burn — see the
	// "IMPULSIVE MODEL" note in node.h for why that is the right model here.
	const wvec2 dv    = wvAdd(wvScale(pro, n->dv_pro), wvScale(norm, n->dv_norm));
	const wvec2 v_new = wvAdd(v, dv);

	const Orbit result = orbitFromState(r, v_new, o->mu, n->t);

	if (!isfinite(result.a) || !isfinite(result.e) || !isfinite(result.argp) ||
	    !isfinite(result.t0))
		return false;

	if (out)
		*out = result;
	return true;
}

double nodeDeltaV(const ManoeuvreNode *n)
{
	if (!n || !n->active)
		return 0.0;
	const double d = hypot(n->dv_pro, n->dv_norm);
	if (!isfinite(d))
		return 0.0;
	return d;
}

double nodeTimeUntil(const ManoeuvreNode *n, double now)
{
	// May come back negative if the burn is already in the past. That is not this
	// function's problem to solve — see node.h.
	if (!n || !n->active)
		return 0.0;
	return n->t - now;
}

bool nodeTimeAtTrue(const Orbit *o, double nu, double after, double *out_t)
{
	if (!o || !isfinite(nu) || !isfinite(after) || !isfinite(o->e) || !isfinite(o->t0))
		return false;

	const double n = orbitMeanMotion(o);
	if (!isfinite(n) || n <= 0.0)
		return false;

	const double E = orbitEccentricFromTrue(nu, o->e);
	if (!isfinite(E))
		return false;

	// Ellipse: M = E - e sin E. Hyperbola: M = e sinh H - H (H is what orbit.h calls
	// the "eccentric anomaly" for an open orbit; orbitEccentricFromTrue returns it
	// under the same name for either conic type).
	const double M = orbitIsClosed(o) ? (E - o->e * sin(E))
	                                   : (o->e * sinh(E) - E);
	if (!isfinite(M))
		return false;

	double t = o->t0 + M / n;
	if (!isfinite(t))
		return false;

	if (orbitIsClosed(o)) {
		const double period = orbitPeriod(o);
		if (!isfinite(period) || period <= 0.0)
			return false;
		if (t < after) {
			// Jump most of the way there in one step rather than looping one period
			// at a time — `after` can legitimately be many periods away (a node
			// dragged deep into the future) — then mop up any shortfall left by
			// floating-point rounding in the division above.
			const double k = ceil((after - t) / period);
			t += k * period;
			while (t < after)
				t += period;

			// P24, wave 6 — THE JUMP GETS ITS OWN FINITENESS CHECK. Every input to this
			// function is checked above, but `k * period` is a product of two finite
			// numbers that can still overflow to infinity: `after` is a simulation time
			// the player can drag arbitrarily far ahead under time warp, and a short
			// period divides into it to give an enormous k. An infinite t then walks
			// straight past the `while` (infinity is not less than anything) and out
			// through *out_t as a manoeuvre node scheduled at the end of time, which the
			// caller has no reason to distrust because this function returned true.
			if (!isfinite(t))
				return false;
		}
	} else {
		// An open orbit passes through any given true anomaly exactly once, ever.
		// If that one occurrence is already behind `after`, there is no later one to
		// advance to.
		if (t < after)
			return false;
	}

	if (out_t)
		*out_t = t;
	return true;
}

void nodeAdjust(ManoeuvreNode *n, double d_pro, double d_norm, double max_dv)
{
	if (!n || !n->active)
		return;

	n->dv_pro  += d_pro;
	n->dv_norm += d_norm;

	if (!isfinite(max_dv) || max_dv <= 0.0)
		return;

	const double mag = hypot(n->dv_pro, n->dv_norm);
	if (mag > max_dv) {
		// Scale both components by the same factor so the burn's DIRECTION survives
		// the clamp — see node.h for why clamping each axis on its own would be a
		// bug, not just an inconvenience.
		const double scale = max_dv / mag;
		n->dv_pro  *= scale;
		n->dv_norm *= scale;
	}
}
