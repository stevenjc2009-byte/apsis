// APSIS — world-space vector, double precision (Phase 2.1).
//
// This is the OUTER half of the precision split, and the split is the one decision
// in PLAN.md marked "built in Phase 2 and never revisited — retrofitting it later is
// a rewrite". Read that before changing anything here.
//
// Why double out here:
//   The system runs to Mars at 1:20 scale, so world coordinates reach ~1.2e10 m.
//   A float32 has a 24-bit mantissa, about 1.19e-7 relative resolution, so at 1.2e10
//   its spacing between representable values is ~1.4 KILOMETRES. A craft stored in
//   float out there does not drift, it teleports. Double gives ~2.2e-16 relative,
//   which is ~2.6 microns at the same distance.
//
// Why NOT double everywhere:
//   ARM11 has VFPv2 — 16 double registers, no NEON, and doubles at reduced
//   throughput. Running the per-frame rigid-body solver in double would spend the
//   whole frame budget on precision that only matters at interplanetary range.
//
// So: double for world positions and orbital elements, which are updated rarely and
// analytically; float for local physics around a floating origin (see origin.h).
// The two layers meet ONLY in origin.h, which is the single sanctioned conversion
// point. If a float and a double meet anywhere else, that is a bug — and both
// Makefiles build with -Wdouble-promotion specifically to catch it.

#pragma once

#include <math.h>

typedef struct {
	double x, y;
} wvec2;

static inline wvec2 wv(double x, double y)
{
	wvec2 v = { x, y };
	return v;
}

static inline wvec2 wvAdd(wvec2 a, wvec2 b)  { return wv(a.x + b.x, a.y + b.y); }
static inline wvec2 wvSub(wvec2 a, wvec2 b)  { return wv(a.x - b.x, a.y - b.y); }
static inline wvec2 wvNeg(wvec2 a)           { return wv(-a.x, -a.y); }
static inline wvec2 wvScale(wvec2 a, double s) { return wv(a.x * s, a.y * s); }

static inline double wvDot(wvec2 a, wvec2 b) { return a.x * b.x + a.y * b.y; }

// The 2D "cross product" — the z component of the 3D cross of two vectors in the
// xy plane. Orbital code needs it constantly: it is the specific angular momentum
// of a state vector, and its sign is the direction of travel around the primary.
static inline double wvCross(wvec2 a, wvec2 b) { return a.x * b.y - a.y * b.x; }

static inline double wvLen2(wvec2 a) { return a.x * a.x + a.y * a.y; }
static inline double wvLen(wvec2 a)  { return sqrt(wvLen2(a)); }

// Returns the zero vector for a zero-length input rather than NaN. Orbital code
// legitimately hits a zero vector (a perfectly radial trajectory has zero angular
// momentum, and the eccentricity vector of a perfect circle is zero), and a NaN
// there propagates silently into a drawn trajectory that simply vanishes.
static inline wvec2 wvNorm(wvec2 a)
{
	const double l2 = wvLen2(a);
	if (l2 <= 0.0)
		return wv(0.0, 0.0);
	return wvScale(a, 1.0 / sqrt(l2));
}

// Rotate by an angle in radians, counter-clockwise.
static inline wvec2 wvRot(wvec2 a, double rad)
{
	const double c = cos(rad), s = sin(rad);
	return wv(a.x * c - a.y * s, a.x * s + a.y * c);
}

static inline double wvAngle(wvec2 a) { return atan2(a.y, a.x); }

static inline double wvDist(wvec2 a, wvec2 b) { return wvLen(wvSub(a, b)); }
