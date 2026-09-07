// APSIS — electrical charge: what makes it, what spends it, and what happens when it runs
// out. P18.
//
// steve asked for this in one sentence on 2026-08-24: *"please add on that electrical tab
// in the categories and batteries, solar panels, RTG's, stuff like that. I also want you to
// add [things that] use electricity, stuff like that. and probe cores."* Everything here is
// the smallest system that makes those four nouns mean something to each other.
//
// IT IS SHAPED EXACTLY LIKE sim/fuel.h, ON PURPOSE
// -------------------------------------------------
// One float per craft SLOT, not one number per craft and not one per welded group. Fuel
// learned this the expensive way and the reasoning transfers without a word changed: a
// per-group pool needs a remapping table rebuilt on every separation, and a group id is a
// thing that changes underneath a body. A per-slot array survives a split for free, because
// the slots do not move — `craftGroup*` twins filter by group and the whole-craft names are
// those twins called with CRAFT_GROUP_ALL.
//
// Charge therefore also drains and fills PROPORTIONALLY across every battery in a group, the
// same way propellant does. Two batteries wired in parallel is what that models, which is
// what two batteries bolted to the same rocket are.
//
// JOULES AND WATTS, NOT "UNITS PER SECOND"
// -----------------------------------------
// KSP counts abstract electric charge and SFS does not model power at all. This counts
// joules, because sim/part.h's units rule is SI with no conversion anywhere and because a
// number with a real unit can be sanity-checked: a 40 W RTG running a 15 W probe core for a
// six-hour coast is 540 kJ of margin, and that sentence is either true or false rather than
// a matter of taste. The figures in data/parts.txt are chosen to be roughly life-sized.
//
// WHAT DRAWS, AND WHEN
// --------------------
// A part's `power_draw` says HOW MUCH. This file says WHEN, because that follows from what
// the part is and a per-part duty-cycle field would be a second source of truth for it:
//
//   - A probe core draws CONTINUOUSLY. That is the whole point of it — an unmanned craft is
//     alive only while its bus is up.
//   - An RCS block draws only WHILE FIRING. RCS itself is still unfuelled by deliberate
//     decision (see sim/rcs.h); this does not change that, it gives the thrusters an
//     electrical cost instead of a propellant one, which is the cheaper half of the same
//     idea and does not need a second tank type.
//   - Everything else with a draw is continuous.
//
// A CREWED POD IS NEVER LOST TO A FLAT BATTERY
// ---------------------------------------------
// `craftGroupIsPowered` returns true for any group with a crewed pod aboard regardless of
// charge. A player who builds a rocket with a command pod and no battery, launches it, and
// then finds the controls dead has been handed a puzzle they had no way to know about; a
// probe that goes dark when its panels face away is a system they built on purpose. The
// asymmetry is the difference between a mechanic and a trap.
//
// WHAT THIS DOES NOT DO
// ---------------------
// No wire routing, no per-consumer priority, no brownout partial-service. Demand in a group
// is met or it is not, and the shortfall comes out of nothing rather than out of some
// consumers before others. Priority is a UI feature disguised as a simulation feature and
// nobody asked for it.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"

// The distance from the sun a solar panel's rated output is quoted at, in metres. This is
// the home planet's semi-major axis at the 1:20 system scale — see sim/bodies.h — restated
// here as a number rather than included, because electric.c is a pure host-testable unit and
// pulling the whole body table in to read one constant would end that.
//
// If bodies.h ever moves Earth, this becomes wrong in the direction of panels being slightly
// too good near home, which is the failure that shows up in a readout rather than in a crash.
#define ELECTRIC_SOLAR_REF_DIST 7.5e9

// Below this fraction of a group's own battery capacity, a probe-only craft is DARK: no
// steering, no throttle, no staging. Not zero, because a bus that flickers back on for one
// frame every time a panel catches the sun is worse to fly than one that stays off until
// there is something in the tank; and not high, because a player watching the gauge should
// see the number they lost control at.
#define ELECTRIC_DARK_FRACTION 0.02f

typedef struct {
	float charge[CRAFT_PART_MAX];   // joules stored, per craft slot
	int   count;                    // slots this was initialised for
} CraftPower;

// Every battery full, from the craft's own parts. A rocket leaves the pad charged, the same
// way it leaves it fuelled.
void craftPowerInit(CraftPower *e, const Craft *c);

// Stored joules, capacity in joules, and 1.0-full/0.0-flat. The fraction returns 0 for a
// craft with no batteries at all rather than dividing by zero — and a craft with no battery
// reading "flat" is the honest answer, exactly as craftFuelFraction decided for tanks.
float craftChargeStored(const CraftPower *e);
float craftChargeCapacity(const Craft *c);
float craftChargeFraction(const CraftPower *e, const Craft *c);

float craftGroupChargeStored(const CraftPower *e, const Craft *c, int group);
float craftGroupChargeCapacity(const Craft *c, int group);
float craftGroupChargeFraction(const CraftPower *e, const Craft *c, int group);

// How much sunlight a panel is actually in, 0..1, given the day/night light level where the
// craft is and how far it is from the sun.
//
// `light` and `ambient` come straight from sim/daynight.h: `light` is dayNightLightAtPoint's
// return and `ambient` is the DAYNIGHT_AMBIENT floor it never goes below. The floor is
// removed here rather than there because the two want different things from the same number
// — the terrain wants a night side that is still legible, and a panel wants a night side
// that is off. Remapping [ambient, 1] onto [0, 1] gives both from one model, so the panel
// and the ground can never disagree about where the terminator is.
//
// Distance falls off as the inverse square, clamped to at most 1 so that a craft closer to
// the sun than the reference orbit does not generate a number the battery maths has to
// defend against. `sun_dist` at or below zero returns 0.
float electricSolarExposure(float light, float ambient, double sun_dist);

// WATTS a group generates right now. `exposure` is what electricSolarExposure returned;
// RTGs ignore it entirely, which is the entire difference between the two part types.
float craftGroupPowerOutput(const Craft *c, int group, float exposure);
float craftPowerOutput(const Craft *c, float exposure);

// WATTS a group demands right now. `rcs_firing` is the only duty-cycle input, for the reason
// given in the header note — everything else that draws, draws always.
float craftGroupPowerDraw(const Craft *c, int group, bool rcs_firing);
float craftPowerDraw(const Craft *c, bool rcs_firing);

// Advance `dt` seconds of the electrical system for ONE group: generate, spend, and put the
// difference into or take it out of that group's batteries.
//
// Returns the NET watts that reached the batteries — positive charging, negative draining,
// and zero for a group that is exactly in balance or has no electrical hardware at all. The
// caller wants that number for the gauge, and it is also the honest way to say "the panels
// covered it" without a second query.
//
// Charge is clamped at both ends: a full battery does not bank surplus generation, and a
// flat one does not go negative. Demand that could not be met is simply not met — see the
// header on why there is no priority system.
float craftPowerStep(CraftPower *e, const Craft *c, int group,
                     float exposure, bool rcs_firing, float dt);

// Whether this group can still fly itself. True if it has a crewed pod (always — see the
// header), or if it has a probe core and its batteries are above ELECTRIC_DARK_FRACTION, or
// if it has a probe core and no battery capacity at all but is generating enough to cover
// its own draw. False for a group with nothing aboard that can command, which is what a
// dropped booster is.
bool craftGroupIsPowered(const CraftPower *e, const Craft *c, int group, float exposure);

// Put `joules` into, or take them out of, one group's batteries — proportionally across
// every battery in it, and clamped by what is there or what will fit. Returns the amount
// ACTUALLY moved, which is the number the caller has to believe rather than the one it
// asked for. Positive charges, negative drains.
float craftGroupChargeMove(CraftPower *e, const Craft *c, int group, float joules);
