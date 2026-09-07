// APSIS — the single texture atlas.
//
// One atlas, bound once, for the whole frame. That is not tidiness, it is the
// design: on the PICA200 a texture change is a pipeline state change, and the Phase
// 1 spike exists to prove the whole scene can be drawn without any.
//
// The cells are GENERATED IN CODE, not authored. Phase 1 is a synthetic worst case
// and must measure real texture sampling and real fillrate, but the actual artwork
// belongs to Phase 10 — drawing it now would mean inventing the game's look before
// anyone has asked for it. Each cell here is the right SIZE and the right kind of
// content (ramps, soft alpha, hard edges) so the sampling cost is honest, and
// nothing more.

#pragma once

#include <stdbool.h>

#include <citro3d.h>

// THE ATLAS IS 512 x 256, NOT SQUARE — AND WHY IT GREW (Phase 3.5)
//
// It was 128 x 128: a 4 x 4 grid of 32 px cells, nine of them used. Phase 3.5's star
// field needs a 256 x 256 TILING region, which is sixteen times the area of everything
// else in here put together and cannot be cut into 32 px cells.
//
// The alternative was a second texture with GPU_REPEAT, which is the textbook way to
// scroll a tiling background. Rejected: this renderer's whole design is one atlas bound
// once with zero texture changes per frame, the Phase 1 spike exists to prove that, and
// one background layer is not worth breaking it for. The cost of keeping it is that the
// star quad has to be split at the tile boundaries by hand — at most 6 quads, 36
// vertices — because REPEAT would wrap the whole 512 px texture and land back in the
// rocket parts.
//
// The cells stay exactly where they were: 32 px cells, FOUR PER ROW, in the left-hand
// 128 px. ATLAS_COLS is now a constant rather than ATLAS_W / ATLAS_CELL for that reason
// — deriving it would have silently relaid every cell when the width changed, and the V
// convention below was measured against the old layout.
// AND WHY IT GREW AGAIN (Phase 16, 2026-08-23)
//
// 512 x 256 laid out as 128 cells + 128 parts + 256 star tile, and the parts strip was
// FULL: fourteen sprites at 16 texels/metre packed into 232 of its 256 rows, and
// tools/gen_atlas.py's packer already said so out loud ("the parts region is full —
// atlas.h needs a bigger one"). steve asked for command pods, fins, structural pieces,
// separators, more nose cones, more tank sizes and bigger AND smaller engines; that is
// roughly another 60,000 texels and there was room for 3,000.
//
// The width doubled rather than the height, because the PICA200 wants power-of-two
// dimensions and doubling either costs exactly the same 512 KB of VRAM (1 MB total,
// against the Old 3DS's 6 MB, of which the four framebuffers hold about 1.3 MB). Width
// won because ATLAS_H is the divisor in every V calculation in this file: growing it
// would have moved the cells' and the star tile's V coordinates, and the star tile's
// 1:1 texel-to-pixel mapping is the one thing in here that cannot absorb a rescale.
// Growing W moves only U, which is recomputed from ATLAS_W everywhere.
//
// AND THE RESERVE WAS SPENT (P18, 2026-08-24)
//
// 384 lasted one phase. It reached 87.5% full, and steve's overnight brief asks for the
// whole tank matrix (small/medium/large at every width), structural blocks, command-pod
// variants, probe cores, batteries, solar panels, RTGs, docking ports, drogue chutes and
// more engines on top of that. So the strip that was "deliberately left" at 768..1024 is
// now doing the job it was left for — the star tile slid right into it and the parts region
// grew into the 256 texels the tile vacated.
//
// Sliding the tile rather than shrinking or re-laying it is the whole trick: it is drawn at
// 1:1 texel-to-pixel and that is the one mapping in this atlas that cannot absorb a
// rescale, but its X is a pure U offset every consumer recomputes from ATLAS_W, and 768 is
// as texel-aligned as 512 was. The seam behaviour described further down is unchanged.
//
// The layout is now, left to right:
//     0 .. 128     the Phase 1 spike's 32 px synthetic cells (UNMOVED — their numbers
//                  are the H1 benchmark)
//   128 .. 768     the parts region, 640 wide (was 384, was 128)
//   768 .. 1024    the star tile (moved right from 512; it is the same 256 x 256 tile)
//
// There is no reserve left. The next part family needs a TALLER atlas, and ATLAS_H is the
// divisor in every V calculation in this file — including the star tile's — so that is a
// real piece of work rather than a constant change. tools/gen_atlas.py's packer stops with
// a message when the region fills, so the failure is loud.
#define ATLAS_W    1024
#define ATLAS_H    256
#define ATLAS_CELL 32
#define ATLAS_COLS 4

// The star tile: a 256 x 256 square. See source/sim/starfield.h.
#define ATLAS_STAR_X 768
#define ATLAS_STAR_Y 0

// Cell indices, row-major from the top-left.
enum {
	ATLAS_WHITE = 0,   // flat white — what untextured geometry samples
	ATLAS_TANK,        // vertical cylinder ramp: dark edges, lit centre
	ATLAS_NOSE,        // a tapered cap with the same ramp
	ATLAS_BELL,        // engine bell: dark, ribbed
	ATLAS_FIN,         // hard-edged triangle wedge
	ATLAS_BAND,        // decoupler stripe
	ATLAS_PLUME,       // soft radial alpha falloff
	ATLAS_STAR,        // a small bright point with a soft edge
	ATLAS_ATMO,        // the atmosphere's pre-baked density column (Phase 3.4)
	ATLAS_CELL_COUNT
};

// ATLAS_ATMO is the one cell that is not decoration. It holds the exponential density
// falloff a quad's four vertex colours cannot express and the PICA200 has no fragment
// shader to compute — see source/sim/atmosphere.h.
//
// It is baked WHITE, with the curve carried entirely in alpha, so the sky colour comes
// from the quad's vertex colour at draw time. One cell therefore serves every planet:
// only the atmosphere's HEIGHT and COLOUR differ between them, and neither changes the
// shape of the curve.
//
// Vertically: `atmosphereBuildBand` emits v=0 at the ground and v=1 at the top of
// atmosphere, and atlasCellUV maps a quad's bottom edge to the cell's BOTTOM row. So the
// cell is painted with the opaque ground end at image row ATLAS_CELL-1 and the
// transparent end at row 0. That follows from the measured V convention in atlas.c
// rather than from a guess, but it has NOT been looked at on a screen yet — nothing
// draws this cell until 3.6.
#define ATLAS_ATMO_SCALE_HEIGHTS 5.0

bool atlasInit(void);
void atlasBind(void);
void atlasExit(void);

// Bottom-left and top-right UV of a cell. Half-texel inset, so a quad drawn at the
// cell's exact size never bleeds into its neighbour.
void atlasCellUV(int cell, float *u0, float *v0, float *u1, float *v1);

// The star tile's rectangle, for mapping starfieldBuild's 0..1 tile-relative UVs.
//
// NO half-texel inset here, unlike atlasCellUV. The tile is drawn at 1:1 SCALE — 256
// texels across 256 pixels, never magnified — and an inset would quietly make it
// 255/256 of that, shearing the field by a growing fraction of a pixel across every
// repeat. The cells can afford an inset because they are isolated squares; a tile that
// has to line up with the next copy of itself cannot.
//
// The scroll offset is fractional, so a star is normally sampled BETWEEN texels. That is
// wanted: it is what makes the drift smooth instead of stepping a pixel at a time.
//
// ⚠ The one cost of living inside the shared atlas: at a seam between two of the split
// quads the sampler CLAMPS at the tile's edge instead of wrapping onto the far side, so
// a star sitting exactly on the boundary is filtered against the edge texel rather than
// against its own other half. It is a half-texel error on a 1 px star and has not been
// looked at on a screen — nothing draws this tile until 3.6.
void atlasStarTileUV(float *u0, float *v0, float *u1, float *v1);

// ---------------------------------------------------------------------------
// PART SPRITES (Phase 4.2)
//
// Unlike everything above, these are NOT painted here. tools/gen_atlas.py reads
// data/parts.txt, rasterises each part at BRANDING's 8 texels per metre using the
// part's own collision hull as the silhouette, and emits three things from one run:
// gfx/parts.png to look at, source/gen/atlas_uv.h to compile against, and
// data/parts_atlas.bin for atlasInit to blit into the region at ATLAS_PARTS_X.
//
// The point of generating the manifest alongside the pixels is that no rectangle is
// ever typed twice, so the code and the artwork cannot drift apart. A part names its
// sprite (`sprite tank_small`); it never carries texel coordinates.
//
// Sprite indices are the ATLAS_SPRITE_* enum in gen/atlas_uv.h. Use atlasSpriteIndex
// once at load and keep the int — the lookup is a strcmp over the table and has no
// business in a frame.
// ---------------------------------------------------------------------------

// -1 if no sprite of that name was generated. A part whose `sprite` field does not
// match anything in the manifest is a load error, which is exactly the failure a
// hand-typed atlas rectangle would NOT have produced.
int  atlasSpriteIndex(const char *name);

// Same convention as atlasCellUV: half-texel inset, quad's bottom edge takes the
// larger v.
void atlasSpriteUV(int sprite, float *u0, float *v0, float *u1, float *v1);

// The sprite's size in PART METRES, from its texel size at ATLAS_TEXELS_PER_METRE.
// This is the number a quad should be drawn at; it equals the part's `size` in
// data/parts.txt by construction, and tests/test_atlas_uv.c asserts that it does.
void atlasSpriteSize(int sprite, float *w_m, float *h_m);
