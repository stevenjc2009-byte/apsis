// APSIS — the map layer, turned into vertices. Phase 6.3, the emitting half of C13 and the
// proxy geometry C2 collapses to.
//
// sim/mapview.c decides WHICH tier something is drawn at and WHETHER a ring can be seen.
// This file does the two things that cannot be host-tested because they need citro3d's
// types: it projects world positions through the Camera, and it emits quads.
//
// WHAT IT DOES NOT DRAW: a body at MAP_LOD_FULL. That is the terrain system's job and has
// been since Phase 3 — the arc chunker, the angular LOD and the horizon cull are all built
// around it. C13's whole point is to skip that machinery entirely when the body is smaller
// than a few pixels, and the way to skip it is not to call it. So `bodies_full` in the stats
// below is a count of bodies this file DECLINED to draw, which is the opposite of every
// other counter here and the reason it is named for the tier rather than for the action.

#pragma once

#include "gfx/vertex.h"
#include "sim/camera.h"
#include "sim/mapview.h"
#include "sim/soi.h"
#include "sim/wvec2.h"

// Two triangles.
#define MAP_VERTS_PER_QUAD 6

typedef struct {
	// The dot a body collapses to (C13) and the proxy the craft collapses to (C2).
	float dot_r, dot_g, dot_b, dot_a;

	// The SOI ring.
	float ring_r, ring_g, ring_b, ring_a;
	float ring_half_w;    // pixels
	double ring_tol_px;   // maximum chord sag when tessellating, pixels
} MapStyle;

// What the map layer did this frame. Every field is an instrument for a constraint that is
// otherwise invisible: a body drawn as a dot and a body drawn as terrain look identical at
// the zoom where the swap happens, which is exactly the point.
typedef struct {
	int bodies_full;    // left to the terrain system — this file drew nothing for them
	int bodies_quad;
	int bodies_dot;     // C13 fired — the TIER count, not what was emitted
	// 9.1. C1's last open clause is "markers are screen-rect tested". The rings could always
	// prove it (rings_culled below); the dots could not, because bodies_dot counts the tier and
	// is incremented before mapDiscVisible runs. Without this field an off-screen dot and a
	// drawn one are the same number, so the proof was a check that could not go red.
	int bodies_dot_culled;
	int bodies_none;    // C3 fired: too small and not pinned
	int rings_drawn;
	int rings_culled;   // mapRingVisible said no — mostly the primary's own SOI
	int ring_segs;      // total ring segments emitted, the real cost of the rings
} MapDrawStats;

// Draws every body in `sys` that is small enough to need a proxy, plus their SOI rings, as
// seen from `cam` whose position is expressed in the planet-frame of `frame_body`.
//
// Returns vertices written. `stats` may be NULL.
int mapDrawBuild(const System *sys, double t, int frame_body,
                 const Camera *cam, int screen_w, int screen_h,
                 const MapLodPolicy *pol, const MapStyle *style,
                 Vertex *out, int max, MapDrawStats *stats);

// The proxy a craft collapses to under C2: one quad of `size_px` at MAP_LOD_QUAD, one
// MAP_DOT_PX quad at MAP_LOD_DOT, nothing at MAP_LOD_FULL (the caller draws real parts) or
// MAP_LOD_NONE.
//
// Centre is in absolute screen pixels, origin bottom left.
int mapDrawCraftProxy(vec2 centre_px, float size_px, MapLod lod,
                      const MapStyle *style, Vertex *out, int max);
