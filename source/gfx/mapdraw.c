#include "gfx/mapdraw.h"

#include <math.h>

#include "gfx/atlas.h"
#include "sim/vec2.h"

// One axis-aligned quad centred on `c`, `half` pixels each way. Returns MAP_VERTS_PER_QUAD,
// or 0 if it would not fit.
static int quad(vec2 c, float half, u32 col, Vertex *out, int max)
{
	if (max < MAP_VERTS_PER_QUAD)
		return 0;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	const float x0 = c.x - half, x1 = c.x + half;
	const float y0 = c.y - half, y1 = c.y + half;

	out[0] = (Vertex){ x0, y1, u0, v0, col };
	out[1] = (Vertex){ x1, y1, u1, v0, col };
	out[2] = (Vertex){ x1, y0, u1, v1, col };
	out[3] = (Vertex){ x0, y1, u0, v0, col };
	out[4] = (Vertex){ x1, y0, u1, v1, col };
	out[5] = (Vertex){ x0, y0, u0, v1, col };
	return MAP_VERTS_PER_QUAD;
}

// Same floating-origin path partdraw.c and trajdraw.c use: subtract at planet scale in
// double, narrow once, then let cameraProject do the rotation and the zoom.
static vec2 project(const Camera *cam, wvec2 p, float ox, float oy)
{
	const wvec2 d = wvSub(p, cam->pos);
	const vec2  c = cameraProject(cam, v2((float)d.x, (float)d.y));
	return v2(ox + c.x, oy + c.y);
}

// A ring as `segs` quads laid end to end around the circle. Straight quads rather than
// trapezoids: at the sag tolerance mapRingSegments enforces, the corner mismatch between
// two neighbouring segments is well under a pixel, and a trapezoid needs the neighbour's
// direction, which doubles the trigonometry for something nobody can see.
static int ring(vec2 c, float r, float half_w, int segs, u32 col, Vertex *out, int max)
{
	int used = 0;
	float px = c.x + r, py = c.y;
	for (int i = 1; i <= segs; i++) {
		const float a  = 2.0f * 3.14159265358979f * (float)i / (float)segs;
		const float qx = c.x + r * cosf(a);
		const float qy = c.y + r * sinf(a);

		if (used + MAP_VERTS_PER_QUAD > max)
			break;

		float dx = qx - px, dy = qy - py;
		const float len = sqrtf(dx * dx + dy * dy);
		const float nx = (len > 1e-4f) ? (-dy / len) * half_w : 0.0f;
		const float ny = (len > 1e-4f) ? ( dx / len) * half_w : 0.0f;

		float u0, v0, u1, v1;
		atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

		out[used + 0] = (Vertex){ px + nx, py + ny, u0, v0, col };
		out[used + 1] = (Vertex){ qx + nx, qy + ny, u1, v0, col };
		out[used + 2] = (Vertex){ qx - nx, qy - ny, u1, v1, col };
		out[used + 3] = (Vertex){ px + nx, py + ny, u0, v0, col };
		out[used + 4] = (Vertex){ qx - nx, qy - ny, u1, v1, col };
		out[used + 5] = (Vertex){ px - nx, py - ny, u0, v1, col };
		used += MAP_VERTS_PER_QUAD;

		px = qx;
		py = qy;
	}
	return used;
}

int mapDrawBuild(const System *sys, double t, int frame_body,
                 const Camera *cam, int screen_w, int screen_h,
                 const MapLodPolicy *pol, const MapStyle *style,
                 Vertex *out, int max, MapDrawStats *stats)
{
	MapDrawStats st = { 0 };
	if (stats) *stats = st;
	if (!sys || !cam || !pol || !style || !out || max < MAP_VERTS_PER_QUAD)
		return 0;

	const float ox = (float)screen_w * 0.5f;
	const float oy = (float)screen_h * 0.5f;
	const float w  = (float)screen_w;
	const float h  = (float)screen_h;

	const u32 dot_col  = vertexPackRGBA(style->dot_r,  style->dot_g,  style->dot_b,  style->dot_a);
	const u32 ring_col = vertexPackRGBA(style->ring_r, style->ring_g, style->ring_b, style->ring_a);

	int used = 0;

	for (int i = 0; i < sys->count; i++) {
		const Body *b = &sys->bodies[i];

		wvec2 r;
		systemRelativeState(sys, i, frame_body, t, &r, NULL);
		const vec2 c = project(cam, r, ox, oy);

		// --- the body itself (C13 / C3) --------------------------------------------
		const double size_px = mapProjectedPx(2.0 * b->radius, cam->mpp);
		// Bodies are pinned: a planet must not vanish because the player zoomed out. That
		// is precisely C3's "promoted to a fixed-size icon if it must stay visible".
		const MapLod lod = mapLod(size_px, pol, true);

		switch (lod) {
		case MAP_LOD_FULL:
			// Left to the terrain system. Nothing emitted here — see the header.
			st.bodies_full++;
			break;
		case MAP_LOD_QUAD:
			st.bodies_quad++;
			if (mapDiscVisible(c, (float)(size_px * 0.5), w, h))
				used += quad(c, (float)(size_px * 0.5), dot_col, &out[used], max - used);
			else
				st.bodies_dot_culled++;
			break;
		case MAP_LOD_DOT:
			st.bodies_dot++;
			if (mapDiscVisible(c, MAP_DOT_PX, w, h))
				used += quad(c, MAP_DOT_PX * 0.5f, dot_col, &out[used], max - used);
			else
				st.bodies_dot_culled++;
			break;
		case MAP_LOD_NONE:
			st.bodies_none++;
			break;
		}

		// --- its sphere of influence -------------------------------------------------
		// The root's SOI is HUGE_VAL, which has no ring to draw and would project to an
		// infinity. Tested as finiteness rather than as `i != sys->root`, because that is
		// the property actually being relied on.
		if (!isfinite(b->soi))
			continue;

		const double ring_px = mapProjectedPx(b->soi, cam->mpp);
		if (!mapRingVisible(c, (float)ring_px, style->ring_half_w, w, h)) {
			st.rings_culled++;
			continue;
		}
		const int segs = mapRingSegments(ring_px, style->ring_tol_px);
		const int n = ring(c, (float)ring_px, style->ring_half_w, segs, ring_col,
		                   &out[used], max - used);
		if (n > 0) {
			st.rings_drawn++;
			st.ring_segs += n / MAP_VERTS_PER_QUAD;
			used += n;
		}
	}

	if (stats) *stats = st;
	return used;
}

int mapDrawCraftProxy(vec2 centre_px, float size_px, MapLod lod,
                      const MapStyle *style, Vertex *out, int max)
{
	if (!style || !out)
		return 0;
	const u32 col = vertexPackRGBA(style->dot_r, style->dot_g, style->dot_b, style->dot_a);

	if (lod == MAP_LOD_QUAD)
		return quad(centre_px, size_px * 0.5f, col, out, max);
	if (lod == MAP_LOD_DOT)
		return quad(centre_px, MAP_DOT_PX * 0.5f, col, out, max);
	return 0;
}
