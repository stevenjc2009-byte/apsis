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
	// P24, wave 7 — FAIL CLOSED on a non-finite endpoint. Liang-Barsky's whole
	// mechanism is a chain of comparisons against t0/t1, and every comparison
	// against NaN is false — including `pp == 0.0f` AND `pp < 0.0f` on the same
	// slab, so a NaN slab takes neither branch that would narrow or reject the
	// interval and just falls through untouched. With all four slabs doing
	// nothing, control reaches `return t0 <= t1` still at its initial 0 <= 1,
	// which reports the segment VISIBLE. trajMarkerBuild's isfinite(m->ap_r)
	// guard is proof this pipeline already produces non-finite points, so this
	// is not a hypothetical: it is the one path that turns a NaN sample into a
	// NaN vertex in the shared buffer instead of dropping it.
	//
	// Rejected: patching the four slab comparisons individually (e.g. spelling
	// each as `!(pp < 0.0f)` / `!(r < t0)`) so NaN loses every comparison it
	// touches. That reproduces fail-closed behaviour but scatters the NaN
	// handling across four near-identical branches, any one of which regresses
	// silently on the next edit to this loop. Rejected: leaving the guard to
	// the caller (trajDrawBuild) — this function is the tested boundary C9
	// promises "segments outside the viewport are dropped before they are
	// emitted" against, and a caller-side-only fix would leave this function
	// itself still reporting NaN as visible to any other caller or test.
	// A single upfront isfinite check on both endpoints is the one place that
	// cannot be bypassed and cannot drift out of sync with the slab loop.
	if (!isfinite(a.x) || !isfinite(a.y) || !isfinite(b.x) || !isfinite(b.y))
		return false;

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

// ---------------------------------------------------------------------------------
// Markers
// ---------------------------------------------------------------------------------

void trajMarkers(const Orbit *o, double nu_now, double soi_r, TrajMarkers *out)
{
	if (!out)
		return;

	// Written-every-call, per the header: a caller that skips filling this struct on
	// some frame would otherwise show the previous orbit's markers over the current one.
	out->has_ap = false;
	out->has_pe = false;
	out->soi    = TRAJ_SOI_NONE;
	if (!o)
		return;

	// PERIAPSIS, always. nu = 0 is where the conic equation is at its smallest radius,
	// for closed and open orbits alike — every conic has one.
	const double pe_r = orbitPeriapsis(o);
	if (isfinite(pe_r) && pe_r > 0.0) {
		out->has_pe = true;
		out->pe_r   = pe_r;
		orbitStateAtTrue(o, 0.0, &out->pe, NULL);
	}

	// APOAPSIS, closed only. nu = PI is the other turning point; an escape trajectory's
	// "furthest point" is infinity, which is not a place to draw.
	if (orbitIsClosed(o)) {
		const double ap_r = orbitApoapsis(o);
		if (isfinite(ap_r) && ap_r > 0.0) {
			out->has_ap = true;
			out->ap_r   = ap_r;
			orbitStateAtTrue(o, M_PI, &out->ap, NULL);
		}
	}

	// THE SOI HAND-OFF MARKER. The boundary is a circle of radius soi_r about the
	// primary, so the crossing is pure conic arithmetic:
	//
	//     p / (1 + e cos nu) = soi_r   =>   cos nu = (p/soi_r - 1) / e
	//
	// An almost-circular orbit (e ~ 0) whose radius never reaches the boundary has no
	// meaningful x, and neither does one whose x leaves [-1, 1]: both mean the whole
	// conic stays inside, which is most of the game's flying. The root body's sphere is
	// HUGE_VAL by construction (sim/soi.h), so a craft still orbiting the Sun answers
	// NONE through that same test rather than needing a special case here.
	if (!isfinite(soi_r) || !(soi_r > 0.0))
		return;

	const double e = o->e;
	const double p = orbitSemiLatus(o);
	// E_CIRCULAR, not a local 1e-9: this is the same "too round for a periapsis direction
	// to mean anything" decision sim/orbit.c makes, and it was a second copy of the number
	// until P18 put the constant in orbit.h.
	if (!isfinite(e) || !isfinite(p) || !(e > E_CIRCULAR) || !(p > 0.0))
		return;

	const double x = (p / soi_r - 1.0) / e;
	if (!(x >= -1.0) || !(x <= 1.0))
		return;

	const double a = acos(x);

	// An open conic only EXISTS between its asymptotes. Both solutions lie symmetric
	// about zero, so if +a is past the asymptote, -a is too, and there is nothing to
	// mark anywhere on the reachable arc.
	if (!orbitIsClosed(o) && !(a <= orbitTrueAnomalyInfinity(o)))
		return;

	// The next solution ahead of the craft, in travel direction. Anomalies always
	// increase along the flight (orbit.h), so each candidate's delta is wrapped into
	// [0, 2pi) for a closed conic — both crossings come round eventually, take the
	// sooner — and for an open one read literally, because each happens once and one
	// of them may already be behind the craft.
	double best_d = 0.0, best_nu = 0.0;
	bool   found  = false;
	for (int k = 0; k < 2; k++) {
		const double cand = (k == 0) ? a : -a;
		double d = cand - nu_now;
		if (orbitIsClosed(o)) {
			d = fmod(d, 2.0 * M_PI);
			if (d < 0.0)
				d += 2.0 * M_PI;
		} else if (d < 0.0) {
			continue;   // that crossing already happened
		}
		if (!found || d < best_d) {
			found   = true;
			best_d  = d;
			best_nu = cand;
		}
	}
	if (!found)
		return;

	// Which side it leaves to: dr/dnu = p e sin(nu) / (1+e cos nu)^2, whose sign is
	// sin(nu)'s. Positive means the radius is growing through the boundary — leaving
	// for the parent; negative means falling through from outside, which is what an
	// 8.2 warp overshoot or a fresh hyperbolic capture can briefly show.
	orbitStateAtTrue(o, best_nu, &out->soi_pt, NULL);
	out->soi = (sin(best_nu) >= 0.0) ? TRAJ_SOI_EXIT : TRAJ_SOI_ENTER;
}
