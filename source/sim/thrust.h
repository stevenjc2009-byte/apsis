// APSIS — where the engines push, which way, and what that does to the rocket's attitude.
//
// Phase 5.5. 4.4 already applied thrust PER ENGINE at each engine's own position rather
// than as one lumped force at the centre of mass, so an off-centreline engine already
// yawed the craft. What it could not do is AIM: every engine pointed along its part's
// fixed rotation, so a rocket had no way to steer and no way to hold an attitude. This
// file is the aiming, and the arithmetic that turns a set of aimed engines into the two
// numbers a rigid body actually wants — a resultant force and a resultant torque.
//
// PURE SIM. No Box2D, no citro3d, no camera. Everything here is craft-space vectors and
// scalars, which is what lets a gimbal that steers the wrong way be a failing assertion
// on the PC rather than a rocket that corkscrews on a handheld.
//
// WHY A WRENCH AND NOT "JUST CALL ApplyForce PER ENGINE"
//
// phys/craftbody.c can and does call `b2cBodyApplyForceLocal` once per engine, and that
// is still how the force reaches the solver. But sim/damage.h (5.3) needs the AXIAL
// thrust to compute joint stress, the HUD needs a total, and 5.5 needs to know how much
// TORQUE the gimbal is actually producing — three readers of the same sum. Computing it
// once, here, as a resultant means those three cannot disagree; the alternative is three
// loops over the engine list with three chances to filter the group differently.
//
// SIGN CONVENTION, stated once because it is the thing that gets flipped:
//
//   - Craft space has +Y along the rocket's own "up", the way its engines push it.
//   - A part's `thrust points along local -Y` (part.h) describes where the EXHAUST goes;
//     the reaction on the vehicle is +Y.
//   - Torque is positive COUNTER-CLOCKWISE, matching v2Cross and matching Box2D.
//   - A gimbal command of +1 deflects the thrust vector counter-clockwise by the part's
//     full range. Because the engine is BELOW the centre of mass on any normal rocket,
//     that produces a NEGATIVE (clockwise) torque — the nozzle swings one way and the
//     nose goes the other. That inversion is real, it is not a bug, and it is the reason
//     tests/test_thrust.c asserts on the sign of the torque and not just its size.
//
// WHAT IS DELIBERATELY NOT HERE
//
// No throttle curve, no Isp, no fuel: `engineThrust` (sim/engine.h) already owns how many
// newtons an engine makes at a given throttle and air density, and duplicating any of it
// here would be a second answer to a question that has one. This file takes the newtons
// as given and only decides where they point and what they twist.
//
// No autopilot and no control loop. 5.5 is the actuators. Something that decides what
// deflection to ASK for is a later phase's problem.

#pragma once

#include "sim/vec2.h"

// One engine's contribution, in craft space.
typedef struct {
	vec2  at;      // where it pushes — the engine's application point, metres
	vec2  dir;     // unit vector the REACTION acts along (not where the exhaust goes)
	float force;   // newtons, already throttled and already density-corrected
} ThrustPoint;

// The resultant of a set of thrust points, about a chosen centre.
//
// `torque` is about that centre and nothing else, which is why the centre is an argument
// rather than assumed: the solver wants it about the centre of MASS, and a centre of mass
// that slides as the tanks drain (4.4) is not a constant this file could hold.
typedef struct {
	vec2  force;    // N
	float torque;   // N*m, positive counter-clockwise
} Wrench;

// The deflection, in radians, that a gimbal command produces on an engine with this range.
//
// `command` is the player's axis, clamped to [-1, 1]; `range_rad` is the part's mechanical
// limit and is clamped at zero, so a non-gimballed engine handed a full-deflection command
// returns exactly 0 rather than a small wrong angle. Both clamps are here, in one place,
// because a command that arrives out of range from an analog stick is normal input and not
// a caller error worth an assertion.
float thrustGimbalAngle(float command, float range_rad);

// The unit direction an engine's reaction acts along, in craft space, for a part mounted at
// `part_rot` and gimballed by `gimbal_rad`.
vec2 thrustDirection(float part_rot, float gimbal_rad);

// Sum `n` thrust points into one force and one torque about `centre`.
//
// Returns a zero wrench for n <= 0 or a NULL array. Points with zero force still cost a
// couple of multiplies rather than being branched around: n is the engine count of one
// welded group, and a predictable loop beats a branch on an in-order ARM11.
Wrench thrustResultant(const ThrustPoint *tp, int n, vec2 centre);

// The component of a wrench's force along the craft's own +Y.
//
// This is the number sim/damage.h means by "thrust": joint stress is resolved along the
// craft's axis, so a gimballed engine contributes less to it than its full magnitude, and
// using the magnitude instead would over-report the stress on every join the moment the
// player touched the stick.
float thrustAxial(Wrench w);
