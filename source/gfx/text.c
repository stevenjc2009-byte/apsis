#include "gfx/text.h"

#include <math.h>
#include <string.h>

#include <3ds.h>
#include <citro3d.h>

#include "gen/font_glyphs.h"
#include "font_bin.h"

// The generator and this file have to agree about the shape of the sheet, and the two
// copies of that agreement live in different languages — same reasoning as atlas.c's
// own _Static_assert block against atlas_uv.h. A disagreement is a COMPILE error here
// rather than a font drawn out of its own texture at run time.
//
// The design cell is exactly SS texels per screen pixel in both axes — that pairing is
// the whole crispness contract: every coordinate gen_font.py emits is an EVEN texel
// count, so a quad drawn at integer zoom maps sheet texels onto screen pixels
// one-for-one and GPU_NEAREST has nothing to average.
_Static_assert(FONT_GLYPH_COUNT <= FONT_GRID_COLS * FONT_GRID_ROWS,
               "glyph table does not fit the sheet's cell grid");
_Static_assert(FONT_BLOB_W <= FONT_SHEET_W, "the font blob is wider than its sheet texture");
_Static_assert(FONT_BLOB_H <= FONT_SHEET_H, "the font blob is taller than its sheet texture");
_Static_assert(FONT_CELL_W * FONT_SS == FONT_TEXEL_W && FONT_CELL_H * FONT_SS == FONT_TEXEL_H,
               "gen_font.py's design cell and texel cell disagree about SS");

static C3D_Tex s_tex;
static bool    s_ready;

// ---------------------------------------------------------------------------
// PICA200 texture tiling — DUPLICATED from source/gfx/atlas.c, not shared with it.
//
// atlas.c's mortonIndex/tileImage/rgba are `static`, i.e. file-private, and this file
// is not allowed to change atlas.c to export them (font.h/.c own exactly themselves —
// see PLAN.md 10.5's brief). The alternative — a new shared gfx/tiling.h both files
// include — would be a real improvement, but it touches atlas.c's includes and is
// therefore also out of scope here; it is a fair follow-up, not a silent workaround.
// Until then this is the same three functions, doing the same thing, for the same
// documented reason: the PICA200 does not read textures in scanline order, a texture
// is 8x8 tiles in Morton (Z-order) sequence within each tile, and texel row 0 of the
// tiled data is the BOTTOM of the image, so a straight copy renders upside down.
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
// little-endian u32 that is a | b<<8 | g<<16 | r<<24 — see gfx/atlas.c's rgba() for
// the full trap this guards against (blue rockets, here it would be blue glyphs).
static inline u32 rgba(unsigned r, unsigned g, unsigned b, unsigned a)
{
	return (u32)a | ((u32)b << 8) | ((u32)g << 16) | ((u32)r << 24);
}

// Blits font_bin — raw RGBA8, top-row-first, the SAME encoding gen_font.py writes to
// data/font.bin — into the top-left corner of the linear canvas, transcoding into
// GPU_RGBA8's byte order via rgba(), exactly as atlas.c's paintParts does for the part
// sprites.
static void paintFontBlob(u32 *img)
{
	const unsigned char *src = (const unsigned char *)font_bin;

	for (int y = 0; y < FONT_BLOB_H; y++) {
		for (int x = 0; x < FONT_BLOB_W; x++) {
			const unsigned char *t = &src[(y * FONT_BLOB_W + x) * 4];
			img[y * FONT_SHEET_W + x] = rgba(t[0], t[1], t[2], t[3]);
		}
	}
}

bool textInit(void)
{
	if (s_ready)
		return true;

	// bin2s reports the embedded size; the manifest states the size the generator
	// meant to emit. Same guard as atlasInit against parts_atlas_bin_size: catches a
	// hand-edited data/font.bin or a stale font_glyphs.h at boot instead of letting
	// paintFontBlob walk off the end of .rodata.
	if (font_bin_size != (size_t)FONT_BLOB_BYTES)
		return false;

	// The linear scratch copy is freed before the function returns; only the tiled
	// texture survives, in VRAM — same shape as atlasInit.
	u32 *img = (u32 *)linearAlloc(FONT_SHEET_W * FONT_SHEET_H * sizeof(u32));
	if (!img)
		return false;

	memset(img, 0, FONT_SHEET_W * FONT_SHEET_H * sizeof(u32));
	paintFontBlob(img);

	u32 *tiled = (u32 *)linearAlloc(FONT_SHEET_W * FONT_SHEET_H * sizeof(u32));
	if (!tiled) {
		linearFree(img);
		return false;
	}
	tileImage(img, tiled, FONT_SHEET_W, FONT_SHEET_H);

	if (!C3D_TexInit(&s_tex, FONT_SHEET_W, FONT_SHEET_H, GPU_RGBA8)) {
		linearFree(tiled);
		linearFree(img);
		return false;
	}

	C3D_TexUpload(&s_tex, tiled);

	// GPU_NEAREST, not the GPU_LINEAR the old font used — THE point of the crisp-text
	// upgrade. The sheet is rasterized at FONT_SS texels per screen pixel and every
	// emitted advance and UV edge is an even texel count, so a glyph quad drawn at an
	// integer zoom covers a whole number of screen pixels whose corners fall on texel
	// boundaries: nearest sampling then reproduces the sheet's own pixels one-for-one.
	// Linear filtering here is what smeared the old 1-bit font whenever a centred
	// string landed on a half-pixel x, and smoothing is exactly what this upgrade
	// exists to delete.
	C3D_TexSetFilter(&s_tex, GPU_NEAREST, GPU_NEAREST);
	C3D_TexSetWrap(&s_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);

	linearFree(tiled);
	linearFree(img);

	s_ready = true;
	return true;
}

void textExit(void)
{
	if (!s_ready)
		return;
	C3D_TexDelete(&s_tex);
	s_ready = false;
}

void textBind(void)
{
	C3D_TexBind(0, &s_tex);
}

// The integer zoom `scale` means. Fractional zooms are refused on purpose, not clamped
// into existence: with GPU_NEAREST a fractional-scale quad lands each screen pixel on a
// shifting mix of glyph texels, so stems thicken and thin along the string — shimmer
// baked into the render. Every caller in this project passes an integral scale anyway
// (1, 2 or 3); rounding those is identity, and anything else gets snapped to the nearest
// honest magnification rather than rendered dishonestly. Floors below 1 are clamped up:
// a zero-or-negative zoom would draw nothing and report success, which is a lie.
static int fontZoom(float scale)
{
	// P24-style hardening (2026-09) — `isfinite` guard BEFORE the cast, not after. A NaN
	// scale would previously reach `(int)(scale + 0.5f)` untouched: casting a non-finite
	// float to int is undefined behaviour on ARM, and unlike x/y two guards up in
	// textDraw, the garbage int this produces is NOT reliably caught by the `z < 1` clamp
	// below — that clamp only saves callers from a garbage value that HAPPENS to land
	// negative or zero. A garbage positive value (e.g. a stray huge zoom) sails through
	// unclamped and every glyph on the line comes out at that magnification, which is a
	// visibly corrupt HUD/menu rather than a missing one.
	//
	// Audited every call site the same way vertexPackRGBA's NaN guard was (gfx/vertex.h):
	// every caller in this project passes a named compile-time scale constant (MENU_SCALE,
	// HINT_SCALE, WORDMARK_SCALE, etc.) or a literal 1/2/3, so nothing today can deliver a
	// NaN here. This is hardening against the defect class, not a fix for an observed bug —
	// same status as vertex.h's guard, and added for the same reason: silent UB in a
	// primitive every screen in the game calls is worth closing even unreached, because the
	// next caller to break this contract will not know to re-derive it.
	//
	// Clamped to 1 (the same floor `z < 1` already enforces) rather than returning 0 or
	// asserting: a text call that draws at the smallest honest size is recoverable and
	// visible; refusing to draw at all would just turn a bad scale into a bad string, which
	// textDraw's own isfinite(x)/isfinite(y) guard already treats as the worse outcome.
	if (!isfinite(scale))
		return 1;

	int z = (int)(scale + 0.5f);
	if (z < 1)
		z = 1;
	return z;
}

// One quad, six vertices, already in GPU space. Duplicated from gfx/uidraw.c's own
// file-static quad() for the same reason the tiling helpers above are duplicated —
// this file owns exactly itself — and it exists here for the same reason it exists
// there: so the winding and the vertex order exist in exactly one place within this
// file, rather than being written out at every call site.
static int quad(float x0, float y0, float x1, float y1,
                float u0, float v0, float u1, float v1,
                u32 col, Vertex *out, int max)
{
	if (max < 6)
		return 0;

	out[0].x = x0; out[0].y = y0; out[0].u = u0; out[0].v = v0; out[0].colour = col;
	out[1].x = x1; out[1].y = y0; out[1].u = u1; out[1].v = v0; out[1].colour = col;
	out[2].x = x1; out[2].y = y1; out[2].u = u1; out[2].v = v1; out[2].colour = col;

	out[3].x = x0; out[3].y = y0; out[3].u = u0; out[3].v = v0; out[3].colour = col;
	out[4].x = x1; out[4].y = y1; out[4].u = u1; out[4].v = v1; out[4].colour = col;
	out[5].x = x0; out[5].y = y1; out[5].u = u0; out[5].v = v1; out[5].colour = col;

	return 6;
}

int textDraw(const char *s, float x, float y, float scale, int screen_h,
             float cr, float cg, float cb, float ca,
             Vertex *out, int max)
{
	// P24, wave 7 — REFUSE TO DRAW ON A NON-FINITE PEN POSITION, rather than substitute
	// something in its place. `x >= 0.0f` below is false for a NaN, so a NaN x/y used to
	// take the `-0.5f` branch and then get cast to int at line ~216 — undefined behaviour
	// on ARM, not a trap, so the fallout was a garbage pixel position rather than a crash.
	// Refusing is the right call over clamping to (0,0) or the screen centre: a caption
	// silently drawn in the wrong place reads to the player as correct information in the
	// wrong spot, which is worse than a caption that is simply missing — a blank string is
	// at least visibly incomplete, and the caller's own logic (whatever produced the NaN)
	// is the thing that actually needs fixing, not this primitive's presentation of it.
	if (!isfinite(x) || !isfinite(y))
		return 0;

	const u32 col = vertexPackRGBA(cr, cg, cb, ca);
	const int z   = fontZoom(scale);

	// SNAP THE PEN TO A WHOLE PIXEL. Added 2026-08-24, and it is the second half of the
	// same contract fontZoom() enforces: nearest sampling reproduces the sheet's texels
	// one-for-one only if a quad's edges land on pixel boundaries, and an integer zoom
	// guarantees that only for an integer ORIGIN. Callers that centre a string — every
	// menu in the project — compute x as (width - textWidth(s)) * 0.5f, which is a half
	// pixel whenever the two widths differ by an odd number, and a half-pixel quad puts
	// every glyph edge in the middle of a screen pixel. That is a blur no amount of sheet
	// resolution can fix, and it MOVES as the string changes, which is why it reads as
	// shimmer rather than as softness.
	//
	// Rounded rather than truncated so a centred string stays centred to the nearest
	// pixel instead of always drifting left, and done HERE rather than at forty call
	// sites so there is exactly one place it can be true.
	x = (float)(int)(x + (x >= 0.0f ? 0.5f : -0.5f));
	y = (float)(int)(y + (y >= 0.0f ? 0.5f : -0.5f));

	// One glyph's on-screen box: its OWN advance wide — proportional spacing comes
	// straight from the generated table, no per-font special case here — and one line
	// tall. Both dimensions are integer pixels by construction (gen_font.py emits even
	// texel counts divided by FONT_SS), which is what keeps every quad edge on a pixel
	// boundary once x itself is pixel-aligned.
	const float lh = (float)(FONT_LINE_PX * z);

	// The flip, once per line rather than once per glyph — every glyph on this line
	// shares the same top and bottom, only x moves. Same maths as gfx/uidraw.c's
	// toGpu(): a layout rect's TOP edge is the GPU's larger y.
	const float gy1 = (float)screen_h - y;          // the line's top
	const float gy0 = gy1 - lh;                     // the line's bottom

	int n = 0;
	float cursorX = x;

	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		const int code = (int)*p;

		if (code < FONT_ASCII_FIRST || code > FONT_ASCII_LAST) {
			cursorX += (float)(FONT_DEFAULT_ADV_PX * z);
			continue;
		}

		const int idx = code - FONT_ASCII_FIRST;

		// A blank glyph (the space, and any slot the face leaves empty) advances the
		// cursor and writes nothing — there is no texel rect to draw from. This is the
		// ONLY skip: every other code in range owns a real UV rect in the manifest.
		if (FONT_U0[idx] == FONT_U1[idx]) {
			cursorX += (float)(FONT_ADV_PX[idx] * z);
			continue;
		}

		const int cw = (int)FONT_ADV_PX[idx] * z;
		const float gx0 = cursorX;
		const float gx1 = cursorX + cw;

		// V0/V1 arrive pre-oriented from gen/font_glyphs.h: V0 (numerically larger —
		// tileImage's flip puts v=0 at the image's TOP row) pairs with this quad's
		// BOTTOM vertex, V1 with its top. Measured once in the generator and inherited
		// here rather than re-derived, the same way the old glyphUV()'s convention was.
		const int wrote = quad(gx0, gy0, gx1, gy1,
		                       FONT_U0[idx], FONT_V0[idx], FONT_U1[idx], FONT_V1[idx],
		                       col, out + n, max - n);
		if (!wrote)
			return n;
		n += wrote;
		cursorX += gx1 - gx0;
	}

	return n;
}

float textWidth(const char *s, float scale)
{
	// Summed from the SAME table textDraw steps the pen by — the width a string will
	// occupy and the path its quads take cannot disagree, because they are literally
	// the same numbers. Out-of-range bytes cost FONT_DEFAULT_ADV_PX, exactly as they do
	// inside textDraw's loop.
	const int z = fontZoom(scale);
	int px = 0;

	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		const int code = (int)*p;
		if (code < FONT_ASCII_FIRST || code > FONT_ASCII_LAST)
			px += FONT_DEFAULT_ADV_PX;
		else
			px += FONT_ADV_PX[code - FONT_ASCII_FIRST];
	}

	return (float)(px * z);
}

int textHeight(float scale)
{
	// FONT_LINE_PX is the sheet cell divided by FONT_SS, set once by the generator —
	// the single place the old 8 px line height grew to 12 when the sheet went to a
	// 16x24-texel cell. Rounded the same way every other pixel-space caller in this
	// project rounds: not at all until the final int cast, so a caller stacking N lines
	// can multiply this rather than accumulate N roundings.
	return FONT_LINE_PX * fontZoom(scale);
}
