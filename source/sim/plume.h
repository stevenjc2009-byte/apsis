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

// ======================================================================================
// P20 — THE FLAME REDO
// ======================================================================================
//
// steve, 2026-08-24: *"make sure that's also a proper redo of flame for the engine"*, in
// the same breath as *"I want you to refine the models so it looks more like space flight
// simulators models in the sense that the engine's not just some triangle"*.
//
// The paragraph at the top of this file that says "no flicker, no soot, no shock diamonds"
// and calls those Phase 10's business was right when it was written and is now out of
// date: nobody had asked. Somebody has asked. It is left in place above rather than
// deleted because it still records WHY the single quad was the right first answer, and
// the budget argument it makes is the reason this redo is four quads and not forty.
//
// WHAT A REAL ROCKET FLAME LOOKS LIKE, AND WHAT OF THAT IS AFFORDABLE
// --------------------------------------------------------------------
// Three things separate a photograph of a rocket from an orange smear:
//
//   1. A WHITE-HOT CORE. The exhaust is hottest and densest right at the throat and
//      cools outward and downward. A single flat-tinted flare has no core, which is why
//      the old plume read as a blob of light rather than as fire. This is the single
//      biggest improvement here and it costs ONE extra quad.
//   2. SHOCK DIAMONDS. An over-expanded nozzle in thick air produces a row of bright
//      compression nodes down the jet. They exist at sea level and vanish as the air
//      thins, which makes them a free altitude cue on top of the length/width cue the
//      original law already had. Two quads, and only in dense air at real throttle.
//   3. FLICKER. A flame that is exactly the same size on two consecutive frames reads as
//      a decal. Real combustion breathes. This costs no geometry at all.
//
// Not done, deliberately: soot, smoke trails, ground-plume deflection, per-propellant
// colour. Those are particles or extra passes, and C12's budget argument is still true —
// 268 MHz, up to eight engines, and a fill-rate-bound blend for every texel of every one.
//
// WHY THE CORE AND THE DIAMONDS SAMPLE ATLAS_STAR AND NOT ATLAS_PLUME
// --------------------------------------------------------------------
// The TexEnv is GPU_MODULATE, so a quad's vertex colour can only ever DARKEN the cell it
// samples. ATLAS_PLUME is painted (255, 170..230, 0..90) — a warm orange-yellow with no
// blue in it at all — so no tint applied to that cell can produce a white-hot core; the
// arithmetic simply cannot get there. ATLAS_STAR is painted pure white with a tighter
// radial falloff (`1 - 1.8d` against the plume's `(1-d)^2`), which is both the colour
// this needs and the sharper profile a core wants. Reusing it costs nothing: no new atlas
// cell, no repack, no change to gfx/atlas.c, and therefore no risk to the part sprites.
//
// NO CLOCK OF ITS OWN
// --------------------
// The flicker is driven by a time IN SECONDS handed in by the caller, exactly as
// sim/explosion.h advances by the dt it is given, so the whole law stays a pure function
// and a test can walk a flame through a second of flicker in a loop. `phase` offsets one
// engine from another so an eight-engine cluster breathes as eight flames and not as one.
// ======================================================================================

// The white-hot core, as fractions of the OUTER flare it sits inside. Shorter than half
// so the core clearly ends inside the flare rather than racing it to the tip, and under
// half as wide so there is orange visible on both sides of it at every throttle.
#define PLUME_CORE_LEN   0.55f
#define PLUME_CORE_WIDE  0.42f
#define PLUME_CORE_ALPHA 0.85f

// Shock diamonds. They need AIR (a vacuum plume has nothing to compress against) and they
// need real mass flow, so both gates fade in rather than switching: the alpha is scaled by
// how far past each threshold the flame actually is, because a diamond that pops into
// existence at exactly 45% throttle looks like a rendering bug, not like physics.
#define PLUME_DISK_DENSITY  0.30f   // normalised density below which there are none
#define PLUME_DISK_THROTTLE 0.45f
#define PLUME_DISK_COUNT    2       // how many nodes are stamped down the jet
#define PLUME_DISK_AT       0.34f   // first node, as a fraction of the flare's length
#define PLUME_DISK_STEP     0.24f   // spacing between nodes, same units
#define PLUME_DISK_WIDE     0.34f   // as a fraction of the NOZZLE, not of the flare
#define PLUME_DISK_LEN      0.15f   // as a fraction of the flare's length

// Flicker: two detuned sines so the pattern does not obviously repeat, at amplitudes small
// enough to read as combustion rather than as a stutter. The length breathes UP while the
// width breathes DOWN by the same factor, which keeps the lit area roughly constant — a
// flame that pulsed in area would read as the throttle moving.
#define PLUME_FLICKER_A    0.055f
#define PLUME_FLICKER_B    0.035f
#define PLUME_FLICKER_HZ_A 17.0f
#define PLUME_FLICKER_HZ_B 29.0f

// One engine's whole flame. `outer` is plumeShape's flare with the flicker applied — it is
// the thing the caller culls against, because the other two are always inside it. `core`
// and `disk` are `visible = false` when they are not to be drawn, on the same "emit
// nothing, not a degenerate quad" rule PlumeShape already states.
//
// `disk` describes ONE node; the caller stamps `disk_count` of them at
// `disk_at + k * disk_step` of `outer.length` down the jet from the nozzle. Keeping the
// stamping in the drawer rather than returning an array is what stops this struct from
// growing every time somebody wants a third diamond.
typedef struct {
	PlumeShape outer;
	PlumeShape core;
	PlumeShape disk;
	float      disk_at;
	float      disk_step;
	int        disk_count;
} PlumeFlame;

// The whole flame, from the same three inputs plumeShape takes plus a clock. `t` is a time
// in seconds — any monotonic one; only differences matter — and `phase` is a per-engine
// offset in seconds so a cluster does not pulse in unison.
//
// Every field is zero and every `visible` is false when plumeShape's own culls fire, so a
// caller that checks `outer.visible` has checked all three.
PlumeFlame plumeFlameShape(float nozzle_width, float throttle, float density_norm,
                           float t, float phase);

// The off-screen half of C12 is NOT here. 4.6 wrote it as `plumeOnScreen` in this header
// because a plume was the only thing that needed it; 4.7 needed the identical test for
// parts, so it moved to sim/viewport.h — `viewportAccepts`. Two copies of a screen-rect
// predicate is how a flame ends up culling a frame before or after the rocket it belongs
// to. The tests moved with it, to tests/test_viewport.c.
