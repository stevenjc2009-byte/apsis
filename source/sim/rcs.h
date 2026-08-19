// APSIS — reaction control: attitude and translation with the main engines off.
//
// Phase 5.5. Gimbal (sim/thrust.h) steers a rocket that is UNDER POWER. The moment the
// engine shuts down a gimbal does nothing at all, and a craft coasting to apoapsis with
// no way to turn is a craft that cannot circularise. RCS is the other half: small fixed
// thrusters that work whether or not anything else is burning.
//
// PURE SIM. Craft-space vectors in, thruster levels out. No Box2D, no input, no fuel.
//
// THE MODEL, AND WHY IT IS THIS ONE
//
// Each thruster is a POSITION, a DIRECTION and a FORCE. It is on or it is off — real cold
// gas thrusters are bang-bang valves, and a proportional model would be a lie that also
// costs a divide per thruster per substep on an in-order ARM11.
//
// A thruster is fired when it HELPS what was asked for, and the test is a sign check:
//
//   - for rotation, the sign of `cross(r, dir)` against the sign of the demand;
//   - for translation, the sign of `dot(dir, demand)`.
//
// That is deliberately not an optimal allocator. A least-squares solve over the thruster
// set would waste less propellant and would also mean a matrix per craft, per split, and a
// failure mode (a singular layout) with no sensible answer. Firing everything that pushes
// the right way is what SFS does, is what a player expects from holding a direction, and
// degrades gracefully: a craft with a stupid thruster layout wastes gas and still turns.
//
// CROSS-COUPLING IS NOT CANCELLED, and that is a stated choice. Firing four thrusters to
// yaw left will usually also nudge the craft sideways a little, because the layout is
// rarely perfectly balanced. Cancelling that would need the allocator above. The residual
// is small, it is physical, and hiding it would make a badly-built rocket feel identical
// to a well-built one — which removes the reason to build a good one.
//
// WHAT IS DELIBERATELY NOT HERE
//
// No propellant. RCS burning monopropellant is a resource system, and 5.5 is the actuator.
// No deadzone: the caller owns the stick, and a deadzone applied twice is a control that
// feels dead. No SAS or hold-attitude autopilot — that decides what to ASK for, and this
// file only answers what was asked.

#pragma once

#include <stdbool.h>

#include "sim/thrust.h"
#include "sim/vec2.h"

// A craft's thrusters are few — this is a budget, not a design limit on the game.
#define RCS_MAX 32

typedef struct {
	vec2  at;      // thruster position in craft space, metres
	vec2  dir;     // unit vector the REACTION acts along, craft space
	float force;   // newtons when open
} RcsThruster;

// How hard a thruster has to help before it is worth opening its valve.
//
// Without this, a thruster mounted almost exactly on the line through the centre of mass
// fires for a rotation it contributes nothing to, and a craft translating "up" opens every
// thruster that is not pointing exactly down. Both waste gas and both add cross-coupling
// for no authority. The figure is a fraction of the thruster's own maximum contribution.
#define RCS_HELP_EPS 0.05f

// Decide which thrusters to open.
//
// `rotate` is the attitude demand, [-1, 1], POSITIVE COUNTER-CLOCKWISE — the same sign as
// torque everywhere else in this project. `translate` is a craft-space translation demand;
// only its direction is used, so a stick at half deflection translates at full thrust in
// that direction rather than at half. (Bang-bang: see the header. Modulating the FORCE is
// not something a valve can do; modulating the DUTY CYCLE is, and belongs to whatever asks
// for the demand.)
//
// Fills `out_level[i]` with 1.0 or 0.0 for each thruster and returns how many were opened.
// Returns 0 and writes nothing on a NULL array or n <= 0; clamps n to RCS_MAX.
int rcsSolve(const RcsThruster *t, int n, vec2 centre,
             float rotate, vec2 translate, float *out_level);

// The force and torque a set of levels actually produces, about `centre`.
//
// Separate from rcsSolve because the demand and the RESULT are different things and a
// craft whose thruster layout cannot produce what was asked must report what it really
// did — the HUD reads this, not the demand. `level` may be NULL, meaning every thruster
// is open.
Wrench rcsResultant(const RcsThruster *t, const float *level, int n, vec2 centre);

// The largest torque this layout can produce in one direction, N*m, about `centre`.
//
// `ccw` picks the direction. This is the "can this craft turn at all, and how fast" number:
// zero means the layout has no rotational authority whatsoever, which is a craft the player
// must be able to find out about before launch rather than after.
float rcsTorqueAuthority(const RcsThruster *t, int n, vec2 centre, bool ccw);
