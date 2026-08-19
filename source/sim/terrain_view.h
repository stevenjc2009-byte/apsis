// APSIS — terrain strip building: angular LOD, horizon cull, backface reject.
// Phase 3.3, constraints C5, C6 and C8.
//
// This is the step that decides HOW MUCH terrain exists in a frame. Everything before it
// answered "what is the ground doing at this angle"; this answers "which of that is on
// screen, at what density, and what can be thrown away before it becomes a vertex".
//
// The target it is built to hit is PLAN.md's: **terrain vertex count stays within a
// narrow band from orbit to landed.** A planet that costs 80 vertices when you are
// standing on it and 40,000 when you are in orbit is not a planet you can ship on a
// 268 MHz ARM11.
//
// THE THREE CULLS, and why none of them is redundant
// --------------------------------------------------
// C5 HORIZON CULL is an analytic bound on the visible ARC, computed once per frame from
//    the camera radius: from a point at radius rc outside a sphere of radius R, the
//    tangent points sit at +/- acos(R/rc). Anything past that is behind the planet's own
//    bulk. It uses the CONSERVATIVE minimum planet radius (terrainMinHeight), so it can
//    only ever over-estimate what is visible — a cull that occasionally hides real
//    ground is far worse than one that occasionally keeps some.
//    Its value is that it runs BEFORE any chunk is touched, so hidden ground is never
//    generated, never cached, never iterated.
//
// C8 BACKFACE REJECT is the same test done per vertex with the REAL height instead of
//    the conservative envelope: a surface point faces the camera when
//    dot(P - C, outward_normal) < 0, which for a radial heightmap reduces to
//    r_surface < rc * cos(theta - theta_c) — precisely the horizon condition, evaluated
//    exactly. It trims the vertices C5's conservatism let through.
//    It also drops DEGENERATE points: at grazing angles near the horizon, successive
//    angular samples land on the same pixel, and a triangle a fraction of a pixel wide
//    costs a full vertex to draw nothing.
//
// C6 ANGULAR LOD picks the chunk level so that vertex spacing lands near a target
//    number of PIXELS rather than a fixed number of metres. Vertex spacing in pixels
//    doubles with each level, so the level is one log2 and a clamp. This is what makes
//    the count roughly constant instead of proportional to how much planet is on screen.
//
// PRECISION
// ---------
// Input camera position and radii are double; **output vertices are float offsets from
// the camera**. That is the floating-origin discipline from 2.1 applied to rendering:
// the subtraction happens here, in double, once, and the renderer never sees a world
// coordinate. At the widest zoom an offset reaches ~700 km, where float spacing is
// 0.06 m against a pixel worth 3000 m.

#pragma once

#include <stdbool.h>

#include "sim/terrain_chunk.h"
#include "sim/vec2.h"
#include "sim/wvec2.h"

// Target spacing between terrain vertices, in pixels. 3 px is the point where the
// silhouette stops looking faceted on a 240-line panel; below it the extra vertices buy
// nothing a 400x240 screen can show.
#define TERRAIN_TARGET_PX 3.0

// A point closer than this to the previously emitted one is dropped as degenerate.
// Deliberately under one pixel: anything at or above a pixel is a visible difference.
#define TERRAIN_MIN_STEP_PX 0.75

typedef struct {
	wvec2  camera;      // planet-centred, metres
	double mpp;         // metres per pixel — the zoom
	int    screen_w;
	int    screen_h;

	// Applies C5. **The renderer leaves this false** — see below. Kept as a switch
	// rather than deleted because C5 is a planned constraint and the one regime where
	// it earns its keep is measured and tested.
	bool   cull_horizon;
} TerrainView;

// ---------------------------------------------------------------------------------
// C5 IS A 3D IDEA AND APSIS IS A 2D GAME — DECIDED 2026-08-18, THE CULL STAYS OFF
// ---------------------------------------------------------------------------------
// The horizon cull is implemented exactly as PLAN.md specifies it, and in a 3D renderer
// it would be plainly correct: ground past the tangent point is behind the planet's own
// bulk and cannot be seen.
//
// APSIS draws a 2D world with an ORTHOGRAPHIC camera. There is no depth, so there is no
// occlusion: every point inside the screen rectangle is visible, including the far side
// of the planet's outline. Zoom out far enough and the planet is a full disc — which is
// what Spaceflight Simulator shows, and what a player expects.
//
// With the cull ON, the arc is capped at acos(r_min/rc), which tends to PI/2 as the
// camera recedes. The strip is filled from the surface down to the planet centre, so
// capping the arc fills only part of the disc: **the planet renders as a wedge with a
// bite taken out of it.** Measured at the far viewpoint (2000 km up, 12000 m/px, the
// whole planet on screen): the cull takes the arc from 6.2832 rad to 2.8731 rad, so 54%
// of the disc is missing, for a saving of 70 vertices. Rendered both ways and looked at
// before deciding.
//
// steve's call, 2026-08-18 10:38: OFF. 70 vertices is not worth a broken planet.
// `terrainViewInit` below is the supported way to build a view and it sets the flag
// false, so a caller that does nothing gets a correct planet.
// ---------------------------------------------------------------------------------

// One rung of the strip: the surface vertex and the skirt vertex directly below it.
// Both are LOCAL float metres relative to the camera.
//
// The skirt exists because the ground has to be filled, not outlined, and the fill has
// to reach past the bottom of the screen at every zoom. Its radius is the surface radius
// less twice the screen's half-diagonal, clamped at the planet centre — so zoomed in it
// is a thin band that follows the ground, and zoomed out it collapses to a fan from the
// planet's centre. One rule, both cases, no zoom threshold to get wrong.
typedef struct {
	vec2 surface;
	vec2 inner;
} TerrainStripPoint;

typedef struct {
	bool   visible;            // false = the planet contributes nothing this frame
	int    level;              // chunk level chosen by the LOD
	double arc0, arc1;         // the arc actually walked, radians
	double horizon_half_angle; // what C5 allowed; HUGE_VAL when there is no horizon
	int    points;             // rungs written to `out`
	int    vertices;           // 2 * points — what the strip actually costs
	int    considered;         // samples looked at before rejection
	int    rejected_backface;
	int    rejected_degenerate;
	int    chunks_used;
	int    truncated;          // rungs that did not fit in max_out — a hole if non-zero
} TerrainStripInfo;

// Fills a view with the settings the renderer uses. This exists so that C5's default
// lives in one place instead of being re-decided at every call site — a struct with a
// field whose only safe value is `false` is a field somebody eventually sets true.
void terrainViewInit(TerrainView *v, wvec2 camera, double mpp, int screen_w, int screen_h);

// Chooses the LOD level for this view without building anything. Exposed because the
// instrument wants to display it and the tests want to assert on it directly.
int terrainViewLevel(const TerrainCache *c, const TerrainView *v);

// Builds the visible strip. Returns the number of rungs written.
int terrainBuildStrip(TerrainCache *c, const TerrainView *v,
                      TerrainStripPoint *out, int max_out, TerrainStripInfo *info);
