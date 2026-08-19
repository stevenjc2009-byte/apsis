// APSIS — atmospheric drag on a craft. Phase 4.5, constraint C18.
//
// C18: *"Drag is computed per-craft from a cached cross-section, not per-part per-frame,
// unless the craft's shape changed."* This header is the cache and the force; the caller
// (phys/craftbody.c) fills one `CrossSection` at init and never recomputes it while the
// craft is the same craft.
//
// WHY A CACHE AT ALL. The obvious implementation walks every part every frame, projects its
// hull onto the plane normal to the velocity and sums the widths. That is 80 polygons of
// work per frame at Phase 5 sizes, on a 268 MHz core, to compute a number that changes only
// when the player stages. So the projection is done ONCE, into four numbers, and the frame
// path is a normalise, a dot product and two lerps.
//
// THE DATA IS ALREADY IN parts.txt
// ---------------------------------
// `sim/part.h:95` has said since 4.1 that a part's `width`/`height` are *"the drawing size,
// and the drag cross-section (4.5)"*, and `part.h:100` carries a per-part `cd`. Both are
// filled in for both parts in `data/parts.txt` (0.30 for the tank, 0.40 for the engine).
// Nothing here invents a coefficient: the craft's numbers are built out of the parts' own.
//
// "AREA" IS A WIDTH, BECAUSE THE WORLD IS TWO-DIMENSIONAL
// -------------------------------------------------------
// Drag is `0.5 * rho * v^2 * Cd * A`, and A is an area — but a 2D craft has no depth. APSIS
// takes the depth as exactly one metre, so A is numerically the craft's presented WIDTH in
// metres and the force comes out in newtons against masses that are real kilograms. The
// alternative — a fudge factor to make 2D drag "feel" 3D — would be a number nobody could
// ever check against anything. This one is checkable: a 2 m wide rocket has A = 2 m^2.
//
// TWO CROSS-SECTIONS, BLENDED BY ATTITUDE
// ----------------------------------------
// A rocket flying nose-first presents its width; the same rocket broadside presents its
// whole length. One cached number cannot express both, and collapsing them loses the thing
// that makes a tumbling stack bleed speed. So two are cached, each with its own Cd, and the
// frame path blends between them on `|dot(v_hat, craft_up)|`:
//
//   along = 1  ->  nose-first: A = axial,   Cd = cd_axial
//   along = 0  ->  broadside:  A = lateral, Cd = cd_lateral
//
// THE PRESENTED WIDTH IS A UNION, NOT A SUM AND NOT A BOUNDING BOX
// -----------------------------------------------------------------
// Two tanks stacked nose-to-tail present ONE tank's width to a headwind, not two. Two
// boosters side by side present both. A sum gets the first case wrong; the craft's bounding
// box gets a staggered layout wrong. So the parts' spans are projected onto the axis and
// UNIONED — overlapping spans merge, separated ones do not. It costs an O(n log n) sort of
// at most 96 intervals, once, at build time, and it is the difference between a two-part
// rocket having 2 m of frontal area and 4 m of it.
//
// WHAT THIS IS NOT
// -----------------
// No lift, no centre of pressure, and therefore no aero torque — drag is applied at the
// centre of mass, so a rocket will not weathervane and will not tumble from drag alone.
// Spaceflight Simulator behaves the same way and it is the right trade here: a centre of
// pressure needs a per-part sum every frame, which is the exact thing C18 exists to forbid.

#pragma once

#include "sim/atmosphere.h"
#include "sim/craft.h"
#include "sim/vec2.h"

// Earth's sea-level density, kg/m^3, kept as a name because 4.5's tests are written against
// it and because it is `atmosphereInit`'s default for `Atmosphere.rho0`.
//
// 8.1 MOVED WHERE THE TRUTH LIVES. This used to be the density every atmosphere had, and
// `aeroDensity` multiplied by it directly. It is now only the default: `aeroDensity` reads
// `a->rho0`, so Venus's 65 kg/m^3 and Mars's 0.020 give entries that behave like Venus and
// Mars rather than like three copies of Earth. An `Atmosphere` that came out of
// `atmosphereInit` and was never touched still holds exactly this value, which is why no 4.x
// or 5.x behaviour moved when the field arrived.
#define AERO_RHO0 ((float)ATMO_DEFAULT_RHO0)

// The two presented widths in metres and their drag coefficients, in the craft's own frame.
// `axial` is what the craft shows to a headwind coming straight up its long axis; `lateral`
// is what it shows broadside. Cached — see the header note.
typedef struct {
	float axial,   cd_axial;
	float lateral, cd_lateral;
} CrossSection;

// Fills the cache by projecting every part onto each axis and unioning the spans. Cheap, but
// call it when the craft is BUILT (or restaged), not per frame. A craft with no parts gets
// all zeroes, which makes aeroDrag return zero rather than a division by nothing.
void aeroCrossSection(const Craft *c, CrossSection *cs);

// 5.2. The same projection over ONE welded group. `aeroCrossSection` is this
// called with CRAFT_GROUP_ALL, so there is one loop and one filter.
//
// It matters at separation: a spent booster is a fraction of the width the
// stack had, and charging it the whole stack's frontal area makes it fall as
// though under a parachute.
void aeroGroupCrossSection(const Craft *c, int group, CrossSection *cs);

// Real density in kg/m^3 at `altitude` metres above the reference radius. Returns 0 for a
// NULL atmosphere, which is how a vacuum world is expressed.
float aeroDensity(const Atmosphere *a, float altitude);

// Drag force in CRAFT-LOCAL coordinates (x = the craft's right, y = the craft's up), given
// the craft's velocity in those same coordinates and the ambient density.
//
// Returned as a force, not an acceleration, because the caller has the mass and Box2D wants
// newtons. Zero when either the density or the speed is zero, which keeps the normalise from
// dividing by nothing.
vec2 aeroDrag(const CrossSection *cs, vec2 vel_local, float rho);
