#include "trajectory.h"

#include <math.h>
#include <stddef.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ---------------------------------------------------------------------------------
// The warp
// ---------------------------------------------------------------------------------

double trajWarp(double s, double d)
{
	if (d < 0.0) d = 0.0;
	if (d > TRAJ_DENSITY_MAX) d = TRAJ_DENSITY_MAX;
	// s - (d/2pi) sin(2 pi s). Derivative 1 - d cos(2 pi s): (1-d) at both ends, (1+d)
	// in the middle. Monotone for any d < 1, which is why the clamp above is load
	// bearing rather than defensive.
	return s - (d / (2.0 * M_PI)) * sin(2.0 * M_PI * s);
}

// One side of the open-orbit warp: `u` runs 0 at the far end to 1 at the craft, and the
// result is the fraction of the way from the far end to the craft.
//
// u^k with k >= 1 has derivative k*u^(k-1), which goes to zero as u -> 0 for k > 1 and
// reaches its maximum at u = 1. Reading that with u = 1 AT THE CRAFT would put the
// coarse steps next to the rocket, so the caller feeds it (1 - fraction) and mirrors the
// result; see openNu below. k = 1/(1-d) gives k = 1 (uniform) at d = 0.
static double openSide(double u, double d)
{
	if (d < 0.0) d = 0.0;
	if (d > TRAJ_DENSITY_MAX) d = TRAJ_DENSITY_MAX;
	const double k = 1.0 / (1.0 - d);
	return pow(u, k);
}

// ---------------------------------------------------------------------------------
// Sampling
// ---------------------------------------------------------------------------------

// True anomaly for sample `i` of `n` on an OPEN conic spanning [lo, hi] with the craft
// at `now`.
static double openNu(int i, int n, double lo, double hi, double now, double d)
{
	const double s  = (double)i / (double)(n - 1);
	const double sp = (hi > lo) ? (now - lo) / (hi - lo) : 0.5;
	const double s0 = (sp < 0.0) ? 0.0 : (sp > 1.0 ? 1.0 : sp);

	if (s <= s0) {
		// Behind the craft. u = 0 at the trim end, 1 at the craft.
		if (s0 <= 0.0) return lo;
		const double u = s / s0;
		// Mirror so the fine end is the craft: measure the distance BACK from the craft.
		return now - (now - lo) * openSide(1.0 - u, d);
	}
	if (s0 >= 1.0) return hi;
	const double u = (s - s0) / (1.0 - s0);
	return now + (hi - now) * openSide(u, d);
}

int trajSample(const Orbit *o, double nu_now, const TrajPolicy *p,
               wvec2 *out, int count, int max)
{
	if (!o || !p || !out || max < 2) return 0;
	int n = count;
	if (n > max) n = max;
	if (n < 2) n = 2;

	if (orbitIsClosed(o)) {
		for (int i = 0; i < n; i++) {
			const double s  = (double)i / (double)(n - 1);
			const double nu = nu_now + 2.0 * M_PI * trajWarp(s, p->density);
			orbitStateAtTrue(o, nu, &out[i], NULL);
		}
		// The seam is at the craft by construction (s = 0 and s = 1 both give nu_now),
		// but floating point does not guarantee the two conic evaluations agree to the
		// last bit. Close it exactly, so the ring never shows a hairline gap under the
		// rocket at maximum zoom.
		out[n - 1] = out[0];
		return n;
	}

	double f = p->open_frac;
	if (f < 0.0) f = 0.0;
	if (f > 1.0) f = 1.0;
	const double inf = orbitTrueAnomalyInfinity(o);
	const double lo  = -inf * f;
	const double hi  =  inf * f;
	// The craft can sit outside the trimmed span — a hyperbolic craft far out on an
	// asymptote with open_frac small. Clamping keeps the concentration at the nearest
	// drawn end rather than producing a mapping that runs backwards.
	double now = nu_now;
	if (now < lo) now = lo;
	if (now > hi) now = hi;

	for (int i = 0; i < n; i++)
		orbitStateAtTrue(o, openNu(i, n, lo, hi, now, p->density), &out[i], NULL);
	return n;
}

// ---------------------------------------------------------------------------------
// Segment rejection
// ---------------------------------------------------------------------------------

bool trajSegmentVisible(vec2 a, vec2 b, float half_w, float w, float h)
{
	// Widen the rectangle instead of the segment: a line of width 2*half_w touching the
	// screen edge is the same question as a zero-width line touching a rectangle grown
	// by half_w on every side.
	const float x0 = -half_w, x1 = w + half_w;
	const float y0 = -half_w, y1 = h + half_w;

	const float dx = b.x - a.x;
	const float dy = b.y - a.y;

	// Liang-Barsky: walk the four slabs, shrinking the parameter interval [t0, t1].
	// If it ever inverts, the segment misses.
	float t0 = 0.0f, t1 = 1.0f;
	const float pq[8] = {
		-dx, a.x - x0,
		 dx, x1 - a.x,
		-dy, a.y - y0,
		 dy, y1 - a.y,
	};
	for (int i = 0; i < 4; i++) {
		const float pp = pq[i * 2];
		const float qq = pq[i * 2 + 1];
		if (pp == 0.0f) {
			// Parallel to this slab. Outside it means outside the rectangle entirely,
			// whatever the other three say.
			if (qq < 0.0f) return false;
			continue;
		}
		const float r = qq / pp;
		if (pp < 0.0f) {
			if (r > t1) return false;
			if (r > t0) t0 = r;
		} else {
			if (r < t0) return false;
			if (r < t1) t1 = r;
		}
	}
	return t0 <= t1;
}

int trajVisibleSegments(const vec2 *pts, int count, float half_w, float w, float h)
{
	if (!pts || count < 2) return 0;
	int n = 0;
	for (int i = 1; i < count; i++)
		if (trajSegmentVisible(pts[i - 1], pts[i], half_w, w, h)) n++;
	return n;
}
