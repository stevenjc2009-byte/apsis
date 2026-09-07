#include "gfx/atlas.h"

#include <math.h>
#include <string.h>

#include <3ds.h>

#include "gen/atlas_uv.h"
#include "parts_atlas_bin.h"
#include "sim/atmosphere.h"
#include "sim/starfield.h"

// The generator and this file have to agree about the shape of the atlas, and the two
// copies of that agreement live in different languages. These turn a disagreement into a
// COMPILE error here rather than a rocket drawn out of the star field at run time.
_Static_assert(ATLAS_GEN_W == ATLAS_W, "gen_atlas.py and atlas.h disagree about width");
_Static_assert(ATLAS_GEN_H == ATLAS_H, "gen_atlas.py and atlas.h disagree about height");
_Static_assert(ATLAS_PARTS_X >= ATLAS_COLS * ATLAS_CELL,
               "the parts region overlaps the generated cells");
_Static_assert(ATLAS_PARTS_X + ATLAS_PARTS_W <= ATLAS_STAR_X,
               "the parts region overlaps the star tile");
_Static_assert(ATLAS_PARTS_Y + ATLAS_PARTS_BLOB_H <= ATLAS_H,
               "the parts blob runs off the bottom of the atlas");

// P24, wave 6 — paintStarTile HAS NO BOUNDS CHECK OF ITS OWN. It writes a STAR_TILE_DIM x
// STAR_TILE_DIM square starting at (ATLAS_STAR_X, ATLAS_STAR_Y) straight into `img`, which
// only has room for it because the four constants happen to agree today. Move any one of
// them without the others and this silently starts writing past the row (X) or past the end
// of the linearAlloc'd image (Y) instead of failing to compile.
_Static_assert(ATLAS_STAR_X + STAR_TILE_DIM <= ATLAS_W,
               "the star tile runs off the right edge of the atlas");
_Static_assert(ATLAS_STAR_Y + STAR_TILE_DIM <= ATLAS_H,
               "the star tile runs off the bottom of the atlas");

static C3D_Tex s_tex;
static bool    s_ready;

// ---------------------------------------------------------------------------
// PICA200 texture tiling.
//
// The GPU does not read textures in scanline order. A texture is cut into 8x8
// tiles laid out left-to-right then top-to-bottom, and WITHIN each tile the texels
// are in Morton (Z-order) sequence. tex3ds does this offline for authored art; an
// atlas generated at boot has to do it here.
//
// The vertical flip is the other half of it: texel row 0 of the tiled data is the
// BOTTOM of the image, so a straight copy renders everything upside down.
//
// The net effect of that flip on sampling was measured on 2026-08-18 by drawing the
// finished atlas full-screen over UV 0..1: V ends up mapping directly to the linear
// image's rows, v=0 at the TOP row. atlasCellUV depends on that and says so.
// ---------------------------------------------------------------------------

static inline unsigned mortonIndex(unsigned x, unsigned y)
{
	return ((x & 1u) << 0) | ((y & 1u) << 1) |
	       ((x & 2u) << 1) | ((y & 2u) << 2) |
	       ((x & 4u) << 2) | ((y & 4u) << 3);
}

static void tileImage(const u32 *linear, u32 *tiled, unsigned w, unsigned h)
{
	const unsigned tilesW = w / 8u;

	for (unsigned y = 0; y < h; y++) {
		for (unsigned x = 0; x < w; x++) {
			const unsigned srcY = h - 1u - y;          // flip
			const unsigned tile = (y / 8u) * tilesW + (x / 8u);
			const unsigned idx  = tile * 64u + mortonIndex(x & 7u, y & 7u);
			tiled[idx] = linear[srcY * w + x];
		}
	}
}

// GPU_RGBA8 stores one texel as the bytes A, B, G, R in increasing address, so as a
// little-endian u32 that is a | b<<8 | g<<16 | r<<24. Getting this backwards shows up
// immediately as blue rockets, which is how it was checked.
static inline u32 rgba(unsigned r, unsigned g, unsigned b, unsigned a)
{
	return (u32)a | ((u32)b << 8) | ((u32)g << 16) | ((u32)r << 24);
}

// ---------------------------------------------------------------------------
// Cell painters. Each fills one ATLAS_CELL x ATLAS_CELL square of the linear image.
// ---------------------------------------------------------------------------

static void paintCell(u32 *img, int cell)
{
	const int cx = (cell % ATLAS_COLS) * ATLAS_CELL;
	const int cy = (cell / ATLAS_COLS) * ATLAS_CELL;

	// The atmosphere column is a 1-D function of row, so it is painted outside the
	// per-pixel switch: baking the exponential once per cell instead of once per texel.
	if (cell == ATLAS_ATMO) {
		// Height and scale height in arbitrary units — only their RATIO shapes the curve,
		// and the real planet's height is applied when the band's UVs are computed.
		// White, because the sky colour rides on the quad's vertex colour.
		Atmosphere a;
		atmosphereInit(&a, 1.0, 1.0, 1.0 / ATLAS_ATMO_SCALE_HEIGHTS, 255, 255, 255);

		unsigned char column[ATLAS_CELL * 4];
		atmosphereBakeGradient(&a, column, ATLAS_CELL);

		for (int y = 0; y < ATLAS_CELL; y++) {
			// Row 0 of the bake is the GROUND, and the cell's bottom row is what a
			// quad's bottom edge samples — so the bake is written bottom-up.
			const unsigned char *t = &column[(ATLAS_CELL - 1 - y) * 4];
			const u32 texel = rgba(t[0], t[1], t[2], t[3]);
			for (int x = 0; x < ATLAS_CELL; x++)
				img[(cy + y) * ATLAS_W + (cx + x)] = texel;
		}
		return;
	}

	for (int y = 0; y < ATLAS_CELL; y++) {
		for (int x = 0; x < ATLAS_CELL; x++) {
			// Normalised position within the cell, and distance from its centre.
			const float fx = ((float)x + 0.5f) / (float)ATLAS_CELL;
			const float fy = ((float)y + 0.5f) / (float)ATLAS_CELL;
			const float dx = fx - 0.5f;
			const float dy = fy - 0.5f;
			const float d  = sqrtf(dx * dx + dy * dy) * 2.0f;   // 0 centre, 1 edge

			u32 out = rgba(255, 255, 255, 255);

			switch (cell) {
			case ATLAS_WHITE:
				break;

			case ATLAS_TANK: {
				// Cylinder shading: bright a third of the way across, falling off
				// to both edges. This is the ramp that would otherwise want a
				// fragment shader.
				const float t = 1.0f - fabsf((fx - 0.36f) * 2.2f);
				const float k = t < 0.15f ? 0.15f : t;
				const unsigned v = (unsigned)(190.0f * k) + 55u;
				out = rgba(v, v, (unsigned)(v * 0.96f), 255);
				break;
			}

			case ATLAS_NOSE: {
				// Same ramp, but masked to a taper so the silhouette is a cone.
				const float halfW = fy * 0.5f;
				if (fabsf(dx) > halfW) {
					out = rgba(0, 0, 0, 0);
				} else {
					const float t = 1.0f - fabsf((fx - 0.36f) * 2.2f);
					const float k = t < 0.15f ? 0.15f : t;
					const unsigned v = (unsigned)(190.0f * k) + 55u;
					out = rgba(v, v, (unsigned)(v * 0.96f), 255);
				}
				break;
			}

			case ATLAS_BELL: {
				// Dark metal with horizontal ribs — high-frequency detail on
				// purpose, so the texture cache is not being flattered.
				const float rib = (((y >> 1) & 1) ? 0.78f : 1.0f);
				const float t   = (1.0f - fabsf(dx) * 1.6f) * rib;
				const float k   = t < 0.1f ? 0.1f : t;
				const unsigned v = (unsigned)(120.0f * k) + 20u;
				out = rgba(v, v, (unsigned)(v * 1.05f) > 255u ? 255u : (unsigned)(v * 1.05f), 255);
				break;
			}

			case ATLAS_FIN: {
				// Hard diagonal edge: the aliasing worst case for a bilinear tap.
				if (fx + fy < 0.9f)
					out = rgba(198, 202, 208, 255);
				else
					out = rgba(0, 0, 0, 0);
				break;
			}

			case ATLAS_BAND: {
				const bool stripe = ((x / 4) & 1) != 0;
				out = stripe ? rgba(240, 180, 60, 255) : rgba(60, 62, 70, 255);
				break;
			}

			case ATLAS_PLUME: {
				// Soft radial falloff, alpha only — the expensive kind of texel,
				// because every one of them is blended rather than replaced.
				float a = 1.0f - d;
				if (a < 0.0f)
					a = 0.0f;
				a = a * a;
				out = rgba(255, (unsigned)(170.0f + 60.0f * a),
				           (unsigned)(90.0f * a), (unsigned)(255.0f * a));
				break;
			}

			case ATLAS_STAR: {
				float a = 1.0f - d * 1.8f;
				if (a < 0.0f)
					a = 0.0f;
				out = rgba(255, 255, 255, (unsigned)(255.0f * a));
				break;
			}

			default:
				out = rgba(255, 0, 255, 255);      // unmistakable "unpainted cell"
				break;
			}

			img[(cy + y) * ATLAS_W + (cx + x)] = out;
		}
	}
}

// Bakes the star field into the atlas's right-hand 256 x 256 square.
//
// starfieldBakeStars writes plain RGBA BYTES, because it is sim-side code that knows
// nothing about the PICA200 — so the result is transcribed here into the atlas's texel
// order rather than memcpy'd. The 256 KB staging buffer is allocated and freed inside
// this function: it exists for a few hundred microseconds at boot and putting it on the
// stack would blow the 32 KB main thread.
static bool paintStarTile(u32 *img)
{
	unsigned char *tile =
		(unsigned char *)linearAlloc(STAR_TILE_DIM * STAR_TILE_DIM * 4);
	if (!tile)
		return false;

	// Fixed seed, so the sky is the same in every build and a screenshot stays
	// comparable — the same reasoning as the spike's stars.
	starfieldBake(tile, STAR_TILE_DIM, STAR_COUNT, 0x51ACu);

	for (int y = 0; y < STAR_TILE_DIM; y++) {
		for (int x = 0; x < STAR_TILE_DIM; x++) {
			const unsigned char *t = &tile[(y * STAR_TILE_DIM + x) * 4];
			img[(ATLAS_STAR_Y + y) * ATLAS_W + (ATLAS_STAR_X + x)] =
				rgba(t[0], t[1], t[2], t[3]);
		}
	}

	linearFree(tile);
	return true;
}

// The part sprites (Phase 4.2) are the one region of the atlas that is NOT painted by
// code here. They come from tools/gen_atlas.py as raw RGBA8, embedded by bin2s, and are
// blitted in exactly as the star tile is.
//
// WHY A BLOB AND NOT A t3x: the conventional 3DS route would give the parts their own
// texture, and a second texture is the one thing this atlas exists to avoid — see the
// header. It also could not hold ATLAS_ATMO or the star tile, both of which are computed
// from constants that live in C. So the parts come to the atlas rather than the other way
// round. The cost is ATLAS_PARTS_BLOB_BYTES of .rodata, uncompressed because the
// alternative is a PNG decoder on a 268 MHz core.
//
// The blob is byte-order RGBA — the order gen_atlas.py writes and the order starfieldBake
// uses — so it is transcoded through rgba() rather than memcpy'd, for the same reason
// paintStarTile transcodes: GPU_RGBA8's u32 layout is a|b<<8|g<<16|r<<24, not r,g,b,a.
static void paintParts(u32 *img)
{
	const unsigned char *src = (const unsigned char *)parts_atlas_bin;

	for (int y = 0; y < ATLAS_PARTS_BLOB_H; y++) {
		for (int x = 0; x < ATLAS_PARTS_W; x++) {
			const unsigned char *t = &src[(y * ATLAS_PARTS_W + x) * 4];
			img[(ATLAS_PARTS_Y + y) * ATLAS_W + (ATLAS_PARTS_X + x)] =
				rgba(t[0], t[1], t[2], t[3]);
		}
	}
}

bool atlasInit(void)
{
	if (s_ready)
		return true;

	// bin2s reports the embedded size; the manifest states the size the generator
	// meant to emit. If someone edits data/parts_atlas.bin by hand, or re-runs the
	// generator without rebuilding the header, this catches it at boot instead of
	// letting paintParts walk off the end of .rodata.
	if (parts_atlas_bin_size != (size_t)ATLAS_PARTS_BLOB_BYTES)
		return false;

	// The linear scratch copy is freed before the function returns; only the tiled
	// texture survives, in VRAM.
	u32 *img = (u32 *)linearAlloc(ATLAS_W * ATLAS_H * sizeof(u32));
	if (!img)
		return false;

	memset(img, 0, ATLAS_W * ATLAS_H * sizeof(u32));
	for (int cell = 0; cell < ATLAS_CELL_COUNT; cell++)
		paintCell(img, cell);

	if (!paintStarTile(img)) {
		linearFree(img);
		return false;
	}

	paintParts(img);

	u32 *tiled = (u32 *)linearAlloc(ATLAS_W * ATLAS_H * sizeof(u32));
	if (!tiled) {
		linearFree(img);
		return false;
	}
	tileImage(img, tiled, ATLAS_W, ATLAS_H);

	if (!C3D_TexInit(&s_tex, ATLAS_W, ATLAS_H, GPU_RGBA8)) {
		linearFree(tiled);
		linearFree(img);
		return false;
	}

	C3D_TexUpload(&s_tex, tiled);

	// MAGNIFICATION samples NEAREST, deliberately. The part sprites are flat-shaded
	// pixel art at 16 texels/metre (gen_atlas.py, 2026-08-22 pass); bilinear smoothing
	// was smearing them to mush at exactly the zooms players play at — editor close-ups,
	// the pad, ascent. MAG covers every case where a sprite is bigger on screen than in
	// the texture, which is where blur lived.
	//
	// MINIFICATION stays LINEAR. Zoomed out, nearest sampling drops texels whole and a
	// distant craft shimmers and crawls as the camera pans; averaging is what keeps it
	// legible. Blur was never the complaint at this end.
	//
	// The cost of ONE shared texture: anything else drawn magnified — ATMO's density
	// column stretched across the sky, PLUME's radial falloff, fractional-scroll taps on
	// the star tile — also point-samples now and bands slightly where it used to glide.
	// That is accepted as part of the pixel-art look; the alternative is a second texture
	// bind per frame, and breaking the zero-texture-changes invariant in atlas.h is a
	// worse trade than banded haze.
	C3D_TexSetFilter(&s_tex, GPU_NEAREST, GPU_LINEAR);
	C3D_TexSetWrap(&s_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	linearFree(tiled);
	linearFree(img);

	s_ready = true;
	return true;
}

void atlasBind(void)
{
	C3D_TexBind(0, &s_tex);
}

void atlasExit(void)
{
	if (!s_ready)
		return;
	C3D_TexDelete(&s_tex);
	s_ready = false;
}

void atlasCellUV(int cell, float *u0, float *v0, float *u1, float *v1)
{
	// U and V scale differently: the atlas is 1024 x 256, so a 32 px cell is 1/32 of the
	// width and 1/8 of the height. Sharing one `step` between the axes was correct while
	// it was square and would silently stretch every cell now. Both are derived from
	// ATLAS_W / ATLAS_H rather than written out, which is why the texture has been able to
	// grow twice (128 -> 512 -> 1024) without this function being touched.
	const float insetU = 0.5f / (float)ATLAS_W;
	const float insetV = 0.5f / (float)ATLAS_H;
	const float stepU  = (float)ATLAS_CELL / (float)ATLAS_W;
	const float stepV  = (float)ATLAS_CELL / (float)ATLAS_H;

	const float cxf = (float)(cell % ATLAS_COLS) * stepU;
	const float cyf = (float)(cell / ATLAS_COLS) * stepV;

	// V CONVENTION — measured, not assumed.
	//
	// The first version of this function flipped V here as well as in tileImage. The
	// two flips cancelled the wrong way: every quad sampled the bottom half of the
	// atlas, which is memset to zero, so the whole scene modulated to transparent
	// black and the top screen rendered empty while the instrument happily reported
	// six draws and 3008 vertices. Two hours of "the geometry must be wrong" was
	// avoided by drawing the atlas full-screen and looking at it (2026-08-18).
	//
	// What that showed: with tileImage's flip in place, V maps DIRECTLY to the linear
	// image's rows, v=0 at the top row. So the quad's TOP edge takes the smaller V.
	*u0 = cxf + insetU;
	*u1 = cxf + stepU - insetU;
	*v0 = cyf + stepV - insetV;   // quad bottom edge -> cell's bottom row
	*v1 = cyf + insetV;           // quad top edge    -> cell's top row
}

int atlasSpriteIndex(const char *name)
{
	for (int i = 0; i < ATLAS_SPRITE_COUNT; i++)
		if (strcmp(atlas_sprites[i].name, name) == 0)
			return i;
	return -1;
}

void atlasSpriteUV(int sprite, float *u0, float *v0, float *u1, float *v1)
{
	const AtlasSprite *s = &atlas_sprites[sprite];

	// Half-texel inset, and the same V convention as atlasCellUV: v=0 is the linear
	// image's TOP row, so the quad's BOTTOM edge takes the LARGER v. The generator
	// leaves a 1-texel gap between sprites, which is what makes half a texel enough —
	// with an inset alone, a magnified bilinear tap at a sprite's edge could still
	// reach its neighbour.
	*u0 = ((float)s->x + 0.5f) / (float)ATLAS_W;
	*u1 = ((float)(s->x + s->w) - 0.5f) / (float)ATLAS_W;
	*v0 = ((float)(s->y + s->h) - 0.5f) / (float)ATLAS_H;
	*v1 = ((float)s->y + 0.5f) / (float)ATLAS_H;
}

void atlasSpriteSize(int sprite, float *w_m, float *h_m)
{
	// Metres, not texels — the caller is sizing a quad in world space and BRANDING's
	// scale rule is the only conversion there is. Returning texels here would put that
	// division at every call site.
	*w_m = (float)atlas_sprites[sprite].w / (float)ATLAS_TEXELS_PER_METRE;
	*h_m = (float)atlas_sprites[sprite].h / (float)ATLAS_TEXELS_PER_METRE;
}

void atlasStarTileUV(float *u0, float *v0, float *u1, float *v1)
{
	// Exact edges, no inset — see the header. The star tile is the RIGHTMOST square of the
	// atlas: since P18 that is x 768..1023 of 1024 and the full height, so u runs 0.75..1.0
	// and v the whole way. Read out of ATLAS_STAR_X, never written out, which is the whole
	// reason moving the tile 256 texels right was a one-constant change.
	*u0 = (float)ATLAS_STAR_X / (float)ATLAS_W;
	*u1 = (float)(ATLAS_STAR_X + STAR_TILE_DIM) / (float)ATLAS_W;

	// Same V convention as the cells: the quad's bottom edge takes the LARGER v, so a
	// tile-relative v of 0 (screen bottom) lands on the tile's bottom row.
	*v0 = (float)(ATLAS_STAR_Y + STAR_TILE_DIM) / (float)ATLAS_H;
	*v1 = (float)ATLAS_STAR_Y / (float)ATLAS_H;
}
