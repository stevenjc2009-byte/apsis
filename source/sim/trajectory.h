// APSIS — trajectory sampling with adaptive density, and segment-level viewport
// rejection. Phase 6.2, and the whole of constraint C9:
//
//     "More sample points near the craft, fewer far away; segments outside the
//      viewport are dropped before they are emitted."
//
// WHY THIS IS NOT JUST orbitSampleTrajectory
// ------------------------------------------
// 2.5 already samples an orbit by true anomaly rather than by time, which is what
// makes 200 points cost one conic evaluation each instead of 200 runs of Newton's
// method. That is the CPU half of the problem and it is solved.
//
// This module is the other two halves, and both of them exist because of the same
// hard fact: the PICA200 HAS NO LINE PRIMITIVE. A 200-point trajectory is 199 quads,
// 1194 vertices, all of them alpha-blended. Phase 1 measured it as the second-largest
// vertex producer in the whole worst-case scene. So:
//
//   1. Points must go where they are worth having. A uniform sweep spends the same
//      number of vertices on the far side of the orbit — often a few pixels of arc,
//      or entirely off screen — as it does on the metre-scale curve right next to the
//      craft, which is the only part the player is actually reading.
//
//   2. Segments that cannot be seen must never become vertices. Rejecting at the
//      SEGMENT level rather than at the whole-line level is the point: a zoomed-in
//      view of a 300 km orbit has essentially all of the line off screen and a handful
//      of segments crossing it, and the whole-line test would keep all 199.
//
// WHAT IS DELIBERATELY NOT HERE
// -----------------------------
// No camera, no projection, no vertices. This module takes an Orbit and produces world
// points; it takes SCREEN points and answers a yes/no. Everything between the two —
// cameraProject, the quad extrusion — lives in gfx/trajdraw.c, which cannot be
// host-tested because it needs citro3d's types. Keeping the arithmetic on this side of
// that line is what makes C9 testable at all.

#pragma once

#include <stdbool.h>

#include "orbit.h"
#include "vec2.h"
#include "wvec2.h"

// ---------------------------------------------------------------------------------
// Sampling
// ---------------------------------------------------------------------------------

typedef struct {
	// How much of the sample budget to pull towards the craft, 0..1.
	//
	// 0 is a uniform sweep — every point the same true-anomaly step apart, exactly what
	// orbitSampleTrajectory does. Approaching 1 crowds nearly everything into the arc
	// the craft is on and leaves the far side as a coarse polygon.
	//
	// It must stay STRICTLY BELOW 1. At exactly 1 the warp's derivative reaches zero at
	// the craft and the mapping stops being injective — consecutive samples land on the
	// same point, which draws a degenerate zero-length quad and, worse, makes the
	// segment cull below meaningless. trajSample clamps rather than trusting the caller.
	double density;

	// For OPEN orbits only: how far towards the asymptotes to draw, 0..1. An open conic
	// runs to infinity in both directions and the line has to stop somewhere. Ignored
	// for closed orbits, which stop on their own after one revolution.
	double open_frac;
} TrajPolicy;

// The largest `density` trajSample will use, whatever it is handed. See the field
// comment: at 1.0 the warp is no longer injective.
#define TRAJ_DENSITY_MAX 0.95

// Samples `count` points along `o`, concentrated around true anomaly `nu_now` — which
// is where the craft is. Writes into `out` and returns the number written (`count`,
// clamped to `max` and to at least 2).
//
// CLOSED ORBIT: the samples span one full revolution starting and ending at the craft,
// so out[0] and out[count-1] are the SAME POINT and the line closes into a ring. That
// is deliberate — a trajectory with a visible seam somewhere arbitrary looks like a
// rendering bug, and putting the seam at the craft hides it under the rocket.
//
// OPEN ORBIT: the samples span the asymptotes trimmed by `open_frac`, still concentrated
// around nu_now, and the ends are genuinely different points.
//
// THE WARP. For a closed orbit, with s running 0..1 across the sample budget:
//
//     nu(s) = nu_now + 2*PI * ( s - (d / (2*PI)) * sin(2*PI*s) )
//
// Its derivative is 1 - d*cos(2*PI*s), which is (1-d) at the craft — small — and (1+d)
// on the far side — large. So the true-anomaly step is smallest next to the rocket and
// largest opposite it, which is exactly C9's wording, and the mapping stays monotone for
// any d < 1 so the points never double back. It costs one sin per point on top of the
// conic evaluation orbitStateAtTrue was already doing.
int trajSample(const Orbit *o, double nu_now, const TrajPolicy *p,
               wvec2 *out, int count, int max);

// The warp on its own, exposed because it is the part worth testing directly: it must
// be monotone, it must hit 0 at s=0 and 1 at s=1, and its step must be smallest at the
// ends. `d` is clamped to TRAJ_DENSITY_MAX here too, so the test and the sampler cannot
// disagree about what happens at d = 1.
double trajWarp(double s, double d);

// ---------------------------------------------------------------------------------
// Segment rejection (the second half of C9)
// ---------------------------------------------------------------------------------

// Is the segment a->b, drawn `half_w` pixels wide, capable of putting a fragment inside
// the screen rectangle?
//
// Screen coordinates: the same convention gfx uses — origin at the BOTTOM LEFT, x right,
// y up, so the rectangle is [0,w] x [0,h]. `half_w` widens the rectangle rather than the
// segment, which is the same test and one fewer thing to get wrong.
//
// This is a Liang-Barsky slab clip, kept because the obvious alternatives are both
// wrong in a way that matters here:
//
//   - Testing whether either ENDPOINT is on screen misses the case that dominates a
//     zoomed-in view, where a chord crosses the whole screen with both ends far outside
//     it. That is not an edge case; at surface zoom on a 300 km orbit it is most of the
//     visible line.
//   - Testing the segment's bounding box against the screen accepts a long diagonal
//     whose box overlaps a corner it never actually enters. Cheap, but it fails in
//     precisely the zoomed-in case the first one fails in, so the two together still do
//     not cover it.
bool trajSegmentVisible(vec2 a, vec2 b, float half_w, float w, float h);

// How many of `count`-1 consecutive segments in `pts` survive the test. Pure counting,
// no output: this exists so a host test can assert that zooming in really does reject
// more, which is the only claim in C9 that a screenshot cannot settle.
int trajVisibleSegments(const vec2 *pts, int count, float half_w, float w, float h);

// ---------------------------------------------------------------------------------
// Markers (P8)
// ---------------------------------------------------------------------------------
//
// The three annotations the map needs on top of the line itself: apoapsis, periapsis,
// and the point where this conic stops being true — the SOI hand-off. All of it is one
// conic evaluation each, all of it is about the CURRENT primary's centre, and none of
// it knows a camera exists. That split is C9's own: arithmetic here, projection in
// gfx/trajdraw.c, so the host suite can pin the geometry exactly.

// Which way the conic crosses the primary's SOI boundary at its next crossing ahead.
// EXIT is radius growing through the boundary — leaving for the parent's frame, which
// is where soiTransition would hand the craft. ENTER is radius falling through it,
// which can only be seen from slightly OUTSIDE the sphere (8.2 documents that warp can
// overshoot the crossing by a frame): the craft is arriving back at this primary, and
// the body beyond the boundary is still the parent's.
typedef enum {
	TRAJ_SOI_NONE = 0,
	TRAJ_SOI_EXIT,
	TRAJ_SOI_ENTER
} TrajSoiEvent;

typedef struct {
	bool   has_ap;    // apoapsis exists only on a closed conic; an escape has none
	bool   has_pe;
	wvec2  ap;        // positions ABOUT THE PRIMARY'S CENTRE — planet frame, metres
	wvec2  pe;
	double ap_r;      // radii from the centre, metres. What "AP 142 KM" subtracts from.
	double pe_r;

	TrajSoiEvent soi;
	wvec2        soi_pt;   // where the conic meets the boundary, when soi != NONE
} TrajMarkers;

// Fills `out` for `o`, whose craft is at true anomaly `nu_now`, against a current
// primary whose sphere of influence is `soi_r` metres. Every field is written every
// call — absent things are written as false/NONE rather than left stale — so a caller
// cannot show last frame's apoapsis through this frame's hyperbola.
//
// THE CROSSING CHOICE. r(nu) = p/(1+e cos nu) = soi_r has two solutions per revolution,
// ±acos(x). The craft travels toward INCREASING anomaly always (orbit.h's sign
// convention), so "ahead" is the smallest positive delta over both candidates, wrapped
// into one revolution for a closed conic and taken literally for an open one, where
// each crossing happens at most once. A crossing behind an open orbit's asymptote does
// not exist and is not reported.
void trajMarkers(const Orbit *o, double nu_now, double soi_r, TrajMarkers *out);
