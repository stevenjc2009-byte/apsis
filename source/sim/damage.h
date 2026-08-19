// APSIS — structural failure: which welds a load breaks. Phase 5.3.
//
// PLAN.md 5.3 is one sentence — *"Joint stress breaks welds and splits the body"* — and this
// file is the "joint stress" half of it. The "splits the body" half is sim/staging.h's
// `stagingSplitAt`, which a break and a decoupler both call, because moving a subtree into a
// fresh group is the same operation whichever caused it.
//
// This module is PURE SIM. It holds no Box2D handle, allocates nothing, and is compiled into
// the host suite, so a wrong break is a printed number on the PC rather than a rocket that
// falls apart on a handheld for reasons nobody can reproduce.
//
// THE MODEL, AND WHY IT IS THIS ONE
//
// A welded group is ONE rigid body (5.1) with no Box2D joints in it, so there is no joint
// force to read out of the solver — the number does not exist anywhere and has to be derived.
// It is derived by free-body analysis of the assembly on the ROOT side of the cut:
//
//     F  =  m_root_side * (a - g)  -  T_root_side
//
// `a` is the body's ACTUAL linear acceleration over the last physics step, `g` the local
// gravitational acceleration, and `T_root_side` the thrust made by engines on that side. What
// is left is the force the join has to supply, which is exactly what a join being overloaded
// means.
//
// THE ROOT SIDE AND NOT THE OTHER SIDE, deliberately. The two sides give the same answer only
// when every external force is accounted for, and the one this model does NOT account for is
// GROUND CONTACT — which always acts on the bottom of the stack, i.e. on the side away from
// the root. Taking the root side keeps the unmodelled force out of the sum in exactly the
// case 5.3 exists for: hitting the ground.
//
// A COLLISION IS ALREADY IN `a`, WHICH IS WHY THERE IS NO SECOND IMPACT MODEL. Arresting
// 30 m/s in one 1/60 s substep is 1800 m/s^2, two orders above anything an engine does, so a
// crash reaches this function as an enormous acceleration and needs no separate code path and
// no separate per-part tolerance. See the note on `joint_strength` in sim/part.h.
//
// WHAT IS DELIBERATELY NOT MODELLED
//
//   * **Bending, shear and torsion as separate limits.** A join fails on the MAGNITUDE of the
//     force it must transmit, against one number. A real structure has four different limits;
//     one figure covering all four is the honest simplification for a 2D game in which every
//     part is currently vertical, and it means a sideways impact breaks a rocket instead of
//     being invisible because the axial component happened to be zero.
//   * **Drag on the sub-assembly.** Drag is applied to the whole body at its centre of mass
//     (4.5, sim/aero.h) and is never larger than tens of kilonewtons in this atmosphere,
//     against joins rated in meganewtons. Attributing it per part would need a per-part
//     cross-section that C18's cached whole-group figure does not carry.
//   * **Angular acceleration.** A spinning body loads its joins centripetally. The craft has
//     no attitude control until 5.5, so it barely spins; when it does, this under-reports.
//
// FRAME: `accel` and `gravity` are in CRAFT-LOCAL coordinates — already rotated out of the
// physics frame by the body's angle — because thrust points along the craft's own +Y and
// mixing the two frames is the one mistake that would make a rocket break on the pad.

#pragma once

#include "sim/craft.h"
#include "sim/fuel.h"
#include "sim/vec2.h"

// The force in newtons the join immediately above `slot` has to transmit — a magnitude, so
// it is never negative, and tension and compression are not distinguished (see the header).
//
// Returns 0 for a slot that is not in `group`, for the group's root (which has no join inside
// the group), and for a slot that does not exist. Those are not failures; a root having no
// join above it is the definition of a root.
//
// `group_thrust` is the newtons the WHOLE group produced this step — phys/craftbody.c already
// has it as `cb->thrust`. It is split across the group's engines in proportion to their
// vacuum thrust, which is exact because they share one throttle and one ambient density, and
// it means this file never re-derives the Isp interpolation that sim/fuel.c owns.
float damageJointForce(const Craft *c, const CraftFuel *f, int group, int slot,
                       vec2 accel, vec2 gravity, float group_thrust);

// Every slot in `group` whose join force exceeds its own part's `strength`, written into
// `out` WORST FIRST — most overloaded, measured as force over strength, at index 0. Returns
// how many were written, never more than `max_out`.
//
// Worst first and not slot order, because the caller can only afford so many new bodies in
// one frame (scene/world.c caps at WORLD_BODY_MAX until 5.4 sets a real debris budget). If
// only some of the failing joins can be honoured, the ones that matter are the ones that
// failed hardest — dropping those and keeping a marginal one would read on screen as the
// rocket breaking in the wrong place.
//
// Parts whose `strength` is zero are INDESTRUCTIBLE and never appear here (sim/part.h).
int damageFailedJoints(const Craft *c, const CraftFuel *f, int group,
                       vec2 accel, vec2 gravity, float group_thrust,
                       int *out, int max_out);
