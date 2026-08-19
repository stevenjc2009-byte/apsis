// APSIS — the exhaust plume's SHAPE. Phase 4.6, constraint C12.
//
// C12: *"Engine plumes are ONE quad each, scaled by throttle and ambient pressure.
// Culled off-screen and below a throttle threshold."* This header is the sizing law and
// the two culls; source/gfx/plumedraw.h is the six vertices that come out of it.
//
// WHY THE LAW IS HERE AND THE QUAD IS NOT
//
// The same split sim/craft.h and gfx/partdraw.h already use, for the same reason: the
// arithmetic that decides how long a flame is can be tested on the PC against numbers
// written down by hand, and a plume that is twice as long as it should be is then a red
// assertion instead of something to squint at on a 3.0-inch screen. `Makefile.host`
// builds `source/sim/*.c` and nothing else, so a law that lives in gfx/ is a law with no
// tests.
//
// WHY ONE QUAD IS ENOUGH
//
// Six vertices per engine, textured with the atlas's ATLAS_PLUME cell — a soft radial
// falloff whose alpha is `(1-d)^2` and whose colour is already the orange-to-yellow ramp
// (see gfx/atlas.c). Stretching that one cell along the nozzle axis gives a soft-edged
// flare with no hard boundary anywhere, which is the whole visual job. A particle system
// would be tens of quads per engine per frame on a 268 MHz core, and Phase 5 puts up to
// eight engines on a craft. C12 is not a stylistic preference; it is the budget.
//
// WHAT AMBIENT PRESSURE ACTUALLY DOES TO A PLUME
//
// At sea level the atmosphere confines the exhaust into a short, narrow, well-defined
// cone. In vacuum there is nothing to confine it and the plume expands enormously —
// this is the visible signature of altitude in every real launch video and the thing
// Spaceflight Simulator gets right. So both the length and the width grow as the
// density falls, and the growth is driven by the SAME normalised density (0..1) that
// `sim/engine.h` already uses to interpolate ISP. One atmosphere, one number, two
// consumers — the plume cannot disagree with the thrust about what altitude it is at.
//
// WHAT IT IS NOT
//
// No flicker, no soot, no shock diamonds, no colour change with altitude. The tint is
// the texture's own and does not vary. Those belong to Phase 10 (identity, art, audio),
// and inventing the game's look here would be deciding something nobody has asked for.

#pragma once

#include <stdbool.h>

#include "sim/vec2.h"

// Below this throttle nothing is emitted at all. 2% of a 120 kN engine is 2.4 kN, which
// at any zoom the game supports is a flame under a pixel long — and a sub-pixel quad
// costs exactly the same six vertices and the same fillrate blend as a full one. This is
// the cheaper half of C12's culling: it is a float compare, and it removes the geometry
// before any of the projection work happens.
#define PLUME_MIN_THROTTLE 0.02f

// Length at full throttle, in NOZZLE WIDTHS, at sea level and in vacuum. The small
// engine's nozzle is 2.0 m across, so its flame runs 4 m at the pad and 8 m in space
// against a 1.5 m tall engine and a 4 m tank — visibly a flame, never longer than the
// rocket. Quoted as a ratio rather than in metres so a 6 m first stage does not need a
// second constant.
#define PLUME_LEN_SL  2.0f
#define PLUME_LEN_VAC 4.0f

// How much wider the plume gets in vacuum, as a multiple of the nozzle width. Under the
// length growth, so a vacuum plume is a long flare and not a ball.
#define PLUME_WIDE_VAC 1.8f

// How far the quad is slid UP past the nozzle exit, as a fraction of its own length.
//
// This is not a fudge, it is the ATLAS_PLUME cell's alpha being what it is: the falloff
// is `(1-d)^2` about the cell's CENTRE, so alpha is zero at the quad's own edge and the
// visible flame is the middle of it. Anchoring the quad's top edge exactly on the nozzle
// therefore drew a detached blob hanging about two metres below the engine with clear sky
// between — which is what the first 4.6 device run showed and is the reason this constant
// exists.
//
// Sliding the quad up by a quarter of its length puts the fade-in INSIDE the engine, and
// the engine draws over it because gfx/plumedraw.h emits plumes before parts. A quarter,
// not a half: at a half the bright core sits inside the bell and the flame reads as
// short. The engine is 1.5 m tall and a sea-level flame is 4 m, so 1 m of overlap is
// comfortably hidden.
#define PLUME_MOUNT_OVERLAP 0.25f

// The plume as a rectangle hanging off the nozzle exit, in part metres.
//
// `length` runs along the engine's local -Y (the direction thrust points, see
// sim/part.h's note on `engine_node`); `width` is across it. `alpha` multiplies the
// texture's own falloff. When `visible` is false the other three are zero and the caller
// must emit nothing — not a degenerate quad, which still costs six vertices.
typedef struct {
	float length;
	float width;
	float alpha;
	bool  visible;
} PlumeShape;

// The sizing law. `nozzle_width` is the engine part's width in metres, `throttle` is
// 0..1, and `density_norm` is the ambient density normalised to 1 at the reference
// radius and 0 above the atmosphere — exactly what `atmosphereDensity` returns and what
// `sim/engine.h` is already given.
//
// Out-of-range inputs are clamped rather than rejected: this is called from a draw path
// where returning an error has nowhere to go, and a throttle of 1.2 from a future
// afterburner should give the longest flame, not a NaN.
PlumeShape plumeShape(float nozzle_width, float throttle, float density_norm);

// The off-screen half of C12 is NOT here. 4.6 wrote it as `plumeOnScreen` in this header
// because a plume was the only thing that needed it; 4.7 needed the identical test for
// parts, so it moved to sim/viewport.h — `viewportAccepts`. Two copies of a screen-rect
// predicate is how a flame ends up culling a frame before or after the rocket it belongs
// to. The tests moved with it, to tests/test_viewport.c.
