#include "gfx/text.h"

#include <string.h>

#include <3ds.h>
#include <citro3d.h>

#include "gen/font_uv.h"
#include "font_bin.h"

// The generator and this file have to agree about the shape of the sheet, and the two
// copies of that agreement live in different languages — same reasoning as atlas.c's
// own _Static_assert block against atlas_uv.h. A disagreement is a COMPILE error here
// rather than a font drawn out of its own texture at run time.
_Static_assert(FONT_GLYPH_COUNT == FONT_GRID_COLS * FONT_GRID_ROWS,
               "gen_font.py and font_uv.h disagree about the grid's shape");
_Static_assert(FONT_BLOB_W <= FONT_SHEET_W, "the font blob is wider than its sheet texture");
_Static_assert(FONT_BLOB_H <= FONT_SHEET_H, "the font blob is taller than its sheet texture");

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

// Blits font_bin — raw RGBA8, top-row-first, the SAME encoding gen_atlas.py's
// compose() writes to data/parts_atlas.bin — into the top-left corner of the linear
// canvas, transcoding into GPU_RGBA8's byte order via rgba(), exactly as atlas.c's
// paintParts does for the part sprites.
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
	// hand-edited data/font.bin or a stale font_uv.h at boot instead of letting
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
	C3D_TexSetFilter(&s_tex, GPU_LINEAR, GPU_LINEAR);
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

// One glyph's UV rectangle, by grid index — no search, ever (see gen_font.py's
// module docstring). Half-texel inset, same convention as atlasCellUV, even though
// this font's cells already carry their own transparent spacing column/row: a
// magnified bilinear tap at a cell's edge could still reach the texel just past it,
// and the inset is what makes that impossible regardless of how the cell was packed.
static void glyphUV(int index, float *u0, float *v0, float *u1, float *v1)
{
	const float insetU = 0.5f / (float)FONT_SHEET_W;
	const float insetV = 0.5f / (float)FONT_SHEET_H;
	const float stepU  = (float)FONT_CELL_W / (float)FONT_SHEET_W;
	const float stepV  = (float)FONT_CELL_H / (float)FONT_SHEET_H;

	const float cxf = (float)(index % FONT_GRID_COLS) * stepU;
	const float cyf = (float)(index / FONT_GRID_COLS) * stepV;

	// Same V convention as atlasCellUV, measured there and inherited here rather
	// than re-derived: tileImage's flip means V maps DIRECTLY to the linear image's
	// rows, v=0 at the top row, so the quad's TOP edge takes the smaller V.
	*u0 = cxf + insetU;
	*u1 = cxf + stepU - insetU;
	*v0 = cyf + stepV - insetV;   // quad bottom edge -> cell's bottom row
	*v1 = cyf + insetV;           // quad top edge    -> cell's top row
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
	const u32 col   = vertexPackRGBA(cr, cg, cb, ca);
	const float cw  = (float)FONT_CELL_W * scale;
	const float ch  = (float)FONT_CELL_H * scale;

	// The flip, once per line rather than once per glyph — every glyph on this line
	// shares the same top and bottom, only x moves. Same maths as gfx/uidraw.c's
	// toGpu(): a layout rect's TOP edge is the GPU's larger y.
	const float gy1 = (float)screen_h - y;          // the line's top
	const float gy0 = (float)screen_h - (y + ch);   // the line's bottom

	int n = 0;
	float cursorX = x;

	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		const int code = (int)*p;

		if (code == ' ' || code < FONT_ASCII_FIRST || code > FONT_ASCII_LAST) {
			cursorX += cw;
			continue;
		}

		float u0, v0, u1, v1;
		glyphUV(code - FONT_ASCII_FIRST, &u0, &v0, &u1, &v1);

		const float gx0 = cursorX;
		const float gx1 = cursorX + cw;

		const int wrote = quad(gx0, gy0, gx1, gy1, u0, v0, u1, v1,
		                        col, out + n, max - n);
		if (!wrote)
			return n;
		n += wrote;
		cursorX += cw;
	}

	return n;
}

float textWidth(const char *s, float scale)
{
	return (float)strlen(s) * (float)FONT_CELL_W * scale;
}

int textHeight(float scale)
{
	return (int)((float)FONT_CELL_H * scale);
}
