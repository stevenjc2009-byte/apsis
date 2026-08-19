// APSIS — the body tree, spheres of influence, and patched conics (Phase 2.4).
//
// A craft is never under the gravity of two bodies at once. It orbits exactly one
// primary, on rails, and when it crosses that primary's sphere of influence its state
// vector is handed to the neighbouring body and re-expressed as a new conic. This is
// the patched-conic approximation, and it is what KSP and Spaceflight Simulator both
// use.
//
// Why not n-body: an n-body integrator has to be stepped, which means time warp costs
// proportionally more the faster you warp — the exact opposite of what this game needs
// (PLAN.md: "orbits are on rails, so time warp is free"). Patched conics are evaluated,
// not integrated, so 100000x warp costs what 1x costs.
//
// What it gives up: Lagrange points, and the small perturbation of one body on another.
// Neither is missed in a game about flying rockets, and both would cost the frame
// budget the whole project is built around.
//
// THE PATCH IS EXACT IN THE INERTIAL FRAME. Handing a craft from Earth to the Moon is
// a change of reference frame, not a change of trajectory: subtract the Moon's state
// from the craft's and the craft has not moved. The discontinuity people associate
// with patched conics is in the ACCELERATION (gravity switches source instantly), never
// in position or velocity. The Phase 2.4 test asserts exactly that.

#pragma once

#include <stdbool.h>

#include "orbit.h"
#include "wvec2.h"

#define SYSTEM_MAX_BODIES 16

typedef struct {
	const char *name;

	// Index into System.bodies of the body this one orbits, or -1 for the root.
	int parent;

	double mu;      // gravitational parameter, m^3 s^-2
	double radius;  // physical radius, m — the surface, for landing and collision

	// Sphere of influence radius, m. HUGE_VAL for the root, which has no boundary to
	// leave. Computed by soiRadius() rather than hand-entered, so it can never drift
	// out of agreement with the orbit it is derived from.
	double soi;

	// Orbit around `parent`. Meaningless for the root and never evaluated for it.
	Orbit orbit;
} Body;

typedef struct {
	Body bodies[SYSTEM_MAX_BODIES];
	int  count;
	int  root;      // index of the body everything else ultimately orbits
} System;

// A craft on rails: one primary, one conic.
//
// NOT `Craft`. sim/craft.h already owns that name for the assembled rocket — the parts, the
// masses, the welded groups — and the two headers first met in scene/world.c at 6.3, where
// the collision was a hard compile error. This one is the patched-conics half: where a craft
// is, not what it is made of. Renamed rather than the other way round because this type has
// four users and sim/craft.h's has most of the codebase.
typedef struct {
	int   primary;  // index into System.bodies
	Orbit orbit;    // relative to that primary
} SoiCraft;

typedef enum {
	SOI_NONE = 0,
	SOI_ENTER,      // fell into a child body's sphere of influence
	SOI_EXIT        // left the current primary's sphere, promoted to its parent
} SoiEvent;

// -------------------------------------------------------------------------------
// Construction
// -------------------------------------------------------------------------------

void systemInit(System *s);

// Adds the root body. Its SOI is unbounded and it has no orbit. Returns its index.
int systemAddRoot(System *s, const char *name, double mu, double radius);

// Adds a body orbiting `parent`, given a state vector relative to that parent at time
// `t`. The SOI radius is derived, not supplied.
int systemAddBody(System *s, const char *name, int parent,
                  double mu, double radius, wvec2 r, wvec2 v, double t);

// The standard SOI radius: a * (m_body / m_parent)^(2/5). Expressed in gravitational
// parameters rather than masses because they are what the rest of the code carries,
// and G cancels.
double soiRadius(double a, double mu_body, double mu_parent);

// -------------------------------------------------------------------------------
// Evaluation
// -------------------------------------------------------------------------------

// State of `body` relative to the ROOT, at time t. Walks up the parent chain and sums,
// so a moon's absolute position includes its planet's motion. Either output may be NULL.
void systemBodyState(const System *s, int body, double t, wvec2 *r, wvec2 *v);

// State of `body` relative to `frame`, at time t. Handles either being an ancestor of
// the other, or neither.
void systemRelativeState(const System *s, int body, int frame, double t,
                         wvec2 *r, wvec2 *v);

// Craft state relative to the root.
void craftStateAbs(const System *s, const SoiCraft *c, double t, wvec2 *r, wvec2 *v);

// -------------------------------------------------------------------------------
// The patch
// -------------------------------------------------------------------------------

// 8.2. THE BOUNDARY TEST ITSELF, asked of a bare position rather than of a conic.
//
// `r` is the craft's position RELATIVE TO `primary`, in metres, at time `t`. Returns
// SOI_EXIT if that puts it outside `primary`'s sphere, SOI_ENTER if it puts it inside
// the sphere of one of `primary`'s children, and SOI_NONE otherwise. On either event
// `*new_primary` (which may be NULL) receives the body the craft now belongs to.
//
// NOTHING IS MUTATED. The caller decides what to do about the answer, which is the
// entire reason this exists separately from craftUpdateSOI: at 8.2 a craft is not always
// a conic. Below the atmosphere and under thrust it is a rigid body in a Box2D world with
// no elements at all (see sim/rails.h), and that craft crosses SOI boundaries too — a
// capture burn at the Moon happens inside the Moon's sphere, under power, off rails. A
// test that could only be asked of an Orbit could not be asked at the one moment that
// matters most.
//
// Exit is tested before entry, for the reason craftUpdateSOI gives below.
//
// AT MOST ONE transition per call, same as craftUpdateSOI: the caller re-expresses `r`
// in the new primary's frame and asks again. Two boundaries really can be crossed in one
// step under time warp — 100,000x moves a craft further in one frame than the Moon's
// sphere is wide — so a caller that asks once and stops will miss the second one.
SoiEvent soiTransition(const System *s, int primary, wvec2 r, double t, int *new_primary);

// Tests the craft against its primary's SOI boundary and against the SOIs of that
// primary's children, and re-parents if it has crossed one. Performs AT MOST ONE
// transition per call so the caller can observe each in turn; call it in a loop until
// it returns SOI_NONE if several boundaries could be crossed in one step.
//
// Exit is tested before entry: a craft leaving the Moon is outside the Moon's SOI, and
// asking "has it entered a child of the Moon" first would be answering the wrong
// question.
//
// 8.2: the boundary arithmetic moved to soiTransition and this is now the conic-shaped
// wrapper around it. Behaviour is unchanged and tests/test_soi.c still proves it; the
// split exists so that a craft WITHOUT a conic can ask the same question.
SoiEvent craftUpdateSOI(const System *s, SoiCraft *c, double t);

// Re-expresses the craft's conic about `new_primary` without changing where it is or
// how fast it is going. Used by craftUpdateSOI; exposed because launching and docking
// need it too.
//
// KNOWN LIMITATION, stated rather than guarded. The frame change is exact, but the
// orbitFromState at the end of it inherits the degeneracy sim/rails.h documents at
// length: a state that is PURELY RADIAL about the new primary has zero angular momentum,
// which makes the semi-latus rectum zero, the semi-major axis zero, the mean motion
// infinite and every element after that NaN. `railsCapture` defends against this by
// converting back and checking, and refuses if the round trip does not hold; this
// function does not, because a bool return would have to mean "the craft is now
// somewhere it is not", which is worse than the hole it closes.
//
// It is not on 8.2's path. scene/world.c reparents through soiTransition and re-captures
// through railsCapture, so the check that exists is the one that runs; a craft whose new
// conic is degenerate simply stays in Box2D, which is what rails.h already says to do.
// The exposure is real only for a future caller that reparents a craft directly, and the
// entry velocity would have to be within about 0.05 m/s of exactly radial for it to fire.
void craftReparent(const System *s, SoiCraft *c, int new_primary, double t);
