// APSIS — engine performance. Phase 4.4.
//
// One idea, and everything here follows from it: an engine has a fixed MASS FLOW at full
// throttle, and how much thrust that flow produces depends on where it is. Specific impulse
// is thrust per unit of propellant weight flow, so
//
//     thrust = throttle * mdot_max * Isp * g0        mdot_max = thrust_vac / (Isp_vac * g0)
//
// which means an engine quoted at 120 kN in vacuum and with Isp 285 s vacuum / 250 s sea
// level makes 120000 * 250/285 = 105.3 kN on the pad, from the same propellant flow. That
// is the Kerbal/SFS model, it is the physically standard one, and it is what makes a first
// stage feel different at altitude without a second set of numbers in data/parts.txt.
//
// AMBIENT PRESSURE IS TAKEN AS sim/atmosphere.h's NORMALISED DENSITY — 1.0 at the reference
// radius, falling exponentially, 0 above the atmosphere. Density and pressure both fall off
// on the same scale height in an isothermal atmosphere, so within the fidelity of a 2D
// handheld game they are the same curve, and using the one that already exists (and already
// has host tests behind it) beats introducing a second one that would have to agree with it.
//
// This header is pure arithmetic over a Part. It holds no state, allocates nothing and does
// not know what a craft is — sim/fuel.h is where "how much is left" lives, and
// phys/craftbody.c is the only thing that turns a force into motion.

#pragma once

#include "sim/part.h"

// Standard gravity, the CONSTANT in the definition of specific impulse. It is 9.80665 by
// definition and has nothing to do with the local gravity of any planet — an engine's Isp
// does not change because it is orbiting a smaller world. Deliberately not the same symbol
// as phys/craftbody.h's CRAFTBODY_G, which is a local acceleration and a placeholder.
#define ENGINE_G0 9.80665f

// True for a part that produces thrust at all.
bool engineIsEngine(const Part *p);

// Specific impulse in seconds at a given normalised ambient density (1.0 at the ground,
// 0.0 in vacuum). Linear between the part's sea-level and vacuum figures. Clamped, so a
// density from below the reference radius — which terrain relief makes possible — cannot
// produce an Isp better than sea level.
float engineIsp(const Part *p, float density_norm);

// Propellant mass flow at FULL throttle, kg/s. Constant: it does not vary with altitude,
// which is the whole point of the model. Returns 0 for a part that is not an engine.
float engineMassFlowMax(const Part *p);

// Newtons at a given throttle (0..1) and ambient density. Throttle is clamped.
float engineThrust(const Part *p, float throttle, float density_norm);
