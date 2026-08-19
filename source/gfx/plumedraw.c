#include "gfx/plumedraw.h"

#include "gfx/atlas.h"
#include "sim/plume.h"
#include "sim/viewport.h"

int plumeDrawBuild(const PlumeSource *src, int count,
                   float throttle, float density_norm,
                   wvec2 origin, float rot,
                   const Camera *cam, int screen_w, int screen_h,
                   Vertex *out, int max)
{
	// The whole craft's throttle, so the cull is decided ONCE for every engine on it
	// rather than per engine inside the loop. At Phase 4 that is one engine and the
	// saving is nothing; at Phase 5's eight-engine first stage it is the difference
	// between one compare and eight.
	if (throttle < PLUME_MIN_THROTTLE)
		return 0;

	// Same floating origin as partdraw.c: the subtraction happens in double at planet
	// scale and is narrowed exactly once.
	const wvec2 d     = wvSub(origin, cam->pos);
	const vec2  local = v2((float)d.x, (float)d.y);

	const float ox = (float)screen_w * 0.5f;
	const float oy = (float)screen_h * 0.5f;

	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_PLUME, &u0, &v0, &u1, &v1);

	int used = 0;

	for (int i = 0; i < count; i++) {
		if (used + 6 > max)
			break;   // stop on a whole quad, never on three vertices

		const PlumeSource *s = &src[i];

		const PlumeShape sh = plumeShape(s->nozzle, throttle, density_norm);
		if (!sh.visible)
			continue;

		const float a = rot + s->rot;

		// Thrust leaves the engine along its local -Y (sim/part.h), so the flame hangs
		// the same way. The centre sits half a length down from the nozzle MINUS
		// PLUME_MOUNT_OVERLAP of it, which slides the quad's top edge up inside the
		// engine — see the constant's note for the detached blob that came of not doing
		// this. The engine draws over the overlap because plumes are built first.
		const vec2 down     = v2Rot(v2(0.0f, -1.0f), a);
		const vec2 centre_m = v2Add(v2Add(local, v2Rot(s->mount, rot)),
		                            v2Scale(down, sh.length * (0.5f - PLUME_MOUNT_OVERLAP)));
		const vec2 c        = cameraProject(cam, centre_m);

		// The off-screen cull (C12). A circumscribed circle round the quad, in PIXELS —
		// which is why it is done after the projection and not before: the same 8 m flame
		// is 160 px at the landed zoom and a fifth of a pixel from orbit, and only one of
		// those two is worth six vertices.
		//
		// The radius is taken from the projected axes rather than by dividing metres by
		// the zoom, for the reason partdraw.c spells out at length: cameraProject already
		// carries the camera's own rotation, and re-deriving the pixel size from an angle
		// is the bug class that made a 2 x 4 m tank draw as a 4 x 2 m one at 4.2.
		const vec2 ax = cameraProject(cam, v2Scale(v2Rot(v2(1.0f, 0.0f), a), sh.width * 0.5f));
		const vec2 ay = cameraProject(cam, v2Scale(down, sh.length * 0.5f));

		if (!viewportAccepts(c, viewportRadius(ax, ay), screen_w, screen_h))
			continue;

		// Corners. +ay points DOWN the flame here (down is already baked into it), so the
		// v convention is the mirror of partdraw.c's: the corners at the nozzle end take
		// v1 and the tip takes v0. The cell is radially symmetric, so this changes
		// nothing visible — it is written the right way round so that the day the cell
		// becomes real art with a hot end and a cold end, it is already correct.
		const float blx = ox + c.x - ax.x - ay.x, bly = oy + c.y - ax.y - ay.y;
		const float brx = ox + c.x + ax.x - ay.x, bry = oy + c.y + ax.y - ay.y;
		const float trx = ox + c.x + ax.x + ay.x, try_ = oy + c.y + ax.y + ay.y;
		const float tlx = ox + c.x - ax.x + ay.x, tly = oy + c.y - ax.y + ay.y;

		// White, not a tint. The ATLAS_PLUME cell is already painted as the orange-to-
		// yellow ramp (gfx/atlas.c) and the TexEnv is GPU_MODULATE, so anything other
		// than white here would be a second opinion about the flame's colour. The alpha
		// is the one thing the law varies.
		const u32 col = vertexPackRGBA(1.0f, 1.0f, 1.0f, sh.alpha);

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
