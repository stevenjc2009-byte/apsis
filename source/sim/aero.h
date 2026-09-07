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
// THE CENTRE OF PRESSURE IS CACHED THE SAME WAY, AND FOR THE SAME REASON (P3)
// ----------------------------------------------------------------------------
// This file used to say there was no centre of pressure, that drag therefore acted through
// the centre of mass, and that a per-part sum every frame was the exact thing C18 forbids.
// The first two are now false and the third never required them to be: a CENTROID is a
// weighted mean, and a weighted mean of a fixed set of points is as cacheable as the weight
// total already sitting next to it. So the projection loop that produces `axial` and
// `lateral` also produces the point each of those forces acts through, and the frame path
// gains three lerps and one divide.
//
// What it buys is the whole of aerodynamic stability. Drag applied at the centre of mass
// produces no torque, so a rocket flying slightly sideways stays slightly sideways for ever,
// and a fin — which is nothing but area a long way from the centre of mass — does nothing at
// all. Applied at a centre of pressure BEHIND the centre of mass it produces a restoring
// torque and the craft weathervanes into the airstream; applied at one AHEAD of it, it
// produces a diverging torque and the craft tumbles. Both are behaviours the player can see,
// and which of the two a rocket gets is now decided by where its builder put the area.
//
// WHAT THIS IS NOT
// -----------------
// No lift. A body at an angle to the airflow really does develop a force PERPENDICULAR to
// it, and this model has only the parallel one; the sideways force here is the sideways
// component of drag, not lift. That understates how hard a real fin bites, and it is left
// out because lift needs a per-part angle of attack and a lift curve, which is a different
// phase and a different cache.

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

	// P3. The point each of those two forces acts through, in CRAFT space, and the total
	// weight its centroid was divided by.
	//
	// The weight of one part is its OWN presented span on that axis times its own cd —
	// its private drag area, in the same units the force is made of. That is deliberately
	// the part's own span and not its contribution to the union, for exactly the reason
	// `unionSpans` gives for weighting the mean cd the same way: a part hidden behind
	// another still has its shape, and deciding who shadows whom is a wake model. It also
	// makes `wsum_axial` numerically equal to `axial * cd_axial` whenever nothing overlaps,
	// which is the sanity check to reach for first if these ever look wrong.
	//
	// The weight is kept rather than folded away because the two centroids have to be
	// blended by attitude and a mean of two means is not a mean. Carrying the divisors
	// lets aeroCentreOfPressure re-form the numerators, blend those, and divide once — so
	// the answer at 45 degrees is the true centroid of the parts weighted by the area each
	// of them presents AT 45 degrees, not a halfway point between two other answers.
	vec2  cop_axial,  cop_lateral;
	float wsum_axial, wsum_lateral;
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

// P3. Where to APPLY that force: the centre of pressure in CRAFT-LOCAL coordinates, for the
// same velocity aeroDrag was given.
//
// Density is not an argument because it scales every part's contribution by the same factor
// and cancels out of a weighted mean — the centroid of the air's push does not move when the
// air gets thinner, only the push does.
//
// The caller subtracts its own centre of mass to get the moment arm; this function does not
// know where that is, and must not, because the centre of mass moves as tanks drain and the
// centre of pressure does not. Two numbers with different lifetimes belong in different
// places, and the whole of aerodynamic stability is the gap between them.
//
// A craft with no geometry, and a craft whose parts all have cd 0, get the craft ORIGIN —
// which is harmless, because aeroDrag returns a zero force for the same craft. With no
// airflow at all the blend has no attitude to read and this returns the BROADSIDE centre,
// that being the one geometric answer that is defined for a rocket standing still.
vec2 aeroCentreOfPressure(const CrossSection *cs, vec2 vel_local);
