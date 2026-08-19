// APSIS — the mass properties of a welded part group. Phase 5.1.
//
// PLAN.md 5.1: *"A connected part group compiles to ONE Box2D body with a combined mass,
// centre of mass, moment of inertia and collision hull. This is the load-bearing
// performance decision of the project."*
//
// sim/craft.h owns the attachment graph and the group ids. This file is the arithmetic:
// given a group, what does the rigid body it compiles to weigh, where is its centre of
// mass, and how hard is it to spin.
//
// WHY THIS EXISTS WHEN BOX2D ALREADY COMPUTES ALL THREE
//
// Because Box2D computes them on the device, inside a physics world, from fixtures that
// have already been accepted — and if the answer is wrong the symptom is a rocket that
// rotates like a brick on a 3.0-inch screen. This is the same three numbers derived
// independently, in `sim/`, where `Makefile.host` can build it and a test can assert them
// against figures worked out by hand.
//
// The two are then compared on the device, one against the other, and they must agree to
// float precision — not approximately, EXACTLY, because both integrate the same polygons
// with the same formula. 4.3 already does this for mass and centre of mass and the gap is
// 3 mm, all of it explained by the analytic version placing each part's mass at its part
// CENTRE rather than at its hull's centroid. This version integrates the hulls, so that
// 3 mm should go away — and if it does not, one of the two is looking at a different
// rocket.
//
// THE MOMENT OF INERTIA IS THE NEW NUMBER, AND IT IS THE ONE THAT MATTERS
//
// Mass decides whether a rocket lifts off. The moment of inertia decides whether it is
// controllable: it is what turns a gimbal deflection into a rotation rate, and it is the
// difference between a rocket that recovers from a wobble and one that flat-spins. It is
// also the one of the three that cannot be checked by looking — a craft with the right
// mass, the right centre of mass and an inertia out by a factor of ten looks completely
// normal standing still.
//
// THE COLLISION HULL IS HERE TOO, AND THE FIRST VERSION GOT THAT WRONG
//
// 5.1's fourth output is the group's collision shape. This file first shipped without one,
// on the reasoning that "one collision hull" only meant the group collides as one rigid
// object, and that leaving one polygon fixture per part on the shared body cost nothing
// because a fixture is a broadphase proxy rather than a solver body.
//
// The device measured that reasoning wrong. An 80-part stack stepped at 0.3793 ms against
// the 1-part craft's 0.0264 ms — 14.36x, against PLAN.md 5.1's stated target of under 2x.
// The profile of that run: 193.5 us in b2World::Step and 150.2 us re-deriving the mass from
// 80 polygons, both per step, both linear in the number of FIXTURES. See
// `code-vault/wiki/apsis/apsis-log.md` for the full breakdown.
//
// So the group now compiles to exactly ONE fixture — `weldHull` below — and its mass, centre
// of mass and moment of inertia are handed to Box2D directly from `weldGroup`, which is why
// the two had to be proven equal first (the device prints an `I ratio` of 1.0000).
//
// **What runs when.** weldHull and weldGroup walk every hull vertex of every part in the
// group; both are called when a craft is built and when a stage separates, never per frame.
// The per-frame path is WeldCache/weldCached below, added after the device measured the
// uncached re-integration at 280.4 us per step on 80 parts — see the comment on WeldCache.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"
#include "sim/fuel.h"
#include "sim/vec2.h"

typedef struct {
	float mass;      // kg
	vec2  com;       // centre of mass, in CRAFT space, metres
	float inertia;   // kg m^2, about the CENTRE OF MASS — the same convention Box2D reports
	int   parts;     // how many slots went into it
} Weld;

// The welded properties of `group`, with the tanks as full as `fuel` says.
//
// `fuel` may be NULL, which means full tanks — the pad craft, and the only mass a craft
// that has not flown yet can have.
//
// Every field is zero for an empty group. A group that is not CONNECTED is still computed
// rather than refused: the numbers are what they are, and refusing here would put the check
// in the wrong place — craftGroupConnected is where that question belongs.
Weld weldGroup(const Craft *c, const CraftFuel *fuel, int group);

// The per-part integrals of one group, worked out once so a burning craft does not redo
// them sixty times a second.
//
// WHY THIS EXISTS: weldGroup re-integrates every hull of every part, and on the device that
// measured 280.4 us per step for an 80-part craft — more than the physics solver itself
// (32.8 us) once 5.1's single collision hull had removed the fixture cost. The geometry
// those integrals run over does not change while a craft flies. Only the DENSITIES do,
// because tanks drain, and mass scales the three integrals linearly.
//
// So: build once, and per frame do three multiply-accumulates per part.
typedef struct {
	int   n;                        // how many slots are in the group
	int   group;                    // which group it was built for
	int   slot[CRAFT_PART_MAX];     // craft slot of each entry
	float dry[CRAFT_PART_MAX];      // the part's dry mass, kg — the half that never changes
	float inv_area[CRAFT_PART_MAX]; // 1 / hull area, so the per-step loop has no divide
	float area[CRAFT_PART_MAX];     // hull area, m^2
	vec2  cent[CRAFT_PART_MAX];     // hull centroid in CRAFT space
	float second[CRAFT_PART_MAX];   // second moment about the CRAFT ORIGIN, per unit density
} WeldCache;

// Fill `wc` from `group`'s geometry. Parts with a degenerate hull are skipped, exactly as
// weldGroup skips them, so the two stay comparable entry for entry.
void weldCacheBuild(WeldCache *wc, const Craft *c, int group);

// The same three numbers weldGroup returns, from the cache and the current fuel state.
//
// `fuel` must NOT be NULL here — the cache exists for the flying case, and a craft that is
// flying has a fuel state. Call weldGroup(c, NULL, group) for the full-tank figure.
//
// tests/test_weld.c asserts this against weldGroup on both the pad craft and an 80-part
// stack, full and part-drained, because a cache that drifts from the thing it caches is a
// rocket whose mass is right in the test and wrong in the air.
Weld weldCached(const WeldCache *wc, const Craft *c, const CraftFuel *fuel);

// Box2D's own ceiling on a convex polygon (b2_maxPolygonVertices). Repeated here rather than
// included because sim/ is host-buildable and must not reach into external/box2d — the two
// are checked against each other in phys/craftbody.c, which sees both.
#define WELD_HULL_MAX 8

// The group's ONE collision outline, in CRAFT space, CCW, at most WELD_HULL_MAX vertices.
// Returns the vertex count written, or 0 if the group has no usable geometry.
//
// WHAT SHAPE THIS IS, AND WHY IT IS NOT THE EXACT CONVEX HULL
//
// It is the eight-direction bounding polygon (an 8-DOP): the intersection of eight
// half-planes, one per 45 degrees, each pushed out until it touches the outermost hull
// vertex of the group in that direction. Redundant corners are dropped, so a stack of
// rectangles comes back as a 4-vertex rectangle rather than an octagon with four zero-length
// edges.
//
// Three reasons it is this and not a true convex hull:
//
//  1. **It always fits.** Box2D refuses a polygon with more than 8 vertices, and the exact
//     hull of an 80-part craft can have far more. Reducing a hull to 8 afterwards means
//     removing vertices, and every removal makes the shape SMALLER — parts stick out of
//     their own collision shape, which is a rocket sinking into the ground at one corner.
//     The 8-DOP is the other way round by construction: it always CONTAINS every part.
//  2. **It is bounded work with no sort and no big buffer.** Eight dot products per vertex,
//     one pass, no temporary array of every point in the craft. The main thread has 32 KB
//     of stack.
//  3. **Its lowest point is the craft's lowest point**, exactly, because the downward
//     half-plane touches it. That keeps the spawn drop in phys/craftbody.c honest — a hull
//     that hung below the parts would leave the rocket floating.
//
// The cost is fidelity: the taper of an engine bell is filled in, and a group with a real
// notch in it collides as though the notch were solid. For a 2D rocket landing on its
// bottom that is not a behaviour anything can see; if it ever is, the answer is several
// fixtures per group with the count kept small, not a bigger polygon.
int weldHull(const Craft *c, int group, vec2 *out, int max_out);

// The three polygon integrals this is built on, exposed because the tests need to pin them
// separately from the group arithmetic and because a wrong answer here is invisible once it
// has been summed over eighty parts.
//
// All three take a CCW convex polygon in whatever frame the caller likes, and all three are
// per unit density.

// Area, m^2. Same value as craftHullArea — this is that function under a name that says it
// is one of a set. (craftHullArea stays: 4.3's callers ask it a different question.)
float weldArea(const vec2 *v, int n);

// The polygon's centroid, in the same frame as the vertices. Returns the origin for a
// degenerate polygon rather than dividing by zero.
vec2 weldCentroid(const vec2 *v, int n);

// The second moment of area about the ORIGIN of the given frame, m^4 — not about the
// centroid.
//
// About the origin because that is the form that SUMS: the second moments of eighty parts
// about one shared origin add directly, and the parallel-axis shift to the group's centre
// of mass is then done once at the end instead of eighty times. It is also exactly the form
// Box2D's b2PolygonShape::ComputeMass produces before its own final shift, which is what
// makes the two comparable.
float weldSecondMoment(const vec2 *v, int n);
