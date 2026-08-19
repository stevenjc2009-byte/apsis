#include "gfx/trajdraw.h"

#include <math.h>

#include "gfx/atlas.h"
#include "sim/trajectory.h"
#include "sim/vec2.h"

// Project one world point to absolute screen pixels (origin bottom left), through the
// same floating-origin path partdraw.c uses: subtract at planet scale in double, narrow
// once, then let cameraProject do the rotation and the zoom.
static vec2 project(const Camera *cam, wvec2 p, float ox, float oy)
{
	const wvec2 d = wvSub(p, cam->pos);
	const vec2  c = cameraProject(cam, v2((float)d.x, (float)d.y));
	return v2(ox + c.x, oy + c.y);
}

int trajDrawBuild(const wvec2 *pts, int count, const Camera *cam,
                  int screen_w, int screen_h, const TrajStyle *style,
                  Vertex *out, int max, int *emitted, int *culled)
{
	if (emitted) *emitted = 0;
	if (culled)  *culled  = 0;
	if (!pts || !cam || !style || !out || count < 2 || max < TRAJ_VERTS_PER_SEG)
		return 0;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	const float ox = (float)screen_w * 0.5f;
	const float oy = (float)screen_h * 0.5f;
	const float w  = (float)screen_w;
	const float h  = (float)screen_h;
	const float hw = style->half_w;

	int used = 0, kept = 0, dropped = 0;

	vec2  prev  = project(cam, pts[0], ox, oy);
	float prevA = style->a_head;

	for (int i = 1; i < count; i++) {
		const vec2 cur = project(cam, pts[i], ox, oy);
		// Fade along the SAMPLE index, not along arc length. The samples are already
		// bunched near the craft, so index is where the player's attention is; fading by
		// distance would make the dense end almost one flat colour.
		const float t    = (float)i / (float)(count - 1);
		const float curA = style->a_head + (style->a_tail - style->a_head) * t;

		if (!trajSegmentVisible(prev, cur, hw, w, h)) {
			dropped++;
			prev  = cur;
			prevA = curA;
			continue;
		}
		if (used + TRAJ_VERTS_PER_SEG > max)
			break;

		// The quad. The perpendicular is the segment direction rotated 90 degrees and
		// scaled to half the line width — computed in PIXELS, because a line's width is a
		// screen property: a trajectory 3 px wide stays 3 px wide at every zoom, which is
		// the whole reason it stays readable when the orbit is 300 km across.
		float dx = cur.x - prev.x, dy = cur.y - prev.y;
		const float len = sqrtf(dx * dx + dy * dy);
		// A degenerate segment gets a zero normal rather than a NaN one. It still emits,
		// as a zero-area quad the rasteriser drops: skipping it here would need a second
		// exit path through the counters for something that costs nothing.
		const float nx = (len > 1e-4f) ? (-dy / len) * hw : 0.0f;
		const float ny = (len > 1e-4f) ? ( dx / len) * hw : 0.0f;

		const u32 c0 = vertexPackRGBA(style->r, style->g, style->b, prevA);
		const u32 c1 = vertexPackRGBA(style->r, style->g, style->b, curA);

		out[used + 0] = (Vertex){ prev.x + nx, prev.y + ny, u0, v0, c0 };
		out[used + 1] = (Vertex){ cur.x  + nx, cur.y  + ny, u1, v0, c1 };
		out[used + 2] = (Vertex){ cur.x  - nx, cur.y  - ny, u1, v1, c1 };

		out[used + 3] = (Vertex){ prev.x + nx, prev.y + ny, u0, v0, c0 };
		out[used + 4] = (Vertex){ cur.x  - nx, cur.y  - ny, u1, v1, c1 };
		out[used + 5] = (Vertex){ prev.x - nx, prev.y - ny, u0, v1, c0 };

		used += TRAJ_VERTS_PER_SEG;
		kept++;

		prev  = cur;
		prevA = curA;
	}

	if (emitted) *emitted = kept;
	if (culled)  *culled  = dropped;
	return used;
}
