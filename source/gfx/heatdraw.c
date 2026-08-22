#include "gfx/heatdraw.h"

#include "gfx/atlas.h"
#include "sim/heating.h"   // PLASMA (P9): stack offsets and alphas are the heat model's numbers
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

// -- PLASMA (P9). The shock stack behind the fireball. See heatdraw.h. --------------

int plasmaDrawBuild(float glow, float radius, vec2 vel_dir,
                    wvec2 origin,
                    const Camera *cam, int screen_w, int screen_h,
                    Vertex *out, int max)
{
	// The cheap rejects first, exactly the ones heatDrawBuild applies, because the two
	// builders describe one flow field: if the fireball is not drawn the stack is not
	// either, and for the same reasons in the same order.
	if (!(glow > 0.0f))
		return 0;
	if (!(radius > 0.0f))
		return 0;

	// Not normalised by the caller — see heatdraw.h. A craft with no motion through the
	// air has no shock to stack.
	const float vlen = v2Len(vel_dir);
	if (!(vlen > 0.0f))
		return 0;
	const vec2 fwd = v2Scale(vel_dir, 1.0f / vlen);

	if (glow > 1.0f)
		glow = 1.0f;

	// Same floating origin as every other builder: the subtraction happens in double at
	// planet scale and is narrowed exactly once.
	const wvec2 d     = wvSub(origin, cam->pos);
	const vec2  local = v2((float)d.x, (float)d.y);

	const float ox = (float)screen_w * 0.5f;
	const float oy = (float)screen_h * 0.5f;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_PLUME, &u0, &v0, &u1, &v1);

	// The quads share ONE half-size, taken from the same ramp the fireball grows with, so
	// quad 0 lands exactly on the fireball instead of inside or outside it. No taper —
	// heatdraw.h explains why not.
	const float half = radius * (HEATDRAW_SIZE_MIN
	                             + glow * (HEATDRAW_SIZE_MAX - HEATDRAW_SIZE_MIN));

	// The quad's own axes, projected once for the whole stack — every quad is the same
	// size and shares the flow direction, so one projection pair serves them all.
	// Projected rather than derived from the zoom for the reason plumedraw.c spells out:
	// cameraProject already carries the camera's rotation.
	const vec2 side = v2(-fwd.y, fwd.x);
	const vec2 ax   = cameraProject(cam, v2Scale(side, half));
	const vec2 ay   = cameraProject(cam, v2Scale(fwd,  half));

	// ONE cull for the whole stack, sized off the leading quad's centre grown by the
	// furthest-back quad's extent. KNOWN AND ACCEPTED: a stack whose leading edge is just
	// inside the test but whose tail is over the horizon still emits its tail — six
	// vertices of sheath at worst, against running three projections and three tests to
	// save them. The fireball's own cull above already accepted the hard part.
	const vec2 nose_m = v2Add(local, v2Scale(fwd, radius * HEATDRAW_LEAD));
	const vec2 extent = cameraProject(cam, v2Scale(
		fwd, half + HEAT_PLASMA_STEP * (float)(HEAT_PLASMA_QUADS - 1) * radius));
	const vec2 c0 = cameraProject(cam, nose_m);

	if (!viewportAccepts(c0, viewportRadius(ax, extent), screen_w, screen_h))
		return 0;

	int used = 0;
	for (int k = 0; k < HEAT_PLASMA_QUADS; k++) {
		if (used + 6 > max)
			break;   // stop on a whole quad, never on three vertices

		// Centre: the shared nose anchor plus sim/heating.h's offset back along the
		// flow. The offsets are metres here and become pixels only through the one
		// projection below.
		const vec2 ck = cameraProject(cam, v2Add(nose_m, heatingPlasmaOffset(fwd, radius, k)));

		const float blx = ox + ck.x - ax.x - ay.x, bly = oy + ck.y - ax.y - ay.y;
		const float brx = ox + ck.x + ax.x - ay.x, bry = oy + ck.y + ax.y - ay.y;
		const float trx = ox + ck.x + ax.x + ay.x, try_ = oy + ck.y + ax.y + ay.y;
		const float tlx = ox + ck.x - ax.x + ay.x, tly = oy + ck.y - ax.y + ay.y;

		// White hot at the nose cooling to dull orange at the tail, lerped across the
		// stack; the alpha is sim/heating.h's number, flux-scaled and fading backwards.
		float t = (HEAT_PLASMA_QUADS > 1)
		              ? (float)k / (float)(HEAT_PLASMA_QUADS - 1)
		              : 0.0f;
		const u32 col = vertexPackRGBA(
			PLASMA_NOSE_R + t * (PLASMA_TAIL_R - PLASMA_NOSE_R),
			PLASMA_NOSE_G + t * (PLASMA_TAIL_G - PLASMA_NOSE_G),
			PLASMA_NOSE_B + t * (PLASMA_TAIL_B - PLASMA_NOSE_B),
			heatingPlasmaAlpha(glow, k));

		Vertex *o = &out[used];
		o[0] = (Vertex){ blx, bly, u0, v1, col };
		o[1] = (Vertex){ brx, bry, u1, v1, col };
		o[2] = (Vertex){ trx, try_, u1, v0, col };
		o[3] = (Vertex){ blx, bly, u0, v1, col };
		o[4] = (Vertex){ trx, try_, u1, v0, col };
		o[5] = (Vertex){ tlx, tly, u0, v0, col };
		used += 6;
	}

	return used;
}
