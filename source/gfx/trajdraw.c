#include "gfx/trajdraw.h"

#include <math.h>
#include <stdio.h>

#include "gfx/atlas.h"
#include "sim/trajectory.h"
#include "sim/vec2.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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
		// P24, wave 7 — skip a non-finite sample before it ever becomes a vertex,
		// the same way trajMarkerBuild's isfinite(m->ap_r) (line 186) skips a bad
		// marker rather than drawing one. sim/trajectory.c's trajSegmentVisible now
		// fails CLOSED on a non-finite endpoint, so a NaN point could no longer put
		// a NaN vertex in the shared buffer even without this check — every segment
		// touching it is already rejected there. But that guard only stops the two
		// segments the bad point directly touches; leaving `prev` set to a NaN
		// projection would keep failing the NEXT segment too, once `prev = cur`
		// runs at the bottom of the (i-1)-th iteration's not-visible branch,
		// widening a one-sample glitch into a two-segment gap in the drawn line for
		// no reason. Skipping the point here — never projecting it, never letting it
		// become `prev` — narrows the gap back to exactly the one bad sample.
		if (!isfinite(pts[i].x) || !isfinite(pts[i].y)) {
			dropped++;
			continue;
		}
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

// ---------------------------------------------------------------------------------
// Markers (P8)
// ---------------------------------------------------------------------------------

// BRANDING.md palette, as floats. Apoapsis and periapsis belong to the line they
// annotate, so they wear the line's own Orbit cyan; the SOI hand-off is a DESTINATION,
// not geometry, and takes Burn orange, which is what the prograde marker already uses
// for "this arrow points somewhere you are going".
#define MARKER_RGB_LINE 0.247f, 0.816f, 0.788f   // Orbit    #3FD0C9
#define MARKER_RGB_SOI  1.0f,   0.604f, 0.235f   // Burn     #FF9A3C

static vec2 projectMarker(const Camera *cam, wvec2 p)
{
	const wvec2 d = wvSub(p, cam->pos);
	return cameraProject(cam, v2((float)d.x, (float)d.y));
}

// The grown-rectangle test, per point: a marker survives if its whole ring can touch
// the screen. Same idea trajSegmentVisible applies to every segment (widen the rect by
// half the stroke rather than shrink the shape), one branch cheaper because a point
// has no slabs to clip.
static bool markerOnScreen(vec2 px, float r, float w, float h)
{
	return px.x >= -r && px.x <= w + r &&
	       px.y >= -r && px.y <= h + r;
}

// One octagonal ring around `c`, in already-projected screen pixels.
static int emitRing(vec2 c, float r, float cr, float cg, float cb,
                    Vertex *out, int max)
{
	if (max < TRAJ_MARKER_VERTS)
		return 0;

	// ATLAS_WHITE, exactly as the trajectory line does: the ring is flat colour, the
	// atlas cell just has to be bound — which it already is wherever trajDrawBuild's
	// output lives.
	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	const u32 col = vertexPackRGBA(cr, cg, cb, 1.0f);

	// First point computed once so the loop can close back onto it.
	vec2 prev = v2(c.x + r, c.y);
	for (int i = 1; i <= TRAJ_MARKER_SEGS; i++) {
		const float ang = (float)(2.0 * M_PI) * (float)i / (float)TRAJ_MARKER_SEGS;
		const vec2 cur = v2(c.x + r * cosf(ang), c.y + r * sinf(ang));

		out[0] = (Vertex){ prev.x, prev.y, u0, v0, col };
		out[1] = (Vertex){ cur.x,  cur.y,  u1, v0, col };
		out[2] = (Vertex){ cur.x,  cur.y,  u1, v1, col };
		out[3] = (Vertex){ prev.x, prev.y, u0, v0, col };
		out[4] = (Vertex){ cur.x,  cur.y,  u1, v1, col };
		out[5] = (Vertex){ prev.x, prev.y, u0, v1, col };

		out  += TRAJ_VERTS_PER_SEG;
		prev  = cur;
	}
	return TRAJ_MARKER_VERTS;
}

int trajMarkerBuild(const TrajMarkers *m, const Camera *cam,
                    double primary_radius, char soi_target,
                    int screen_w, int screen_h,
                    Vertex *out, int max,
                    TrajMarkerScreen *scr, int *culled)
{
	if (culled) *culled = 0;
	if (!m || !cam || !out || !scr)
		return 0;

	const float w = (float)screen_w;
	const float h = (float)screen_h;
	const float r = TRAJ_MARKER_RING_PX;

	scr->ap_on  = false;
	scr->pe_on  = false;
	scr->soi_on = false;
	scr->soi_initial[0] = (soi_target != ' ') ? soi_target : '\0';
	scr->soi_initial[1] = '\0';

	int used   = 0;
	int culledN = 0;

	// Labels are built whether or not the ring survives: a marker just off screen is
	// still information, but its label floating alone where no ring explains it is
	// worse than nothing, so the scene gates labels on the same *_on flags this fills.
	if (m->has_ap && isfinite(m->ap_r)) {
		snprintf(scr->ap_label, sizeof scr->ap_label, "AP %.0f KM",
		         (m->ap_r - primary_radius) / 1000.0);
	} else {
		snprintf(scr->ap_label, sizeof scr->ap_label, "%s", "");
	}
	if (m->has_pe && isfinite(m->pe_r)) {
		snprintf(scr->pe_label, sizeof scr->pe_label, "PE %.0f KM",
		         (m->pe_r - primary_radius) / 1000.0);
	} else {
		snprintf(scr->pe_label, sizeof scr->pe_label, "%s", "");
	}

	// P24, wave 7 — `*_on` now follows whether emitRing ACTUALLY WROTE the ring, not
	// whether it was merely attempted. emitRing returns 0 and writes nothing when
	// `max - used < TRAJ_MARKER_VERTS`, but the old code set the flag unconditionally
	// before calling it, so the scene (which gates label drawing on this same flag) could
	// have drawn a label anchored to a ring that was never emitted — worse than drawing
	// neither, per this file's own TrajMarkerScreen header comment. Unlikely to fire
	// today given the documented vertex budget; corrected as a logic-order defect, not a
	// live symptom.
	if (m->has_ap) {
		scr->ap_px = projectMarker(cam, m->ap);
		if (markerOnScreen(scr->ap_px, r, w, h)) {
			const int wrote = emitRing(scr->ap_px, r, MARKER_RGB_LINE, out + used, max - used);
			scr->ap_on = (wrote > 0);
			used += wrote;
		} else {
			culledN++;
		}
	}

	if (m->has_pe) {
		scr->pe_px = projectMarker(cam, m->pe);
		if (markerOnScreen(scr->pe_px, r, w, h)) {
			const int wrote = emitRing(scr->pe_px, r, MARKER_RGB_LINE, out + used, max - used);
			scr->pe_on = (wrote > 0);
			used += wrote;
		} else {
			culledN++;
		}
	}

	if (m->soi != TRAJ_SOI_NONE) {
		scr->soi_px = projectMarker(cam, m->soi_pt);
		if (markerOnScreen(scr->soi_px, r, w, h)) {
			const int wrote = emitRing(scr->soi_px, r, MARKER_RGB_SOI, out + used, max - used);
			scr->soi_on = (wrote > 0);
			used += wrote;
		} else {
			culledN++;
		}
	}

	if (culled) *culled = culledN;
	return used;
}
