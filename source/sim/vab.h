// APSIS — the VAB: a building you can hit. Phase 17.3.
//
// steve, 2026-08-23: *"Can you build me an actual VAB that has a solid object? If I fly a
// rocket into it, it will crash, break, and be destroyed."*
//
// Both halves of that sentence are here. The OUTLINE — where the walls are, in metres, in
// the same (s, h) pad frame scene/world.c's launchpad block already draws in — and the
// COLLIDER, the same outline turned into a physics-frame polyline for phys/craftbody.c to
// hand Box2D. One set of numbers, two consumers, so the building you see and the building
// you hit cannot drift apart. That is the identical contract the landing legs run under
// (world.c's ONE POSE CONTRACT, THREE CONSUMERS) and it exists for the identical reason: a
// solid object whose collider is somewhere other than its picture is worse than no collider,
// because the player learns the wrong lesson about where the wall is.
//
// THE FRAME, restated so this file stands alone
// ----------------------------------------------
// `s` is arc offset in metres SCREEN-RIGHT of the pad datum and `h` is height in metres above
// the LOCAL surface at that longitude. Screen-right is DECREASING longitude (camera.h), and
// the physics frame's +x is the frame's right, so INCREASING s IS INCREASING PHYSICS X. That
// one sentence is what the winding rule below depends on; sim/groundwin.h states the other
// half of it (ascending longitude gives descending x) and the two agree.
//
// WHY IT IS ON THE LEFT
// ----------------------
// The service tower is at s = +18 (world.c's PAD_TOWER_OFFSET). Putting the VAB on the other
// side of the datum gives the pad a tower to one hand and a building to the other, which is
// what a launch site looks like, and — the part that actually matters — keeps every metre of
// it out of the ascent line. A stack lifts off straight up the radial from s = 0. The VAB's
// nearest face is VAB_LOW_S = 30 metres to the left of that, and its tallest point is
// VAB_HIGH_H = 44 m. A rocket that goes straight up never comes near it; a rocket that leans
// thirty-five degrees off vertical in the first forty metres hits it, which is the entire
// point of building it.
//
// WHY THE SILHOUETTE STEPS
// -------------------------
// Two bays: a LOW transfer aisle nearest the pad and a HIGH assembly bay behind it. It is
// what the real building at LC-39 looks like and it is also the shape that makes a crash
// legible — a craft drifting in from the pad meets the 26 m roof first and the 44 m wall
// second, so there is a visible difference between clipping the near edge and flying into the
// face of it. A plain rectangle would give one answer to both.
//
// WHY IT IS A CHAIN AND NOT A BOX FIXTURE
// ----------------------------------------
// Box2D's b2ChainShape carries its neighbours' positions, so a craft sliding down the wall
// does not catch on the vertex between wall and roof. b2c.h's b2cAddStaticChain is already
// the terrain's shape for exactly that reason. A polygon fixture would also have to be
// convex, and the stepped silhouette is not.
//
// WINDING, AND WHAT GETS IT WRONG
// --------------------------------
// Box2D takes an edge's normal as (e.y, -e.x) — the edge turned ninety degrees CLOCKWISE — so
// walking a solid's outline COUNTER-CLOCKWISE in physics (x, y) puts every normal on the
// OUTSIDE. `vabBuild` walks up the pad-facing wall, over the low roof, up the step, over the
// high roof, and down the far wall, in that order, and that order is counter-clockwise. Walk
// it the other way and the building's faces push INWARD: a rocket that touches it is sucked
// through the wall and comes to rest inside, which looks exactly like the collider not
// existing at all. This paragraph is the test that paragraph deserves.
//
// PURE, AND WHAT THAT BUYS
// -------------------------
// No Box2D, no libctru. The PC suite can therefore assert the winding, the clearance from the
// ascent line, and the fact that every base vertex sits on the terrain rather than under it —
// three properties whose only other proving ground is flying a rocket into a building on a
// handheld and forming an opinion about what happened.

#pragma once

#include <stdbool.h>

#include "sim/frame.h"
#include "sim/terrain.h"

// Pad-frame metres. Negative s is screen-LEFT of the datum, away from the service tower.
#define VAB_LOW_S    (-30.0f)   // pad-facing wall: the nearest thing to the ascent line
#define VAB_STEP_S   (-48.0f)   // where the low aisle gives way to the high bay
#define VAB_FAR_S    (-74.0f)   // the far wall
#define VAB_LOW_H     26.0f     // transfer aisle roof
#define VAB_HIGH_H    44.0f     // assembly bay roof, the tallest point on the site

// How far below the local surface the walls are carried, so no terrain pixel and no contact
// gap can appear at the join. Matches the launchpad slab's own PAD_SLAB_BURY intent.
#define VAB_BURY       1.6f

// Points in the collision outline. Six corners plus the two buried base points; a #define
// rather than a literal so the buffer and the builder cannot disagree, and comfortably under
// b2c.h's B2C_CHAIN_MAX of 64.
#define VAB_POINTS 8

// The bounding half-width and height used for the "is the craft anywhere near this" test, in
// metres of arc and metres of altitude. Generous on purpose: the cost of saying yes when the
// answer was no is one static chain nobody touches, and the cost of saying no when the answer
// was yes is a rocket flying through a building.
#define VAB_NEAR_M   140.0f
#define VAB_NEAR_H  (VAB_HIGH_H + 60.0f)

typedef struct {
	// The longitude of the pad datum on the primary this site belongs to. scene/world.c's
	// PAD_ANGLE, handed over rather than duplicated.
	double pad_angle;

	// False when the loaded primary has no launch site — every body in the system except the
	// one the pad is on. A site that is not present builds no outline and collides with
	// nothing, which is how a craft landed on the Mun avoids hitting a building on Earth.
	bool present;
} VabSite;

// Write the collision outline into `xy` as VAB_POINTS interleaved physics-frame x, y pairs,
// counter-clockwise (see WINDING).
//
// Returns the number of POINTS written, or 0 if it refuses — a site that is not present, a
// planet with no radius, or a buffer shorter than VAB_POINTS. A refusal rather than a partial
// build, for sim/groundwin.h's reason: half a building is a hole in a building.
int vabBuild(float *xy, int max_points, const VabSite *site,
             const Terrain *t, const PhysFrame *f);

// Is a craft at physics-frame x close enough to the site for the building to be worth having
// in the world? `margin` should be at least the craft's bounding radius, so the answer is
// about the whole rocket and not about its origin.
//
// Deliberately a test on x alone and not on altitude: a craft at 300 m directly over the VAB
// is about to be at 0 m over the VAB, and a collider that appears only once it is already
// inside the roof is a collider that fires on the frame after the one that mattered.
bool vabNear(const VabSite *site, const Terrain *t, const PhysFrame *f,
             float craft_x, float margin);

// The site's own bounding circle in pad-frame metres, for the renderer's cull: centre (s, h)
// and radius. Here rather than in scene/world.c so the drawn building and the culled building
// are bounded by the same arithmetic.
void vabBounds(float *centre_s, float *centre_h, float *radius_m);
