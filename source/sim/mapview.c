#include "mapview.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

double mapProjectedPx(double size_m, double mpp)
{
	if (!(mpp > 0.0) || !isfinite(mpp) || !isfinite(size_m))
		return 0.0;
	const double px = size_m / mpp;
	return (px > 0.0) ? px : 0.0;
}

MapLod mapLod(double size_px, const MapLodPolicy *p, bool pinned)
{
	if (!p)
		return MAP_LOD_FULL;
	// NaN in, nothing out. Written as a positive test rather than `if (isnan(...))` so that
	// a negative size — which no caller should produce, but mapProjectedPx clamps anyway —
	// takes the same path.
	if (!(size_px >= 0.0))
		return pinned ? MAP_LOD_DOT : MAP_LOD_NONE;

	if (size_px >= p->quad_px)   return MAP_LOD_FULL;
	if (size_px >= p->dot_px)    return MAP_LOD_QUAD;
	if (size_px >= p->reject_px) return MAP_LOD_DOT;
	return pinned ? MAP_LOD_DOT : MAP_LOD_NONE;
}

// Squared distance from `c` to the nearest point of the rectangle [0,w] x [0,h]. Zero when
// the centre is inside it.
static float nearSq(vec2 c, float w, float h)
{
	const float dx = (c.x < 0.0f) ? -c.x : ((c.x > w) ? c.x - w : 0.0f);
	const float dy = (c.y < 0.0f) ? -c.y : ((c.y > h) ? c.y - h : 0.0f);
	return dx * dx + dy * dy;
}

// Squared distance from `c` to the FARTHEST point of the rectangle, which is always a
// corner: take the larger of the two distances on each axis independently.
static float farSq(vec2 c, float w, float h)
{
	const float dx = (c.x - 0.0f > w - c.x) ? c.x : w - c.x;
	const float dy = (c.y - 0.0f > h - c.y) ? c.y : h - c.y;
	return dx * dx + dy * dy;
}

bool mapDiscVisible(vec2 c, float r_px, float w, float h)
{
	if (!(r_px >= 0.0f))
		return false;
	return nearSq(c, w, h) <= r_px * r_px;
}

bool mapRingVisible(vec2 c, float r_px, float half_w, float w, float h)
{
	if (!(r_px >= 0.0f) || !(half_w >= 0.0f))
		return false;
	const float outer = r_px + half_w;
	const float inner = r_px - half_w;

	// Wholly outside the outer circle: the nearest bit of screen is still beyond the ring.
	if (nearSq(c, w, h) > outer * outer)
		return false;
	// Wholly inside the inner circle: the farthest corner of the screen has not reached the
	// ring. This is the case that matters — the primary's SOI at surface zoom.
	if (inner > 0.0f && farSq(c, w, h) < inner * inner)
		return false;
	return true;
}

int mapRingSegments(double r_px, double tol_px)
{
	if (!(r_px > 0.0) || !isfinite(r_px) || !(tol_px > 0.0) || !isfinite(tol_px))
		return MAP_RING_MIN_SEG;
	// Sagitta of a chord subtending angle `a` on radius r is r*(1 - cos(a/2)). Solving for
	// a and dividing 2*PI by it gives the segment count.
	const double ratio = 1.0 - tol_px / r_px;
	if (ratio <= -1.0)
		return MAP_RING_MIN_SEG;   // tolerance is more than the diameter: any polygon will do
	const double a = 2.0 * acos(ratio);
	if (!(a > 0.0) || !isfinite(a))
		return MAP_RING_MAX_SEG;
	const double n = ceil(2.0 * M_PI / a);
	if (n < MAP_RING_MIN_SEG) return MAP_RING_MIN_SEG;
	if (n > MAP_RING_MAX_SEG) return MAP_RING_MAX_SEG;
	return (int)n;
}
