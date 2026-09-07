#include "gfx/partdraw.h"

#include "gfx/atlas.h"
#include "sim/viewport.h"

int partDrawBuild(const PartSprite *parts, int count,
                  wvec2 origin, float rot,
                  const Camera *cam, int screen_w, int screen_h,
                  Vertex *out, int max)
{
	// The craft's offset from the camera, taken in DOUBLE and narrowed once. This is the
	// floating origin (2.1) doing its job: the subtraction happens at planet scale where
	// double is required, and everything downstream is a small local number where float
	// is both sufficient and faster on VFPv2.
	const wvec2 d     = wvSub(origin, cam->pos);
	const vec2  local = v2((float)d.x, (float)d.y);

	const float ox = (float)screen_w * 0.5f;
	const float oy = (float)screen_h * 0.5f;

	int used = 0;

	for (int i = 0; i < count; i++) {
		if (used + 6 > max)
			break;   // stop on a whole part — see the header

		const PartSprite *p = &parts[i];

		float w_m, h_m;
		atlasSpriteSize(p->sprite, &w_m, &h_m);

		float u0, v0, u1, v1;
		atlasSpriteUV(p->sprite, &u0, &v0, &u1, &v1);

		// P18. THE FLIP, done in TEXTURE space rather than in geometry.
		//
		// Mirroring the quad instead — negating ax — would reverse the triangles' winding,
		// and the pipeline culls back faces (gfx/screen.c), so a flipped part would simply
		// stop being drawn. Swapping the two u's mirrors the picture about the quad's own
		// local Y axis and leaves the six vertices in exactly the order and the winding they
		// had, which is why this is one swap and not a special case further down.
		//
		// The axis is the sprite's centre line, which is the axis sim/part.c's
		// partHullPoint mirrors the collision hull about. That agreement is the point: a
		// flipped fin has to CATCH the air on the side it is drawn on.
		if (p->flip) {
			const float t = u0;
			u0            = u1;
			u1            = t;
		}

		// The part's centre, on screen. cameraProject takes planet-frame metres from the
		// camera, which is exactly `local` plus the part's offset rotated into the
		// craft's orientation.
		const vec2 centre_m = v2Add(local, v2Rot(p->offset, rot));
		const vec2 c        = cameraProject(cam, centre_m);

		// The quad's own axes, built in the PLANET frame and then projected — not built
		// in pixels from the same angle.
		//
		// That distinction is the whole of a bug caught on screen at 4.2: the camera is
		// always upright, so cameraProject already carries a rotation of its own (the
		// camera's longitude), and a quad whose axes were rotated only by the craft's
		// angle came out ninety degrees over — a 2 x 4 m tank drawn as a 4 x 2 m one.
		// Reasoning about the composed angle would have worked and would have had to be
		// re-derived every time either frame changed.
		//
		// cameraProject is linear with no translation (see camera.c), so projecting a
		// DIRECTION is exactly projecting the point it points at. Two extra projections
		// per part buys immunity to that whole class of mistake, and the metres-to-pixels
		// divide comes along inside them — nothing here needs to know the zoom either.
		//
		// Half-extents are the sprite's physical size, which the host suite has already
		// asserted equals the collision hull's, so the art and the physics cannot be
		// describing different objects. Nothing here needs the atlas's texel scale.
		const float a  = rot + p->rot;
		const vec2  ax = cameraProject(cam, v2Scale(v2Rot(v2(1.0f, 0.0f), a), w_m * 0.5f));
		const vec2  ay = cameraProject(cam, v2Scale(v2Rot(v2(0.0f, 1.0f), a), h_m * 0.5f));

		// The off-screen reject (C1), and the reason it sits HERE rather than at the top of
		// the loop: it is a test in pixels, so it needs the projection, and the projected
		// half-axes it needs are the two lines above — computed for the quad anyway. The
		// work this skips is the eight corner adds, the colour pack and the six 20-byte
		// vertex writes, which is the bulk of a part that nobody can see.
		//
		// The same predicate the plume path uses (sim/viewport.h). One copy, deliberately:
		// two would drift and a rocket's flame would cull a frame before or after the
		// rocket it belongs to.
		if (!viewportAccepts(c, viewportRadius(ax, ay), screen_w, screen_h))
			continue;

		// Corners, then screen space. +ay is UP in camera pixels, and atlasSpriteUV
		// follows atlasCellUV's measured V convention where the TOP edge takes the
		// SMALLER v — so the +ay corners take v1.
		const float blx = ox + c.x - ax.x - ay.x, bly = oy + c.y - ax.y - ay.y;
		const float brx = ox + c.x + ax.x - ay.x, bry = oy + c.y + ax.y - ay.y;
		const float trx = ox + c.x + ax.x + ay.x, try_ = oy + c.y + ax.y + ay.y;
		const float tlx = ox + c.x - ax.x + ay.x, tly = oy + c.y - ax.y + ay.y;

		const u32 col = vertexPackRGBA(p->r, p->g, p->b, p->a);

		Vertex *o = &out[used];
		o[0] = (Vertex){ blx, bly, u0, v0, col };
		o[1] = (Vertex){ brx, bry, u1, v0, col };
		o[2] = (Vertex){ trx, try_, u1, v1, col };
		o[3] = (Vertex){ blx, bly, u0, v0, col };
		o[4] = (Vertex){ trx, try_, u1, v1, col };
		o[5] = (Vertex){ tlx, tly, u0, v1, col };
		used += 6;
	}

	return used;
}
