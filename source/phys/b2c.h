// Thin C façade over Box2D 2.4.1.
//
// APSIS is a C project; Box2D is C++. Rather than compile the whole game as C++,
// exactly one translation unit (b2c.cpp) speaks C++ and everything else sees these
// opaque handles. That keeps the C++ ABI, the templates and the b2 headers out of
// the game entirely, and means the physics library can be swapped later without
// touching a single call site.
//
// Deliberately minimal — this is the surface Phase 1's synthetic stress test needs
// and nothing more. Do not grow it speculatively; add a function when a phase
// actually calls for it.

#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct b2cWorld b2cWorld;
typedef struct b2cBody  b2cBody;

// Metres and seconds throughout, matching Box2D's own units. Earth surface gravity
// is (0, -9.81).
b2cWorld *b2cWorldCreate(float gravityX, float gravityY);
void      b2cWorldDestroy(b2cWorld *world);

// velIters/posIters are Box2D's velocity and position iteration counts. Box2D's
// own recommendation is 8 and 3; the whole point of Phase 1 is to find out what
// that costs on a 268 MHz core, so they are a parameter rather than a constant.
void      b2cWorldStep(b2cWorld *world, float dt, int velIters, int posIters);
int       b2cWorldBodyCount(const b2cWorld *world);

b2cBody  *b2cAddStaticEdge(b2cWorld *world, float x1, float y1, float x2, float y2);
b2cBody  *b2cAddDynamicBox(b2cWorld *world, float x, float y,
                           float halfW, float halfH, float density);
void      b2cBodyDestroy(b2cWorld *world, b2cBody *body);

void      b2cBodyGetTransform(const b2cBody *body, float *x, float *y,
                              float *angleRad);
bool      b2cBodyAwake(const b2cBody *body);

// ---------------------------------------------------------------------------
// Phase 4.3 additions — a real craft instead of the spike's boxes.
// ---------------------------------------------------------------------------

// An EMPTY dynamic body. Fixtures are added afterwards with b2cBodyAddPolygon, which is
// what makes a multi-part craft ONE body rather than one body per part — the whole
// premise of the project (see PLAN.md 5.1). Box2D recomputes the body's mass, centre of
// mass and rotational inertia from its fixtures each time one is added, so nothing here
// has to state them.
b2cBody  *b2cAddDynamicBody(b2cWorld *world, float x, float y, float angleRad);

// One convex polygon fixture, in BODY-LOCAL metres, counter-clockwise.
//
// `xy` is n pairs. Returns false if Box2D would not take the polygon — which at 2.4.1
// means more than b2_maxPolygonVertices (8) points, or a shape it considers degenerate.
// It is a hard false rather than a silent truncation because b2PolygonShape::Set welds
// and drops points without telling anyone, and a hull that quietly differs from the one
// in data/parts.txt is the worst kind of physics bug: everything looks right and nothing
// lines up. source/sim/part.c rejects the same cases at load, so this should be
// unreachable — it exists so that "should" is checked.
bool      b2cBodyAddPolygon(b2cBody *body, const float *xy, int n,
                            float density, float friction, float restitution);

// Mass properties AFTER all fixtures are attached: kilograms, the centre of mass in
// body-local metres, and the rotational inertia about that centre.
//
// Exposed so the device can be asked whether Box2D's integration over the real polygons
// agrees with sim/craft.h's analytic sum. If those two ever disagree, one of them is
// describing a different rocket.
void      b2cBodyGetMassData(const b2cBody *body, float *mass,
                             float *comX, float *comY, float *inertia);

// The most points b2cAddStaticChain will take. The terrain window under a craft is
// bounded by design (C17); this is the bound, and it is here rather than inside b2c.cpp
// so the caller sizes its own buffer from the same number.
#define B2C_CHAIN_MAX 64

// A static polyline — the terrain under the craft (C17).
//
// b2ChainShape rather than a run of separate edges: a chain carries its neighbours'
// positions, which is what stops a body sliding along the ground from catching on the
// interior vertices between segments. With loose edges a rocket toppling over on a flat
// pad snags on seams that are not there.
b2cBody  *b2cAddStaticChain(b2cWorld *world, const float *xy, int n);

// C15. Sleeping is ON by default in Box2D; this exists to be able to turn it OFF for a
// test that needs a body to keep integrating, and to document that the default is a
// deliberate choice rather than an accident.
void      b2cBodySetSleepingAllowed(b2cBody *body, bool allowed);

void      b2cBodyGetVelocity(const b2cBody *body, float *vx, float *vy,
                             float *angularRad);
void      b2cBodySetVelocity(b2cBody *body, float vx, float vy, float angularRad);

// Move a body without integrating it. This is the floating origin (2.1) reaching the
// physics: when the craft wanders far from the physics frame's anchor the whole world is
// re-anchored, and every body's transform is rewritten by the same offset.
void      b2cBodySetTransform(b2cBody *body, float x, float y, float angleRad);

// ---------------------------------------------------------------------------
// Phase 4.4 additions — a rocket that burns propellant and moves.
// ---------------------------------------------------------------------------

// How many fixtures a body actually has. Only useful as a cross-check against the part
// count before rewriting densities, which is exactly what it is for.
int       b2cBodyFixtureCount(const b2cBody *body);

// Rewrite every fixture's density, one entry per fixture in the order they were ADDED
// with b2cBodyAddPolygon — i.e. craft slot order.
//
// THE ORDER MATTERS AND IS NOT OBVIOUS. b2Body::CreateFixture PREPENDS to the fixture
// list, so GetFixtureList() walks them in REVERSE creation order. Getting this backwards
// puts the tank's density on the engine and the engine's on the tank: the total mass stays
// right, the centre of mass moves, and the rocket flies with its weight at the wrong end —
// a bug that looks aerodynamic and is not. The reversal is handled here, once, rather
// than at the call site.
//
// Returns false, changing nothing, if `n` is not the body's fixture count.
//
// Does NOT recompute the body's mass — call b2cBodyResetMassData after. Two calls rather
// than one because a craft rewrites every density and then wants a single recomputation,
// not one per part.
bool      b2cBodySetDensities(b2cBody *body, const float *density, int n);

// Recompute mass, centre of mass and inertia from the current fixture densities.
void      b2cBodyResetMassData(b2cBody *body);

// Phase 5.1. Set mass, centre of mass and rotational inertia DIRECTLY, overriding whatever
// the fixtures would have produced.
//
// `comX`/`comY` are in body-local coordinates and `inertia` is about the CENTRE OF MASS,
// which is the convention sim/weld.h uses and NOT the one b2MassData uses — b2MassData.I is
// about the body origin, and this function does the parallel-axis shift so no caller has to
// remember which of the two it is holding.
//
// This is how a welded group gets its properties: one collision fixture for the whole group
// with no density at all, and the real mass supplied from sim/weld.c. Box2D re-deriving mass
// from polygons was measured at 150.2 us per step on an 80-part craft, which is most of what
// 5.1 exists to remove.
//
// Any later b2cBodyResetMassData throws this away and goes back to the fixtures.
void      b2cBodySetMassData(b2cBody *body, float mass, float comX, float comY,
                             float inertia);

// Apply a force whose DIRECTION and POINT OF APPLICATION are both body-local, in newtons
// and metres. Engine thrust is exactly this: a bell bolted to the rocket pushes along the
// rocket's own axis from the rocket's own tail, whichever way the rocket happens to be
// pointing, and the offset from the centre of mass is what makes a lopsided craft rotate.
// Expressing it in world coordinates would mean the caller redoing Box2D's rotation by
// hand every frame.
//
// `wake` should be true for thrust: a craft asleep on the pad must not stay asleep when
// the engine lights.
void      b2cBodyApplyForceLocal(b2cBody *body, float fx, float fy,
                                 float px, float py, bool wake);

// 4.5. Apply a force in WORLD (== physics frame) coordinates at the body's centre of mass,
// so it produces no torque. Gravity and drag are both this: a field acting on the whole
// body at once. Deliberately a separate entry point from b2cBodyApplyForceLocal rather than
// a flag on it — applying a body force at the origin instead of the centre of mass is a
// silent phantom-torque bug, and the way to not write it is to not offer the choice.
void      b2cBodyApplyForceToCentre(b2cBody *body, float fx, float fy, bool wake);

// Continuous collision detection for this body: Box2D sweeps it against static shapes over
// the step instead of only testing where it ended up.
//
// NOT what keeps the craft out of the terrain, despite the obvious guess: Box2D sweeps
// every dynamic body against STATIC geometry whether or not this flag is set
// (b2_world.cpp:660, `collideB = bB->IsBullet() || typeB != b2_dynamicBody`). Measured — a
// 626 m/s impact was stopped identically with the flag on and off; see
// external/box2d/APSIS-PATCHES.md. What it buys is dynamic-vs-dynamic sweeping, which is
// what a booster separated at speed falling past the craft in Phase 5 will need.
void      b2cBodySetBullet(b2cBody *body, bool bullet);

#ifdef __cplusplus
}
#endif
