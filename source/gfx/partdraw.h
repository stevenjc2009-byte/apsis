// APSIS — part sprite batching (Phase 4.2, culling ledger C19).
//
// C19: *"All part art in a single texture atlas so the whole rocket is one batched
// draw."* The atlas half of that is source/gfx/atlas.h and tools/gen_atlas.py. This is
// the other half: every part of a craft becomes six vertices in ONE contiguous run of the
// shared vertex buffer, submitted with a single C3D_DrawArrays.
//
// WHY A SEPARATE MODULE AND NOT A LOOP IN world.c
//
// Because the same batch is needed in at least three places that are not each other: the
// flight scene (Phase 4), the build editor (Phase 7, which is the project's highest
// performance risk precisely because it draws loose parts), and the map view (Phase 6,
// where C2 collapses the whole craft to one quad and this builder is what it replaces).
// Writing it as a loop inside worldDraw would mean writing it three times.
//
// WHY IT EMITS TRIANGLES, NOT A STRIP
//
// A strip would save two vertices per part, and would need a degenerate pair between
// every pair of parts to break the strip — which costs the two it saved and makes the
// vertex count depend on the part count in a way that is easy to get wrong. Six vertices
// per part, one primitive type, one draw.
//
// WHAT IS DELIBERATELY NOT HERE
//
// **No sub-pixel reject.** 4.7 added the off-screen reject (C1) — a part whose
// circumscribed circle cannot touch the screen now returns before its six vertices are
// written, using the shared `viewportAccepts` in sim/viewport.h. What it still does NOT
// do is throw away a part that is on screen but smaller than a pixel: that is C3, it
// belongs to Phase 6, and it cannot land before the map-icon promotion that has to come
// with it — a rocket that vanishes at map zoom instead of becoming a dot is a missing
// feature, not a cull.
//
// `partDrawBuild` returning the vertex count is what makes the reject provable: with the
// craft off screen the count must fall by six per part, and the caller reports it.
//
// **No z-order.** Parts are drawn in the order given. The renderer has no depth buffer
// (see gfx/screen.h), so the caller's order IS the layering, and the craft is the thing
// that knows which part is in front.

#pragma once

#include "gfx/vertex.h"
#include "sim/camera.h"
#include "sim/vec2.h"
#include "sim/wvec2.h"

// One part to draw. The sprite index comes from atlasSpriteIndex() at load time, not per
// frame — the lookup is a strcmp over the manifest and has no business in a frame.
//
// `offset` and `rot` are in CRAFT space: the offset of the part's centre from the craft's
// origin in metres, and the part's own rotation relative to the craft (zero for anything
// rigidly attached, which at Phase 4 is everything). The craft's own position and
// rotation are passed once to partDrawBuild rather than baked into every instance,
// because a welded craft is one body with one transform — that is the Phase 5 insight
// and this signature is shaped to it.
typedef struct {
	int   sprite;
	vec2  offset;
	float rot;
	float r, g, b, a;   // tint, modulated with the texture. 1,1,1,1 for unlit art.

	// P18. Non-zero draws the sprite MIRRORED about its own local Y axis — the render half
	// of craft.h's `flip` bit, which steve's flip button toggles (sim/placement.h). It is
	// done by swapping the quad's u0 and u1, so it costs nothing per frame and, crucially,
	// mirrors about the SPRITE'S OWN CENTRE — the same axis partHullPoint mirrors the
	// collision hull about. If these two ever disagree the art stops describing the object.
	//
	// LAST FIELD ON PURPOSE. world.c's rebuildDrawLists builds a PartSprite from a
	// POSITIONAL initialiser, so appending is the one change that cannot silently shift a
	// tint into a rotation. It also means an omitted field is zero, and zero is "not
	// flipped", which is the right default for every caller that has no craft behind it
	// (the browser ghost, the leg preview).
	int   flip;
} PartSprite;

// Six vertices per part appended to `out`, in screen pixels with the origin at the
// BOTTOM-LEFT — the coordinate space Mtx_OrthoTilt(0..W, 0..H) expects, matching what
// world.c's toScreenX/toScreenY produce.
//
// `origin` is the craft's position in the planet frame and `cam` supplies the floating
// origin, so a craft a hundred kilometres from the camera never has its position
// evaluated in float.
//
// Returns the number of vertices written, which is 6 * the number of parts that fitted.
// It stops cleanly at `max` rather than truncating a part into three vertices — half a
// triangle is a visible artefact, and a missing part is at least an honest one.
int partDrawBuild(const PartSprite *parts, int count,
                  wvec2 origin, float rot,
                  const Camera *cam, int screen_w, int screen_h,
                  Vertex *out, int max);
