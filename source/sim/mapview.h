// APSIS — map-view level of detail. Phase 6.3, the host-testable half of C2, C3 and C13.
//
// THE HIGHEST-VALUE CULL IN THE PROJECT. PLAN.md says so about C2 and the arithmetic backs
// it up: at map zoom (12,000 m/px) a 20-metre rocket is 0.0017 pixels tall. Drawing it as
// six textured, alpha-blended part sprites costs 36 vertices and their fill to produce
// something smaller than the gap between two pixels. Collapsing it to one quad, and then to
// one fixed 2x2 dot, is the difference between a 200-part station costing 1200 vertices and
// costing four.
//
// THE ORDER OF THE THREE CONSTRAINTS IS NOT ARBITRARY:
//
//   C2  (zoom LOD collapse)  N sprites -> one quad -> one 2x2 dot, as projected size falls.
//   C3  (sub-pixel reject)   below one pixel, draw nothing — UNLESS the thing must stay
//                            visible, in which case it is promoted to a fixed-size icon.
//   C13 (map-view body dots) a planet smaller than a few pixels is a dot with ZERO
//                            geometry generation — no terrain arc, no chunk cache lookup.
//
// C3's "unless" is the whole reason `pinned` exists below. The craft the player is flying
// must never vanish because they zoomed out; a lump of debris tumbling away must. Same
// policy, same thresholds, one flag deciding what happens at the bottom.
//
// WHAT THIS FILE DOES NOT DO: it does not know about the atlas, the camera, or vertices. It
// takes a size in pixels and returns a decision. That is what makes it host-testable, and
// the reason `gfx/mapdraw.c` exists as a separate file.

#pragma once

#include <stdbool.h>

#include "vec2.h"

// The fixed dot, in pixels. C2 names this number: "one 2x2 pixel dot".
#define MAP_DOT_PX 2.0f

typedef enum {
	MAP_LOD_FULL = 0,  // draw the real thing — every part sprite, real terrain geometry
	MAP_LOD_QUAD,      // one quad covering its bounds, one texture, no internal structure
	MAP_LOD_DOT,       // one MAP_DOT_PX dot, the same size at every zoom
	MAP_LOD_NONE       // not drawn at all
} MapLod;

// Thresholds in projected PIXELS, strictly descending: quad_px > dot_px > reject_px.
//
// They are sizes, not zooms, so the same policy serves a 20-metre rocket and a 318-kilometre
// planet without either one carrying a special case.
typedef struct {
	double quad_px;    // below this, N sprites collapse to one quad
	double dot_px;     // below this, the quad collapses to a fixed-size dot
	double reject_px;  // below this, nothing is drawn — unless pinned
} MapLodPolicy;

// Projected size in pixels of something `size_m` metres across at `mpp` metres per pixel.
// Returns 0 for a non-positive or non-finite zoom rather than an infinity, because every
// caller's next move is a comparison and an infinity would silently mean "draw it in full".
double mapProjectedPx(double size_m, double mpp);

// The tier for something whose projected size is `size_px`.
//
// `pinned` is C3's escape hatch: a pinned object never falls below MAP_LOD_DOT however far
// the camera zooms out. The flown craft and every celestial body are pinned; debris is not.
MapLod mapLod(double size_px, const MapLodPolicy *p, bool pinned);

// Is a filled disc of radius `r_px` centred at `c` (pixels, origin bottom left) able to put
// a fragment on a `w` x `h` screen? Closest-point-on-rectangle test.
//
// NOTE this is a DISC, not a ring — a disc that encloses the whole screen is visible.
bool mapDiscVisible(vec2 c, float r_px, float w, float h);

// Is a RING of radius `r_px` and half-width `half_w` visible? Different question, and the
// difference is what makes it a real cull: an SOI ring drawn around the planet you are
// standing on encloses the entire screen, has no fragment anywhere on it, and must be
// dropped. The test is that the screen rectangle is neither wholly inside the inner circle
// nor wholly outside the outer one.
bool mapRingVisible(vec2 c, float r_px, float half_w, float w, float h);

// How many segments to tessellate a ring of radius `r_px` into, for a maximum chord sag of
// `tol_px`. Clamped to [MAP_RING_MIN_SEG, MAP_RING_MAX_SEG].
//
// A fixed segment count is the obvious wrong answer in both directions: 64 segments on a
// three-pixel ring is 63 wasted quads, and 64 segments on a ring the size of the screen is a
// visible polygon.
#define MAP_RING_MIN_SEG 8
#define MAP_RING_MAX_SEG 64
int mapRingSegments(double r_px, double tol_px);
