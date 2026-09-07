#include "sim/terrain_view.h"

#include <math.h>
#include <stddef.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TWO_PI 6.28318530717958647693

// Half the screen's diagonal, in metres. The visibility test uses the screen's bounding
// CIRCLE rather than its rectangle: a circle test is one acos instead of four edge
// clips, and over-estimating the visible arc by the corner slack costs a handful of
// vertices that the per-vertex rejects below mostly take back anyway.
static inline double halfDiagonal(const TerrainView *v)
{
	const double hw = 0.5 * (double)v->screen_w * v->mpp;
	const double hh = 0.5 * (double)v->screen_h * v->mpp;
	return sqrt(hw * hw + hh * hh);
}

// Half-angle of the arc at radius `r` that falls inside the screen's bounding circle.
// Law of cosines on the triangle (planet centre, camera, surface point):
//     |P - C|^2 = r^2 + rc^2 - 2*r*rc*cos(dtheta)
// Setting |P - C| = screen radius and solving for cos(dtheta).
static double screenHalfAngle(double r, double rc, double screen_r)
{
	if (r <= 0.0 || rc <= 0.0)
		return M_PI;

	const double k = (r * r + rc * rc - screen_r * screen_r) / (2.0 * r * rc);
	if (k <= -1.0) return M_PI;   // the whole ring is inside the screen circle
	if (k >=  1.0) return 0.0;    // none of it is
	return acos(k);
}

void terrainViewInit(TerrainView *v, wvec2 camera, double mpp, int screen_w, int screen_h)
{
	v->camera       = camera;
	v->mpp          = mpp;
	v->screen_w     = screen_w;
	v->screen_h     = screen_h;
	v->cull_horizon = false;   // see the header — a 2D orthographic view has no occlusion
}

int terrainViewLevel(const TerrainCache *c, const TerrainView *v)
{
	// Angular spacing between samples at level 0, converted to pixels at this zoom.
	// Spacing doubles per level, so the level we want is one log2.
	const double span0    = TWO_PI / (double)terrainChunksAtLevel(c, 0);
	const double step0    = span0 / (double)(TCHUNK_SAMPLES - 1);
	const double metres0  = step0 * c->terrain->radius;
	const double pixels0  = metres0 / v->mpp;

	// P24 added isfinite to a guard that already meant to catch this. `mpp` of exactly +0.0
	// makes this division +Infinity, which is not <= 0.0, so it passed — and then
	// log2(TARGET_PX / +Inf) is log2(0) = -Infinity, floor of that is -Infinity, and casting
	// it to int below is undefined behaviour. A NEGATIVE zero was already caught, because
	// metres0 / -0.0 is -Inf; positive zero was the one hole.
	if (!(pixels0 > 0.0) || !isfinite(pixels0))
		return 0;

	// Round rather than floor: floor always lands on the finer side, which doubles the
	// vertex count over the whole zoom range for at most one pixel of extra fidelity.
	const int level = (int)floor(log2(TERRAIN_TARGET_PX / pixels0) + 0.5);

	if (level < 0) return 0;
	if (level > c->max_level) return c->max_level;
	return level;
}

int terrainBuildStrip(TerrainCache *c, const TerrainView *v,
                      TerrainStripPoint *out, int max_out, TerrainStripInfo *info)
{
	TerrainStripInfo local;
	if (!info)
		info = &local;

	info->visible             = false;
	info->level               = 0;
	info->arc0                = 0.0;
	info->arc1                = 0.0;
	info->horizon_half_angle  = 0.0;
	info->points              = 0;
	info->vertices            = 0;
	info->considered          = 0;
	info->rejected_backface   = 0;
	info->rejected_degenerate = 0;
	info->chunks_used         = 0;
	info->truncated           = 0;

	const Terrain *t  = c->terrain;
	const double   rc = wvLen(v->camera);
	if (rc <= 0.0)
		return 0;   // camera exactly at the planet centre: no meaningful outward view

	const double theta_c = wvAngle(v->camera);
	const double screen_r = halfDiagonal(v);

	// --- C5, horizon cull -------------------------------------------------------
	// Conservative on purpose: the SMALLEST radius the terrain can reach gives the
	// LARGEST horizon angle, so this can only ever keep ground that turns out to be
	// hidden — never hide ground that turns out to be visible.
	const double r_min = t->radius + (double)terrainMinHeight(t);
	const double r_max = t->radius + (double)terrainMaxHeight(t);

	double horizon = HUGE_VAL;
	if (rc > r_min)
		horizon = acos(r_min / rc);
	info->horizon_half_angle = horizon;

	// --- screen bound -----------------------------------------------------------
	// The half-angle has to be the WIDEST any radius in the height envelope subtends,
	// and that maximum is NOT at either end of the envelope. Differentiating the law of
	// cosines shows the subtended angle peaks at r* = sqrt(rc^2 - screen_r^2), clamped
	// into the envelope; the endpoints are only the answer when r* falls outside it.
	//
	// Testing the endpoints alone was the first version and it is badly wrong close to
	// the ground: standing on the surface, the ring at r_min is 8 km BELOW the camera
	// and misses a 58 m screen circle entirely, so both endpoints returned zero and the
	// planet vanished. Measured: the landed, hover, high-orbit and far viewpoints all
	// came back with 0 vertices and a 0.0000 rad arc.
	double r_star = rc * rc - screen_r * screen_r;
	r_star = (r_star > 0.0) ? sqrt(r_star) : 0.0;
	if (r_star < r_min) r_star = r_min;
	if (r_star > r_max) r_star = r_max;

	double half = screenHalfAngle(r_min, rc, screen_r);
	const double half_hi = screenHalfAngle(r_max, rc, screen_r);
	const double half_st = screenHalfAngle(r_star, rc, screen_r);
	if (half_hi > half) half = half_hi;
	if (half_st > half) half = half_st;

	if (v->cull_horizon && half > horizon)
		half = horizon;

	if (half <= 0.0)
		return 0;
	if (half > M_PI)
		half = M_PI;

	// --- C6, angular LOD --------------------------------------------------------
	const int    level = terrainViewLevel(c, v);
	const int    n     = terrainChunksAtLevel(c, level);
	const double span  = TWO_PI / (double)n;
	const double step  = span / (double)(TCHUNK_SAMPLES - 1);

	info->level = level;
	info->arc0  = theta_c - half;
	info->arc1  = theta_c + half;

	// --- walk the arc, chunk by chunk -------------------------------------------
	const int i0 = (int)floor(info->arc0 / span);
	const int i1 = (int)floor(info->arc1 / span);

	// The skirt reaches two screen-diagonals below the surface, which guarantees it
	// clears the bottom of the screen from any camera orientation.
	const double skirt_drop = screen_r * 2.0;

	// Squared, so the degenerate test is a comparison with no square root in the loop.
	const double min_step   = TERRAIN_MIN_STEP_PX * v->mpp;
	const double min_step2  = min_step * min_step;

	bool   have_prev = false;
	double prev_x = 0.0, prev_y = 0.0;

	for (int ci = i0; ci <= i1; ci++) {
		const TerrainChunk *chunk = terrainCacheGet(c, level, ci);
		info->chunks_used++;

		// Chunks share their boundary sample with the next chunk, so every chunk after
		// the first skips its own first sample. Emitting it would put two vertices at
		// the same place and produce a zero-area triangle at every chunk seam.
		const int s0 = (ci == i0) ? 0 : 1;

		for (int s = s0; s < TCHUNK_SAMPLES; s++) {
			const double theta = span * (double)ci + step * (double)s;

			// The arc bounds are not chunk-aligned, so the first and last chunks are
			// partly outside them.
			if (theta < info->arc0 || theta > info->arc1)
				continue;

			info->considered++;

			const double r = t->radius + (double)chunk->heights[s];

			const double cs = cos(theta);
			const double sn = sin(theta);

			// --- C8, backface reject ---
			// Exact form of the horizon test, using this vertex's real height instead
			// of the envelope: the surface faces the camera when its outward normal
			// points back towards it.
			//   dot(P - C, u(theta)) < 0   <=>   r < dot(C, u(theta))
			//
			// Gated by the same flag as C5 because it rests on the same assumption —
			// that ground facing away is hidden — which holds in 3D and does not hold
			// in a 2D orthographic view. C5 is the cheap conservative form of this test
			// and this is the exact one; turning one off and leaving the other on would
			// be incoherent.
			if (v->cull_horizon) {
				const double facing = v->camera.x * cs + v->camera.y * sn;
				if (r >= facing) {
					info->rejected_backface++;
					continue;
				}
			}

			const double sx = r * cs - v->camera.x;
			const double sy = r * sn - v->camera.y;

			// --- C8, degenerate reject ---
			if (have_prev) {
				const double dx = sx - prev_x;
				const double dy = sy - prev_y;
				if (dx * dx + dy * dy < min_step2) {
					info->rejected_degenerate++;
					continue;
				}
			}

			if (info->points >= max_out) {
				info->truncated++;
				continue;
			}

			double ir = r - skirt_drop;
			if (ir < 0.0)
				ir = 0.0;

			TerrainStripPoint *p = &out[info->points++];
			p->surface = v2((float)sx, (float)sy);
			p->inner   = v2((float)(ir * cs - v->camera.x),
			                (float)(ir * sn - v->camera.y));

			prev_x = sx;
			prev_y = sy;
			have_prev = true;
		}
	}

	info->vertices = info->points * 2;
	info->visible  = info->points >= 2;   // one rung cannot make a triangle

	return info->points;
}
