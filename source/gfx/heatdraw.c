#include "gfx/heatdraw.h"

#include "gfx/atlas.h"
#include "sim/viewport.h"

int heatDrawBuild(float glow, float radius, vec2 vel_dir,
                  wvec2 origin,
                  const Camera *cam, int screen_w, int screen_h,
                  Vertex *out, int max)
{
	// The cheap rejects first, in the order that costs least. `glow` is one compare and
	// throws away every ascent and every coast; the rest only run for a craft that really
	// is hot enough to see.
	if (!(glow > 0.0f))
		return 0;
	if (!(radius > 0.0f))
		return 0;
	if (max < 6)
		return 0;   // stop on a whole quad, never on three vertices

	// The direction of travel. Not normalised by the caller, because the caller has the
	// velocity and normalising it there would mean every call site repeating the
	// zero-length test below. A craft with no motion through the air has no bow shock.
	const float vlen = v2Len(vel_dir);
	if (!(vlen > 0.0f))
		return 0;
	const vec2 fwd = v2Scale(vel_dir, 1.0f / vlen);

	if (glow > 1.0f)
		glow = 1.0f;

	// Same floating origin as partdraw.c and plumedraw.c: the subtraction happens in
	// double at planet scale and is narrowed exactly once.
	const wvec2 d     = wvSub(origin, cam->pos);
	const vec2  local = v2((float)d.x, (float)d.y);

	const float ox = (float)screen_w * 0.5f;
	const float oy = (float)screen_h * 0.5f;

	// The quad grows with temperature (see HEATDRAW_SIZE_MIN/MAX). Half-sizes, because
	// that is what the corner arithmetic below wants.
	const float half = radius * (HEATDRAW_SIZE_MIN
	                             + glow * (HEATDRAW_SIZE_MAX - HEATDRAW_SIZE_MIN));

	// Centre: ahead of the body's origin along the flow. Note this leans on `fwd` and not
	// on the craft's rotation at all — heatdraw.h says why at length.
	const vec2 centre_m = v2Add(local, v2Scale(fwd, radius * HEATDRAW_LEAD));
	const vec2 c        = cameraProject(cam, centre_m);

	// The quad's own axes: +ay along the flow, ax across it. Projected rather than
	// derived from the zoom, for the reason plumedraw.c spells out — cameraProject
	// already carries the camera's rotation, and re-deriving a pixel size from an angle
	// is the bug class that drew a 2 x 4 m tank as a 4 x 2 m one at 4.2.
	const vec2 side = v2(-fwd.y, fwd.x);
	const vec2 ax   = cameraProject(cam, v2Scale(side, half));
	const vec2 ay   = cameraProject(cam, v2Scale(fwd,  half));

	// The off-screen cull (C12), in PIXELS and therefore after the projection. The same
	// 20 m fireball is hundreds of pixels on a low pass and a fraction of one from orbit,
	// and only one of those is worth six vertices.
	if (!viewportAccepts(c, viewportRadius(ax, ay), screen_w, screen_h))
		return 0;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_PLUME, &u0, &v0, &u1, &v1);

	const float blx = ox + c.x - ax.x - ay.x, bly = oy + c.y - ax.y - ay.y;
	const float brx = ox + c.x + ax.x - ay.x, bry = oy + c.y + ax.y - ay.y;
	const float trx = ox + c.x + ax.x + ay.x, try_ = oy + c.y + ax.y + ay.y;
	const float tlx = ox + c.x - ax.x + ay.x, tly = oy + c.y - ax.y + ay.y;

	// Red hot -> white hot. The cell is already the orange-to-yellow ramp and the TexEnv
	// is GPU_MODULATE, so a tint of white is the cell's own colour and the cool tint pulls
	// it down into the reds. Alpha rises from zero so the layer fades in rather than pops.
	const u32 col = vertexPackRGBA(
		HEATDRAW_COOL_R + glow * (1.0f - HEATDRAW_COOL_R),
		HEATDRAW_COOL_G + glow * (1.0f - HEATDRAW_COOL_G),
		HEATDRAW_COOL_B + glow * (1.0f - HEATDRAW_COOL_B),
		HEATDRAW_ALPHA * glow);

	out[0] = (Vertex){ blx, bly, u0, v1, col };
	out[1] = (Vertex){ brx, bry, u1, v1, col };
	out[2] = (Vertex){ trx, try_, u1, v0, col };
	out[3] = (Vertex){ blx, bly, u0, v1, col };
	out[4] = (Vertex){ trx, try_, u1, v0, col };
	out[5] = (Vertex){ tlx, tly, u0, v0, col };
	return 6;
}
