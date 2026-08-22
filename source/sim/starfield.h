// APSIS — the star field as one baked, tiling texture. Phase 3.5, constraint C10.
//
// PLAN.md 3.5: *"Star field (C10). Static wrapped tile with parallax."*
// C10 itself: *"Star field as a static tile, scrolled and wrapped, **never per-star
// geometry**."*
//
// NEVER PER-STAR GEOMETRY — WHAT THAT ACTUALLY FORCES
// ---------------------------------------------------
// The Phase 1 spike drew 128 stars as 128 quads: 768 vertices rebuilt every frame, and
// the count grows with the star count. C10 says that is the wrong shape. So the stars
// are BAKED INTO TEXELS once at startup and the per-frame cost becomes a handful of
// screen-covering quads whose vertex count depends only on the SCREEN and the TILE
// SIZE — never on how many stars there are. 96 stars and 96,000 stars cost the same.
//
// WHY THE SCREEN IS SPLIT INTO SEVERAL QUADS INSTEAD OF ONE
// ---------------------------------------------------------
// The textbook trick is one full-screen quad with UVs outside 0..1 and the sampler set
// to GPU_REPEAT. That does not work here: the star tile is a REGION OF THE SHARED
// ATLAS, and REPEAT wraps the whole texture, so u = 1.6 would land back in the rocket
// parts rather than back in the star tile.
//
// The alternative is to give up the single-atlas / zero-texture-change design for one
// layer. It is not worth it. Splitting the screen at the tile boundaries costs at most
// **6 quads / 36 vertices** on a 400x240 screen with a 256 px tile — cheaper than the
// spike's star layer was, with no texture change and no per-star work at all.
//
// PARALLAX IS A FIXED METRES-PER-PIXEL, NOT A FRACTION OF SCREEN MOTION
// ---------------------------------------------------------------------
// The usual 2D parallax is "this layer moves at k times the foreground's screen
// speed", which makes the sky's motion depend on the ZOOM. That is wrong for a sky:
// zooming a telescope does not make the stars slide past.
//
// Here the scroll is `camera_metres / STAR_PARALLAX_M_PER_PX`, a fixed number of metres
// of travel per pixel of star motion, independent of zoom. That is exactly how an
// orthographic view of something enormously far away behaves. Walking 100 m on the
// surface moves the sky 0.0125 px — i.e. not at all, which is correct — while one low
// orbit of the home planet (2,001,509 m of arc) drifts it 250.2 px, just under one tile.
//
// ONE LAYER, NOT TWO — DECIDED, AND WHY
// -------------------------------------
// "Parallax" is often read as two or more layers at different rates. Rejected: the back
// layer can be drawn OPAQUE, replacing the screen clear at no extra cost, but any layer
// on top of it must be alpha-blended, and that is a second full-screen blend — exactly
// the cost step 3.4 spent its whole existence removing from the atmosphere. A second
// star layer would cost more fill than the atmosphere does.

#pragma once

#include "sim/wvec2.h"

// Tile size in texels AND in screen pixels — the tile is drawn 1:1, never scaled, so
// a star is always the size it was baked at whatever the zoom.
//
// 256 rather than 128 because the top screen is 400x240: a 256 px tile repeats 1.56 x
// 0.94 times across it, so at most four partial copies are ever on screen at once and
// the repetition is hard to see. A 128 px tile would repeat 3.1 x 1.9 — six copies of
// the same constellation, side by side.
#define STAR_TILE_DIM 256

// Stars per tile. 96 over 65,536 texels is one star per 683 px, so the 96,000 px top
// screen shows about 140 of them. The Phase 1 spike used 128 over a smaller area; this
// is deliberately close to it so the look does not change when the layer is rebuilt.
#define STAR_COUNT 96

// Metres of camera travel per pixel of star drift. Calibrated so one low orbit of the
// home planet (radius 318,550 m, circumference 2,001,509 m) drifts the sky by just under
// one tile width: 2,001,509 / 8000 = 250.2 px against a 256 px tile. A whole orbit
// therefore never shows the same patch of sky twice, and the drift is slow enough to read
// as distance rather than as a scrolling backdrop.
#define STAR_PARALLAX_M_PER_PX 8000.0

// Worst case for a 400x240 screen with a 256 px tile: 3 columns x 2 rows. Derived in
// starfieldBuild's comment; the builder is given a capacity and refuses to overrun it
// rather than trusting this constant.
#define STAR_MAX_QUADS 6
#define STAR_MAX_VERTS (STAR_MAX_QUADS * 6)

// The sky itself. Not pure black: a very dark blue reads as space rather than as a dead
// pixel, and it gives the atmosphere gradient something to blend towards.
#define STAR_SKY_R 4
#define STAR_SKY_G 5
#define STAR_SKY_B 10

typedef struct {
	float x, y;              // tile texels, [0, dim)
	float radius;            // px; the falloff reaches zero here
	float brightness;        // 0..1 at the centre
	unsigned char r, g, b;   // the star's own colour at full brightness
} Star;

// Position in SCREEN pixels with y increasing UP, matching AtmoVertex and the terrain
// strip. u,v are TILE-RELATIVE (0..1 across the star tile); the renderer maps them into
// the tile's rectangle in the atlas, the same way the atmosphere band's UVs are mapped.
typedef struct {
	float x, y;
	float u, v;
} StarVertex;

typedef struct {
	int    quads;                 // quads written (vertices / 6)
	int    cols, rows;            // the split that produced them
	double scroll_x, scroll_y;    // unwrapped scroll, px — grows without bound
	double wrap_x, wrap_y;        // scroll wrapped into [0, STAR_TILE_DIM)
} StarViewInfo;

// Deterministic star positions for one tile. `dim` is the tile size the stars are being
// placed in; `seed` fixes the layout, so the same build always bakes the same sky.
void starfieldGenerate(Star *out, int count, int dim, unsigned seed);

// Paints `count` stars into a `dim` x `dim` RGBA8 tile over the sky colour.
//
// **The bake is TOROIDAL**: a star near an edge is drawn wrapped onto the opposite edge,
// so the tile is seamless in both axes. Without that, every tile boundary on screen is a
// line with no stars on it, which is far more visible than the repetition itself.
//
// Alpha is 255 everywhere — the star layer is the BACKMOST thing drawn, so it replaces
// the screen clear instead of blending over it, and costs no more than the clear did.
void starfieldBakeStars(unsigned char *rgba, int dim, const Star *stars, int count);

// Generate + bake in one call.
void starfieldBake(unsigned char *rgba, int dim, int count, unsigned seed);

// Builds the screen-covering quads for one camera position. Returns the number of
// VERTICES written (6 per quad, two triangles, matching the renderer's other quads), or
// 0 if `max_verts` is too small to hold the split.
int starfieldBuild(wvec2 camera, int screen_w, int screen_h,
                   StarVertex *out, int max_verts, StarViewInfo *info);

// -------------------------------------------------------------------------------
// STARFIELD (P9). The near depth layer.
// -------------------------------------------------------------------------------
//
// The block above decided "ONE LAYER, NOT TWO", and the fill-rate argument it made is
// still true: a second FULL-SCREEN tile would cost a second full-screen blend, which is
// exactly what 3.4's existence was spent removing. P9 therefore does not add a second
// tile. It adds a sparse VERTEX-LAYER — a fixed handful of brighter stars drawn as
// individual point sprites from the atlas's ATLAS_STAR cell, riding a slightly faster
// drift so the eye reads depth into the sky.
//
// What this keeps of C10's spirit ("never per-star geometry"): the Phase 1 spike's sin was
// a vertex count that GREW WITH THE STAR COUNT — 128 quads and climbing. This layer's
// count is STAR_NEAR_COUNT forever, whatever anyone later decides a sky should contain;
// it is bounded by a #define, not by content. What it deliberately gives up is the claim
// when the field is THIS small: twelve sprites are six times cheaper than ONE split quad
// of the tiled layer, and cannot approach the fill cost of the blend the block above
// rejected.
//
// WHY THE PARALLAX FACTOR MULTIPLIES METRES-PER-PIXEL: the far layer moves one pixel per
// STAR_PARALLAX_M_PER_PX metres. The near layer divides by M_PER_PX * STAR_NEAR_PARALLAX,
// so at 0.85 it sweeps ~1.18 px for every px the far layer moves — MORE motion relative to
// the camera pan, which is what "nearer" looks like. Written as a multiplier on the
// denominator rather than an inverted constant so the number in the source is the factor
// the design doc names.

// Sprites in the near layer. Twelve over a 400x240 screen reads as a scatter of nearer
// suns behind the tiled backdrop without crowding it; each costs six vertices against
// NEARSTAR_MAX_VERTS in world.c, so doubling this means reopening that budget term.
#define STAR_NEAR_COUNT 12

// See the note above. 0.85 puts the near layer's drift ~18% past the far layer's — enough
// for the eye to separate two depths across a full low orbit (~295 near px vs ~250 far),
// not enough for the pair to read as moving independently of each other.
#define STAR_NEAR_PARALLAX 0.85f

// Fixed seed for the layout, distinct from the far tile's: two layers generated from one
// seed would put several near sprites directly over far stars, where the faster drift
// makes them flicker as the pair slides apart. Same rule as starfieldGenerate — the same
// build always bakes the same sky.
#define STAR_NEAR_SEED 0x9e3779b9U

// One near-field sprite, in SCREEN pixels with y increasing UP (matching StarVertex).
// `radius` is the sprite half-size in px; `brightness` is 0..1 at the centre, which the
// caller folds into both tint and alpha.
typedef struct {
	float x, y;
	float radius;
	float brightness;
} NearStar;

// Positions the near layer for one camera position, wrapping toroidally inside the screen
// rectangle: every star is ON screen by construction, so the return value is how many were
// written (= the count requested, bounded by `max`) rather than a culled subset. Returns 0
// only if `max` is too small or the screen is degenerate.
//
// Pure and deterministic: same camera, same screen, same layout — the layer holds still
// between frames except for its drift, because nothing else about it depends on time.
int starfieldNearBuild(wvec2 camera, int screen_w, int screen_h,
                       NearStar *out, int max);
