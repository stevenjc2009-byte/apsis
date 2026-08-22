// APSIS — the bitmap font runtime (Phase 10.5, crisp-text engine upgrade).
//
// A TTF-derived glyph sheet — consola.ttf rasterized by tools/gen_font.py into
// 16x24-TEXEL cells, uploaded once and sampled with GPU_NEAREST at FONT_SS texels per
// screen pixel. See BRANDING.md's "Font" section for why digits come first and
// gen_font.py's module docstring for how the sheet, data/font.bin and
// source/gen/font_glyphs.h are produced from one pass over one face so they cannot
// drift apart.
//
// ⚠ TEXT IS A SEPARATE TEXTURE FROM THE PART ATLAS. SAY WHY, AND SAY THE COST.
// -------------------------------------------------------------------------------
// source/gfx/atlas.h's whole design is ONE atlas bound once with zero texture changes
// per frame — the Phase 1 spike exists to prove exactly that. This file breaks that
// invariant on purpose rather than by accident, for one reason: the part atlas is built
// by a DIFFERENT generator (tools/gen_atlas.py) that already owns its own layout, its
// own painted cells and its own star tile, and folding a 95-glyph font grid into that
// atlas would mean two independently-evolving generators fighting over one shared
// rectangle — a change to either one risks silently shifting the other's UVs. A second,
// font-only texture keeps the two generators, and the two pieces of art they own, from
// ever needing to agree about layout.
//
// THE COST, PLAINLY: any screen that draws text needs its own bind (textBind) and
// its own C3D_DrawArrays call, separate from whatever atlasBind() covers that frame
// — a texture bind is a PICA200 pipeline state change, same reasoning as
// source/gfx/atlas.h's opening comment. That is one extra draw call per screen that
// has text on it, not one per glyph or one per string: textDraw only builds
// vertices, so every call for a given screen should be batched into ONE contiguous
// run of the vertex buffer and drawn with ONE C3D_DrawArrays after ONE textBind —
// interleaving a textDraw-emitted quad between two atlas-emitted quads would force a
// second, wasted bind in the middle of the atlas span.
//
// EVERY FUNCTION THAT WRITES VERTICES RETURNS THE COUNT IT WROTE and stops cleanly
// at `max` rather than emitting a partial glyph quad — same rule as uiDrawRect and
// partDrawBuild, for the same reason: half a glyph is a visible artefact and a
// missing one is an honest one.
//
// This file does not bind, draw or touch any other GPU state. It turns a C string
// into Vertex quads; the scene decides when and with what else to draw them.

#pragma once

#include <stdbool.h>

#include "gfx/vertex.h"

bool textInit(void);
void textExit(void);

// Binds the font texture. The caller is responsible for drawing every textDraw-
// emitted quad in the same span before binding anything else — see the note above.
void textBind(void);

// Writes up to `max` vertices for `s` and returns how many it wrote. Six vertices
// per glyph (one quad) for every byte in [FONT_ASCII_FIRST, FONT_ASCII_LAST] that owns
// ink; a space or a byte outside that range writes nothing and only advances the
// cursor by FONT_DEFAULT_ADV_PX, because there is no texel rect to draw from at all.
// Spacing is PROPORTIONAL now — each glyph advances by its own entry in the generated
// FONT_ADV_PX table (Consolas happens to be monospaced, so they are all 6 px today,
// but nothing here may assume it).
//
// `scale` maps to an INTEGER zoom (rounded to nearest, floored at 1) rather than being
// used raw: with GPU_NEAREST a fractional zoom lands each screen pixel on a shifting
// mix of glyph texels and stems shimmer along the string. Integral zooms reproduce the
// sheet's own pixels one-for-one — that pairing of nearest filtering with integer
// mapping IS the crisp-text design; see text.c's fontZoom() for the full argument.
//
// (x, y) is the TOP-LEFT of the line, +y DOWN — sim/uilayout's convention, same as
// gfx/uidraw.h's UiRect. `screen_h` is the height of the target being drawn to —
// same parameter, same name, same position in the argument list as uiDrawRect and
// uiDrawSprite take it — and is used for exactly the flip gfx/uidraw.c's toGpu()
// does: the GPU is set up with Mtx_OrthoTilt(0..W, 0..H), origin bottom-left, +y up,
// and something has to convert between that and the layout's top-left/+y-down
// convention. uidraw.c is where that flip lives for rectangles and sprites; this is
// where it lives for text, for the same reason uidraw.c gives for owning it: it is
// the boundary between layout above and vertices below, and a flip anywhere else
// would be a flip in two places.
//
// (cr, cg, cb, ca) tints every glyph's vertex colour; the sheet itself carries no
// colour, only white ink coverage, the same convention source/gfx/atlas.c's
// ATLAS_STAR and ATLAS_PLUME cells use.
int textDraw(const char *s, float x, float y, float scale, int screen_h,
             float cr, float cg, float cb, float ca,
             Vertex *out, int max);

// The width `s` would occupy at `scale`, in pixels — summed from the SAME per-glyph
// advance table textDraw steps its pen by, so layout maths and drawn geometry cannot
// disagree about where a string ends. Counts every byte of `s`, including spaces,
// each at its table advance (out-of-range bytes at FONT_DEFAULT_ADV_PX).
float textWidth(const char *s, float scale);

// The height one line occupies at `scale`, in pixels — FONT_LINE_PX * zoom, where
// FONT_LINE_PX comes from the generated manifest (12 px: the sheet cell divided by
// FONT_SS). Rounded the same way every other pixel-space caller in this project
// rounds: not at all until the final int cast, so a caller stacking N lines can
// multiply this rather than accumulate N roundings.
int textHeight(float scale);
