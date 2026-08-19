// APSIS — flat UI quads for the bottom screen. Phase 7.1, the device half of the editor's
// palette.
//
// WHAT THIS IS FOR, AND WHY IT IS NOT gfx/partdraw.h
//
// partdraw takes a craft — parts at metre offsets, a body transform, a camera with a
// floating origin — and turns it into screen pixels. That is the right module for the
// build canvas on the TOP screen and 7.1 uses it there. It is the wrong one for a
// palette, where there is no craft, no camera and no metres: a palette cell is a
// rectangle in screen pixels and a sprite stretched to fit it.
//
// THE Y FLIP LIVES HERE, ONCE.
//
// sim/uilayout.h works in the touch panel's coordinates — origin top left, +y down —
// because the hit test cannot afford a conversion. The GPU is set up with
// Mtx_OrthoTilt(0..W, 0..H), origin bottom left, +y up, which is what every other
// emitter in the project produces. Something has to flip, and it is this file, because
// this file is the boundary: everything above it is layout and everything below it is
// vertices. A flip anywhere else would be a flip in two places eventually.
//
// EVERY FUNCTION RETURNS THE VERTEX COUNT IT WROTE and stops cleanly at `max` rather
// than emitting a partial quad — same rule as partDrawBuild, for the same reason: half a
// triangle is a visible artefact and a missing cell is an honest one.

#pragma once

#include "gfx/vertex.h"
#include "sim/uilayout.h"

// A filled rectangle in the flat white atlas cell, tinted by the vertex colour. Six
// vertices.
//
// `screen_h` is the height of the target being drawn to — the flip needs it, and passing
// it beats a compile-time constant because the two screens are different sizes and this
// module has no business knowing which one it is on.
int uiDrawRect(const UiRect *r, int screen_h,
               float cr, float cg, float cb, float ca,
               Vertex *out, int max);

// A rectangular outline as four filled bars, `thick` pixels wide, drawn INSIDE `r`.
// 24 vertices. Inside rather than centred on the edge so that an outline on a cell at
// the panel's edge cannot spill onto whatever is next to it.
int uiDrawOutline(const UiRect *r, float thick, int screen_h,
                  float cr, float cg, float cb, float ca,
                  Vertex *out, int max);

// A part sprite fitted into `r` with `pad` pixels of margin, PRESERVING ITS ASPECT
// RATIO and centred in what is left. Six vertices.
//
// Aspect is preserved because the parts are not square and stretching them would make a
// tank and a decoupler — which differ mostly in proportion — look like the same object
// at different sizes. The sprite's true proportions come from atlasSpriteSize, so a
// part resized in data/parts.txt is drawn correctly here without anything being
// restated.
int uiDrawSprite(const UiRect *r, float pad, int sprite, int screen_h,
                 float cr, float cg, float cb, float ca,
                 Vertex *out, int max);
