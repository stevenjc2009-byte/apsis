// APSIS — how much propellant is left, and what that does to the craft. Phase 4.4.
//
// Kept OUT of Craft on purpose. A Craft is what the rocket IS — which parts, where — and it
// does not change while flying. How full the tanks are changes sixty times a second, and
// mixing the two would mean a build editor (Phase 7) editing a structure that the physics
// is writing to. One is the design, one is the state.
//
// WHAT FUEL BURN ACTUALLY DOES
//
// A rocket is mostly propellant: the pad craft is 4300 kg of which 3600 kg is fuel, so it
// arrives in orbit at a sixth of its launch mass. That is not a detail — the acceleration
// at burnout is six times the acceleration at liftoff from the same engine, and a craft
// whose mass did not fall would never reach orbit. So the mass Box2D uses has to change,
// which is why craftFuelDensity exists: the fixture densities are rewritten as the tanks
// drain and Box2D recomputes mass, centre of mass and inertia from the real polygons, the
// same way it did at 4.3 when they were full.
//
// DRAINING IS PROPORTIONAL, AND THAT IS A PHASE 4 SIMPLIFICATION. Every tank loses the same
// FRACTION per second, so the centre of mass slides smoothly and symmetrically and no tank
// empties before another. Real fuel flow — which tank feeds which engine, crossfeed, and a
// stage that runs dry while the one above it is still full — is PLAN.md 5.2. With one tank
// and one engine the two models are identical, which is exactly why this is the right place
// to stop.
//
// PHASE 5.2 DID THE HALF OF THAT THE STAGING WORK ACTUALLY NEEDS: every function here now
// has a `craftGroup*` twin that counts ONE welded group, and the whole-craft names are those
// twins called with CRAFT_GROUP_ALL. That is what makes "a stage that runs dry while the one
// above it is still full" true — the upper stage burns its own tanks and cannot reach into
// the booster it dropped, and its mass stops including a booster that is no longer attached.
//
// STILL NOT DONE, AND NOT 5.2's: crossfeed, and which specific tank feeds which engine.
// Within a group the drain is still proportional across every tank in it. A group is one
// rigid body with one plumbing system here, which is exactly the model SFS uses.
//
// THE `remaining` ARRAY IS STILL INDEXED BY CRAFT SLOT, NOT BY GROUP. Two CraftBodies over
// one craft therefore hold two full-length copies, each authoritative only for its own
// group's slots. That is 96 floats of slack per body against the alternative — a remapping
// table that would have to be rebuilt every separation — and it means a body's fuel state
// survives a group id changing underneath it.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"

typedef struct {
	float remaining[CRAFT_PART_MAX];   // kg of propellant left, per craft slot
	int   count;                       // slots this was initialised for
} CraftFuel;

// Full tanks, from the craft's own parts.
void craftFuelInit(CraftFuel *f, const Craft *c);

float craftFuelRemaining(const CraftFuel *f);
float craftFuelCapacity(const Craft *c);

// 1.0 full, 0.0 dry. Returns 0 for a craft that carries no propellant at all, rather than
// dividing by zero — and a craft with no tanks reading "empty" is the honest answer.
float craftFuelFraction(const CraftFuel *f, const Craft *c);

bool craftHasFuel(const CraftFuel *f);

// 5.2 — the same six numbers over ONE welded group. Pass CRAFT_GROUP_ALL for the whole
// craft, which is exactly what the un-prefixed names above do.
//
// `craftGroupFuelRemaining` takes the Craft that the un-prefixed one does not need, because
// a group id lives on the craft's slots and the CraftFuel array is only indexed by them.
float craftGroupFuelRemaining(const CraftFuel *f, const Craft *c, int group);
float craftGroupFuelCapacity(const Craft *c, int group);
float craftGroupFuelFraction(const CraftFuel *f, const Craft *c, int group);
bool  craftGroupHasFuel(const CraftFuel *f, const Craft *c, int group);

// One part's mass NOW: dry plus whatever propellant is still in it.
float craftPartMassNow(const Craft *c, const CraftFuel *f, int slot);

// The whole craft's mass now. At full tanks this equals craftWetMass; when dry it equals
// craftDryMass, and tests/test_fuel.c asserts both ends rather than trusting them.
float craftMassNow(const Craft *c, const CraftFuel *f);

// 5.2. One group's mass now. This is the number the gravity and drag forces are computed
// from (phys/craftbody.c), so a body still using the whole craft's after a separation would
// weigh its own dropped booster and fall as though it were still carrying it.
float craftGroupMassNow(const Craft *c, const CraftFuel *f, int group);

// The density to hand Box2D for one part's fixture, given how full it is. Same units and
// same meaning as craftPartDensity — this is that function with a draining tank.
float craftFuelDensity(const Craft *c, const CraftFuel *f, int slot);

// Take `kg` of propellant out, proportionally across every slot that still has some.
// Returns the mass ACTUALLY removed, which is less than asked for when the tanks run dry
// mid-step. The caller needs that number: thrust for the step has to be scaled by it, or a
// rocket gets a full step of thrust from propellant it did not have.
float craftFuelBurn(CraftFuel *f, const Craft *c, float kg);

// 5.2. The same, out of ONE group's tanks only. The upper stage cannot drain the booster it
// dropped, and — the case that reads wrong on screen first — a booster that is still falling
// with its engine lit cannot drain the stage that left it.
float craftGroupFuelBurn(CraftFuel *f, const Craft *c, int group, float kg);

// Total thrust at a throttle and ambient density, over every engine on the craft. Zero if
// the tanks are dry — an engine with nothing to burn produces nothing, and that check
// belongs here rather than in four call sites.
float craftThrust(const Craft *c, const CraftFuel *f, float throttle, float density_norm);

// Propellant demand at a throttle, kg/s, over every engine. Independent of altitude.
float craftMassFlow(const Craft *c, float throttle);

// 5.2. Thrust and demand over ONE group's engines, with that group's own tanks deciding
// whether there is anything to burn. A dropped booster keeps thrusting on its own propellant
// if the player left the throttle up, which is what a real one does and what makes the two
// bodies visibly separate.
float craftGroupThrust(const Craft *c, const CraftFuel *f, int group,
                       float throttle, float density_norm);
float craftGroupMassFlow(const Craft *c, int group, float throttle);
