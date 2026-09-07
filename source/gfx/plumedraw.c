#include "gfx/plumedraw.h"

#include "gfx/atlas.h"
#include "sim/plume.h"
#include "sim/viewport.h"

// One flame quad, hung off a nozzle. Everything that was written out inline in the 4.6
// single-quad version lives here now, for the reason gfx/uidraw.c's own quad() exists:
// P20's flame is up to four quads per engine, and corner arithmetic written four times is
// how one of the four ends up wound the other way round.
//
// `along_m` is how far DOWN the thrust axis (local -Y, see sim/part.h) the quad's CENTRE
// sits from `base_m`. `cell` picks the atlas cell and `r/g/b` tint it — the TexEnv is
// GPU_MODULATE, so this can only ever darken what the cell already carries. See the long
// note in sim/plume.h about why the core and the diamonds sample ATLAS_STAR and not
// ATLAS_PLUME.
//
// Returns 6, or 0 if it did not fit in `max` or the shape was degenerate. Does NOT cull:
// the caller has already culled the flare that this quad lives inside.
static int flameQuad(vec2 base_m, float angle, float along_m,
                     float width_m, float length_m, float alpha,
                     int cell, float r, float g, float b,
                     const Camera *cam, float ox, float oy,
                     Vertex *out, int max)
{
	// P24, wave 7 — `!(v > 0.0f)` catches NaN, `v <= 0.0f` does not: every comparison
	// against NaN is false, so the old spelling let a NaN length_m/width_m/alpha sail
	// straight through both this guard and the caller's own culls. sim/plume.c:5-9
	// names this exact spot as the last line of defence — plumeFlameShape multiplies
	// f.outer.length and f.outer.width by an unclamped flicker factor, so a NaN here is
	// reachable from upstream and would otherwise get projected into vertex positions
	// written straight into the shared VBO, corrupting every other quad in the batch.
	if (max < 6 || !(length_m > 0.0f) || !(width_m > 0.0f) || !(alpha > 0.0f))
		return 0;

	float u0, v0, u1, v1;
	atlasCellUV(cell, &u0, &v0, &u1, &v1);

	const vec2 down = v2Rot(v2(0.0f, -1.0f), angle);
	const vec2 c    = cameraProject(cam, v2Add(base_m, v2Scale(down, along_m)));

	// Taken from the PROJECTED axes rather than by dividing metres by the zoom, for the
	// reason gfx/partdraw.c spells out at length: cameraProject already carries the
	// camera's own rotation, and re-deriving a pixel size from an angle is the bug class
	// that drew a 2 x 4 m tank as a 4 x 2 m one at 4.2.
	const vec2 ax = cameraProject(cam, v2Scale(v2Rot(v2(1.0f, 0.0f), angle), width_m * 0.5f));
	const vec2 ay = cameraProject(cam, v2Scale(down, length_m * 0.5f));

	// +ay points DOWN the flame (down is baked into it), so the v convention is the mirror
	// of partdraw.c's: the corners at the nozzle end take v1 and the tip takes v0. Both
	// cells used here are radially symmetric, so this changes nothing visible — it is
	// written the right way round so that the day either becomes real art with a hot end
	// and a cold end, it is already correct.
	const float blx = ox + c.x - ax.x - ay.x, bly = oy + c.y - ax.y - ay.y;
	const float brx = ox + c.x + ax.x - ay.x, bry = oy + c.y + ax.y - ay.y;
	const float trx = ox + c.x + ax.x + ay.x, try_ = oy + c.y + ax.y + ay.y;
	const float tlx = ox + c.x - ax.x + ay.x, tly = oy + c.y - ax.y + ay.y;

	const u32 col = vertexPackRGBA(r, g, b, alpha);

	out[0] = (Vertex){ blx, bly, u0, v1, col };
	out[1] = (Vertex){ brx, bry, u1, v1, col };
	out[2] = (Vertex){ trx, try_, u1, v0, col };
	out[3] = (Vertex){ blx, bly, u0, v1, col };
	out[4] = (Vertex){ trx, try_, u1, v0, col };
	out[5] = (Vertex){ tlx, tly, u0, v0, col };
	return 6;
}

int plumeDrawBuild(const PlumeSource *src, int count,
                   float throttle, float density_norm, float time_s,
                   wvec2 origin, float rot,
                   const Camera *cam, int screen_w, int screen_h,
                   Vertex *out, int max)
{
	// The whole craft's throttle, so the cull is decided ONCE for every engine on it
	// rather than per engine inside the loop. At Phase 4 that is one engine and the
	// saving is nothing; at Phase 5's eight-engine first stage it is the difference
	// between one compare and eight.
	//
	// AUDIT (2026-09-07) — was `throttle < PLUME_MIN_THROTTLE`, the inverse-polarity NaN
	// trap: a NaN throttle fails "less than" (every comparison against NaN is false), so
	// the documented "cheapest reject first" gate would silently NOT fire and the loop
	// below would run a full per-engine pass on garbage data instead of returning here.
	// `!(throttle >= PLUME_MIN_THROTTLE)` catches it. REACHABILITY: `throttle` here is
	// `craftBodyThrottle(&s_body[b])` from source/scene/world.c — sim state, not a
	// compile-time literal, so unlike this file's other guards this input is not proven
	// NaN-free by call-site inspection; sim/craft.c is outside source/gfx/'s ownership
	// and was not audited as part of this pass. Regardless, this gate is belt-and-braces:
	// even if a NaN throttle got past it, flameQuad's own `!(length_m > 0.0f) ||
	// !(width_m > 0.0f) || !(alpha > 0.0f)` guard a few lines below is the documented
	// "last line of defence" and already blocks a NaN from reaching the vertex buffer.
	// So the fix closes a wasted-work path, not a live corruption path.
	if (!(throttle >= PLUME_MIN_THROTTLE))
		return 0;

	// Same floating origin as partdraw.c: the subtraction happens in double at planet
	// scale and is narrowed exactly once.
	const wvec2 d     = wvSub(origin, cam->pos);
	const vec2  local = v2((float)d.x, (float)d.y);

	const float ox = (float)screen_w * 0.5f;
	const float oy = (float)screen_h * 0.5f;

	int used = 0;

	for (int i = 0; i < count; i++) {
		if (used + 6 > max)
			break;   // stop on a whole quad, never on three vertices

		const PlumeSource *s = &src[i];

		// A per-engine flicker phase taken from the engine's INDEX, not from its position:
		// position is a float that moves, and a flicker whose phase slid about as the
		// craft rotated would read as a stutter rather than as combustion. 0.37 s divides
		// neither flicker period.
		const PlumeFlame fl = plumeFlameShape(s->nozzle, throttle, density_norm,
		                                      time_s, (float)i * 0.37f);
		if (!fl.outer.visible)
			continue;

		const float a    = rot + s->rot;
		const vec2  base = v2Add(local, v2Rot(s->mount, rot));
		const vec2  down = v2Rot(v2(0.0f, -1.0f), a);

		// The off-screen cull (C12), done ONCE against the outer flare — the core and the
		// diamonds are geometrically inside it, so a flare that is off screen takes them
		// with it, and a flare that is on screen has already paid for the test.
		//
		// A circumscribed circle round the quad, in PIXELS, which is why it happens after
		// the projection and not before: the same 8 m flame is 160 px at the landed zoom
		// and a fifth of a pixel from orbit, and only one of those is worth any vertices.
		const vec2 centre_m = v2Add(base, v2Scale(down, fl.outer.length
		                                                * (0.5f - PLUME_MOUNT_OVERLAP)));
		const vec2 c  = cameraProject(cam, centre_m);
		const vec2 ax = cameraProject(cam, v2Scale(v2Rot(v2(1.0f, 0.0f), a),
		                                           fl.outer.width * 0.5f));
		const vec2 ay = cameraProject(cam, v2Scale(down, fl.outer.length * 0.5f));

		if (!viewportAccepts(c, viewportRadius(ax, ay), screen_w, screen_h))
			continue;

		// 1. THE OUTER FLARE. White, not a tint: the ATLAS_PLUME cell is already painted
		// as the orange-to-yellow ramp (gfx/atlas.c), so anything other than white here
		// would be a second opinion about the flame's colour, and the alpha is the one
		// thing the law varies. Slid up past the nozzle exit by PLUME_MOUNT_OVERLAP of its
		// own length so the fade-in is inside the bell — see that constant's note for the
		// detached blob that came of not doing it.
		used += flameQuad(base, a, fl.outer.length * (0.5f - PLUME_MOUNT_OVERLAP),
		                  fl.outer.width, fl.outer.length, fl.outer.alpha,
		                  ATLAS_PLUME, 1.0f, 1.0f, 1.0f,
		                  cam, ox, oy, &out[used], max - used);

		// 2. THE WHITE-HOT CORE, over the flare and mounted by the same rule so its own
		// fade-in is hidden in the bell too. Barely tinted — just enough warmth that it
		// does not read as a cold grey column laid over an orange flame.
		if (fl.core.visible && used + 6 <= max)
			used += flameQuad(base, a, fl.core.length * (0.5f - PLUME_MOUNT_OVERLAP),
			                  fl.core.width, fl.core.length, fl.core.alpha,
			                  ATLAS_STAR, 1.0f, 0.96f, 0.82f,
			                  cam, ox, oy, &out[used], max - used);

		// 3. THE SHOCK DIAMONDS, stamped down the jet at fixed fractions of the FLARE's
		// length, so they stretch apart as the flame lengthens rather than bunching at the
		// nozzle. Warmer than the core, because a compression node is cooler than the
		// throat that made it.
		for (int k = 0; k < fl.disk_count && used + 6 <= max; k++) {
			const float at = fl.disk_at + fl.disk_step * (float)k;
			used += flameQuad(base, a, fl.outer.length * at,
			                  fl.disk.width, fl.disk.length, fl.disk.alpha,
			                  ATLAS_STAR, 1.0f, 0.90f, 0.70f,
			                  cam, ox, oy, &out[used], max - used);
		}
	}

	return used;
}
