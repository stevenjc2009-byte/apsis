// APSIS host tests — sim/trajectory (Phase 6.2, constraint C9).
//
// C9 makes two claims and this file exists to make both of them falsifiable:
//
//   1. "More sample points near the craft, fewer far away." Tested as a property of the
//      warp (monotone, hits its endpoints, smallest step at the craft) and then as a
//      property of the sampled geometry (the arc next to the craft gets more points than
//      the equally-long arc opposite it). The second is the one that would actually go
//      red if the warp were wired in backwards, which is the plausible mistake.
//
//   2. "Segments outside the viewport are dropped before they are emitted." Tested on
//      the two cases that separate a real clip from the two cheap tests that look like
//      one: a chord crossing the screen with BOTH endpoints outside it (an endpoint test
//      would reject it), and a diagonal whose bounding box overlaps a screen corner it
//      never enters (a box test would accept it).

#include <math.h>

#include "test.h"

#include "../source/sim/orbit.h"
#include "../source/sim/trajectory.h"
#include "../source/sim/vec2.h"
#include "../source/sim/wvec2.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// The planet APSIS actually ships: g0 9.81 m/s^2 at r 318550 m.
#define MU (9.81 * 318550.0 * 318550.0)

#define MAXPTS 256

static double arcLen(const wvec2 *p, int from, int to)
{
	double d = 0.0;
	for (int i = from + 1; i <= to; i++)
		d += wvDist(p[i - 1], p[i]);
	return d;
}

void test_trajectory(void)
{
	printf("\n-- sim/trajectory (6.2, C9) --\n");

	// ------------------------------------------------------------------
	// The warp on its own
	// ------------------------------------------------------------------

	CHECK_NEAR_D("warp starts at 0", trajWarp(0.0, 0.6), 0.0, 1e-12);
	CHECK_NEAR_D("warp ends at 1",   trajWarp(1.0, 0.6), 1.0, 1e-12);
	CHECK_NEAR_D("warp is the identity at density 0",
	             trajWarp(0.37, 0.0), 0.37, 1e-12);

	// Monotone, and never doubling back, over the whole legal density range. A warp that
	// reverses puts two consecutive samples out of order, which draws a quad that folds
	// through itself — visible as a bright wedge, and impossible to diagnose from the
	// picture alone.
	{
		int bad = 0;
		for (int di = 0; di <= 19; di++) {
			const double d = (double)di * 0.05;
			double prev = -1.0;
			for (int i = 0; i <= 400; i++) {
				const double w = trajWarp((double)i / 400.0, d);
				if (!(w > prev)) bad++;
				prev = w;
			}
		}
		CHECK_EQ_INT("warp is strictly increasing at every legal density", bad, 0);
	}

	// The actual C9 property: the step is smallest at the craft (s = 0) and largest
	// opposite it (s = 0.5).
	{
		const double d  = 0.7;
		const double h  = 1.0 / 512.0;
		const double at_craft = trajWarp(h, d) - trajWarp(0.0, d);
		const double at_far   = trajWarp(0.5 + h, d) - trajWarp(0.5, d);
		CHECK_TRUE("step at the craft is smaller than the step opposite it",
		           at_craft < at_far);
		// 1 - d against 1 + d: 0.3 against 1.7, a factor of 5.67 at this density.
		CHECK_NEAR_D("and by the ratio (1+d)/(1-d)",
		             at_far / at_craft, (1.0 + d) / (1.0 - d), 0.05);
	}

	// Density above 1 is not a legal warp — it would reverse. The clamp is what makes
	// that safe, and it has to be the SAME clamp the sampler uses, so this checks the
	// exported function rather than reaching into the .c.
	CHECK_NEAR_D("density is clamped, so 1.0 and 5.0 warp identically",
	             trajWarp(0.25, 1.0), trajWarp(0.25, 5.0), 1e-15);
	{
		int bad = 0;
		double prev = -1.0;
		for (int i = 0; i <= 400; i++) {
			const double w = trajWarp((double)i / 400.0, 4.0);
			if (!(w > prev)) bad++;
			prev = w;
		}
		CHECK_EQ_INT("an out-of-range density still produces a monotone warp", bad, 0);
	}

	// ------------------------------------------------------------------
	// Sampling a closed orbit
	// ------------------------------------------------------------------

	// A 400 km circular-ish orbit with some eccentricity, so periapsis and apoapsis are
	// genuinely different distances and the concentration test cannot pass by accident
	// on a circle.
	Orbit o;
	{
		const wvec2 r = wv(718550.0, 0.0);
		const wvec2 v = wv(0.0, 1300.0);
		o = orbitFromState(r, v, MU, 0.0);
	}
	CHECK_TRUE("the test orbit is closed", orbitIsClosed(&o));

	wvec2 uni[MAXPTS], warped[MAXPTS];
	TrajPolicy pu = { 0.0, 0.5 };
	TrajPolicy pw = { 0.7, 0.5 };

	const double nu_now = 0.0;  // at periapsis
	const int nu_count = 129;   // odd, so index 64 is exactly half way round

	CHECK_EQ_INT("uniform sample returns the requested count",
	             trajSample(&o, nu_now, &pu, uni, nu_count, MAXPTS), nu_count);
	CHECK_EQ_INT("warped sample returns the requested count",
	             trajSample(&o, nu_now, &pw, warped, nu_count, MAXPTS), nu_count);

	// The ring closes exactly. A hairline gap under the rocket at maximum zoom reads as
	// a rendering bug and would be chased in the wrong file.
	CHECK_NEAR_D("closed orbit: last point is exactly the first",
	             wvDist(uni[0], uni[nu_count - 1]), 0.0, 0.0);
	CHECK_NEAR_D("closed orbit: warped last point is exactly the first",
	             wvDist(warped[0], warped[nu_count - 1]), 0.0, 0.0);

	// Both samplings start at the craft.
	{
		wvec2 here;
		orbitStateAtTrue(&o, nu_now, &here, NULL);
		CHECK_NEAR_D("uniform sample starts at the craft", wvDist(uni[0], here), 0.0, 1e-6);
		CHECK_NEAR_D("warped sample starts at the craft", wvDist(warped[0], here), 0.0, 1e-6);
	}

	// THE C9 CLAIM, on the geometry rather than on the warp. Take the first eighth of the
	// sample budget — the points nearest the craft — and measure how much ARC they cover.
	// Concentrating points there means each one covers less ground.
	{
		const int eighth = nu_count / 8;
		const double near_uni = arcLen(uni, 0, eighth);
		const double near_wrp = arcLen(warped, 0, eighth);
		CHECK_TRUE("warping shortens the arc the first eighth of the points covers",
		           near_wrp < near_uni * 0.6);

		// And the mirror of it: the eighth opposite the craft covers MORE.
		const int mid = nu_count / 2;
		const double far_uni = arcLen(uni, mid, mid + eighth);
		const double far_wrp = arcLen(warped, mid, mid + eighth);
		CHECK_TRUE("and lengthens the arc the far-side points cover",
		           far_wrp > far_uni * 1.4);
	}

	// Sampling from somewhere other than periapsis must concentrate THERE, not at
	// periapsis. This is the assertion that goes red if the warp is applied to the
	// absolute true anomaly instead of to the offset from the craft — which draws a
	// perfectly plausible picture that is simply dense in the wrong place.
	{
		wvec2 q[MAXPTS];
		const double nu2 = 2.0;
		CHECK_EQ_INT("sample from mid-orbit returns the requested count",
		             trajSample(&o, nu2, &pw, q, nu_count, MAXPTS), nu_count);
		wvec2 here;
		orbitStateAtTrue(&o, nu2, &here, NULL);
		CHECK_NEAR_D("sample from mid-orbit starts at the craft",
		             wvDist(q[0], here), 0.0, 1e-6);

		const int eighth = nu_count / 8;
		const int mid    = nu_count / 2;
		CHECK_TRUE("the dense end followed the craft round the orbit",
		           arcLen(q, 0, eighth) < arcLen(q, mid, mid + eighth));
	}

	// Degenerate requests must not write past the end or return nonsense.
	CHECK_EQ_INT("a count of 1 is raised to 2", trajSample(&o, 0.0, &pw, uni, 1, MAXPTS), 2);
	CHECK_EQ_INT("count is clamped to max", trajSample(&o, 0.0, &pw, uni, 999, 32), 32);
	CHECK_EQ_INT("a max below 2 samples nothing", trajSample(&o, 0.0, &pw, uni, 8, 1), 0);
	CHECK_EQ_INT("a null orbit samples nothing",
	             trajSample(NULL, 0.0, &pw, uni, 8, MAXPTS), 0);

	// ------------------------------------------------------------------
	// Sampling an open orbit
	// ------------------------------------------------------------------

	{
		// Escape and then some: 3000 m/s at the surface against 2500 m/s escape.
		const wvec2 r = wv(318550.0, 0.0);
		const wvec2 v = wv(0.0, 3000.0);
		Orbit h = orbitFromState(r, v, MU, 0.0);
		CHECK_TRUE("the escape orbit is open", !orbitIsClosed(&h));

		wvec2 hp[MAXPTS];
		TrajPolicy ph = { 0.7, 0.6 };
		const int n = trajSample(&h, 0.0, &ph, hp, 65, MAXPTS);
		CHECK_EQ_INT("open orbit returns the requested count", n, 65);

		// It must NOT close: an open conic that draws a ring is the failure this catches.
		CHECK_TRUE("open orbit does not close on itself",
		           wvDist(hp[0], hp[n - 1]) > 1000.0);

		// Every sampled radius is finite and outside the planet's centre. `open_frac`
		// trimming exists precisely so this cannot run off to infinity.
		int bad = 0;
		for (int i = 0; i < n; i++) {
			const double d = wvLen(hp[i]);
			if (!(d > 1.0) || !(d < 1e12)) bad++;
		}
		CHECK_EQ_INT("every open-orbit sample is finite and off the origin", bad, 0);

		// Concentration again: the craft is at true anomaly 0, which is the MIDDLE of the
		// span this time, so the dense region is around index n/2 rather than at an end.
		const double mid_arc  = arcLen(hp, n / 2 - 4, n / 2 + 4);
		const double end_arc  = arcLen(hp, n - 9, n - 1);
		CHECK_TRUE("open orbit: eight steps at the craft cover less than eight at the end",
		           mid_arc < end_arc);

		// A larger open_frac must draw a longer line, not a differently-shaped one.
		wvec2 hp2[MAXPTS];
		TrajPolicy ph2 = { 0.7, 0.95 };
		const int n2 = trajSample(&h, 0.0, &ph2, hp2, 65, MAXPTS);
		CHECK_TRUE("a bigger open_frac reaches further out",
		           wvLen(hp2[n2 - 1]) > wvLen(hp[n - 1]));
	}

	// ------------------------------------------------------------------
	// Segment rejection
	// ------------------------------------------------------------------

	const float W = 400.0f, H = 240.0f, HW = 1.5f;

	CHECK_TRUE("a segment wholly on screen is kept",
	           trajSegmentVisible(v2(50, 50), v2(300, 200), HW, W, H));

	CHECK_TRUE("a segment wholly to the left is dropped",
	           !trajSegmentVisible(v2(-500, 50), v2(-100, 200), HW, W, H));
	CHECK_TRUE("a segment wholly above is dropped",
	           !trajSegmentVisible(v2(50, 500), v2(300, 900), HW, W, H));

	// THE CASE AN ENDPOINT TEST GETS WRONG: a chord crossing the whole screen with both
	// ends far outside it. At surface zoom on a 300 km orbit this is most of the visible
	// trajectory, so getting it wrong is not an edge case — it deletes the line.
	CHECK_TRUE("a chord crossing the screen with both ends outside it is KEPT",
	           trajSegmentVisible(v2(-1000, 120), v2(1400, 120), HW, W, H));
	CHECK_TRUE("...and diagonally too",
	           trajSegmentVisible(v2(-200, -200), v2(600, 440), HW, W, H));

	// THE CASE A BOUNDING-BOX TEST GETS WRONG: a diagonal whose box covers the screen's
	// bottom-left corner but which never enters the rectangle.
	CHECK_TRUE("a diagonal whose bounding box overlaps the screen but which misses it is DROPPED",
	           !trajSegmentVisible(v2(-400, 60), v2(60, -400), HW, W, H));

	// The width matters at the boundary: a line 1.5 px wide whose centre is 1 px off
	// screen still puts fragments on it.
	CHECK_TRUE("a segment 1 px off the edge is kept because the line has width",
	           trajSegmentVisible(v2(-1.0f, 10), v2(-1.0f, 200), HW, W, H));
	CHECK_TRUE("a segment 10 px off the edge is not",
	           !trajSegmentVisible(v2(-10.0f, 10), v2(-10.0f, 200), HW, W, H));

	// A zero-length segment is a point, and the answer must still be sane. This turns up
	// for real: at a low density the far-side steps are large, but at high zoom the near
	// steps can round to nothing in float.
	CHECK_TRUE("a degenerate segment on screen is kept",
	           trajSegmentVisible(v2(200, 120), v2(200, 120), HW, W, H));
	CHECK_TRUE("a degenerate segment off screen is dropped",
	           !trajSegmentVisible(v2(-900, 120), v2(-900, 120), HW, W, H));

	// P24, wave 7 — THE FAIL-OPEN CASE. Liang-Barsky walks four slabs shrinking
	// [t0, t1], and every comparison against a NaN operand is false. A false
	// comparison at `if (pp == 0.0f)` sends the slab into the `else` branch (since
	// `pp < 0.0f` is ALSO false for NaN), where `r < t0` and `r < t1` are false too —
	// so a NaN slab does nothing at all instead of rejecting, and control falls
	// through to `return t0 <= t1`, still 0 <= 1, still true. A trajectory point that
	// is NaN — which trajMarkerBuild's own isfinite(m->ap_r) guard proves this
	// pipeline already produces — was therefore reported VISIBLE and would have gone
	// into the shared vertex buffer as a NaN vertex. Every one of a NaN in a.x, a.y,
	// b.x, and b.y is exercised separately, because NaN in only one coordinate is
	// enough to poison the two slabs that touch it and none of the other two.
	CHECK_TRUE("a segment with NaN in a.x is not visible",
	           !trajSegmentVisible(v2(NAN, 50), v2(300, 200), HW, W, H));
	CHECK_TRUE("a segment with NaN in a.y is not visible",
	           !trajSegmentVisible(v2(50, NAN), v2(300, 200), HW, W, H));
	CHECK_TRUE("a segment with NaN in b.x is not visible",
	           !trajSegmentVisible(v2(50, 50), v2(NAN, 200), HW, W, H));
	CHECK_TRUE("a segment with NaN in b.y is not visible",
	           !trajSegmentVisible(v2(50, 50), v2(300, NAN), HW, W, H));

	// ------------------------------------------------------------------
	// Rejection over a real sampled orbit — the claim a screenshot cannot settle
	// ------------------------------------------------------------------
	//
	// Project the closed orbit above to screen space at two zooms and count survivors.
	// Zooming IN must reject more segments. This is the only place C9's second half is
	// tested end to end, and it is deliberately done with a hand-rolled projection rather
	// than the real Camera: sim/camera.h is a separate tested module, and pulling it in
	// here would make a trajectory failure and a camera failure look the same.
	{
		// The camera follows the CRAFT, not the planet — so the projection is centred on
		// uni[0]. Centring on the primary instead is what the first version of this test
		// did, and it made both zooms wrong at once: the orbit is 1.8 Mm across, so the
		// far view lost most of it off the top and bottom, and the near view was looking
		// at the planet's centre 718 km from any part of the line.
		vec2 far_px[MAXPTS], near_px[MAXPTS];
		const double mpp_far  = 20000.0;  // whole orbit comfortably on screen
		const double mpp_near = 20.0;     // a few kilometres across
		for (int i = 0; i < nu_count; i++) {
			const double dx = uni[i].x - uni[0].x;
			const double dy = uni[i].y - uni[0].y;
			far_px[i]  = v2((float)(dx / mpp_far  + (double)W * 0.5),
			                (float)(dy / mpp_far  + (double)H * 0.5));
			near_px[i] = v2((float)(dx / mpp_near + (double)W * 0.5),
			                (float)(dy / mpp_near + (double)H * 0.5));
		}
		const int vis_far  = trajVisibleSegments(far_px,  nu_count, HW, W, H);
		const int vis_near = trajVisibleSegments(near_px, nu_count, HW, W, H);

		CHECK_TRUE("zoomed out, most of the orbit survives the cull",
		           vis_far > nu_count / 2);
		CHECK_TRUE("zoomed in, most of it is rejected", vis_near < nu_count / 4);
		CHECK_TRUE("zooming in strictly increases the number rejected",
		           vis_near < vis_far);
		// Not zero: the craft is on the orbit and the camera is centred on the primary,
		// so SOMETHING crosses the screen. A cull that rejected everything would pass a
		// "rejects more" test while drawing nothing at all.
		CHECK_TRUE("but the cull never rejects the whole line", vis_near > 0);
	}

	CHECK_EQ_INT("a one-point line has no segments",
	             trajVisibleSegments(NULL, 0, HW, W, H), 0);
}
