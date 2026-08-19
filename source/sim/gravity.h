// APSIS — the gravity field of one body. Phase 4.5.
//
// Three lines of arithmetic in their own file because they are the three lines that decide
// whether an orbit closes. Phase 4.3 ran on a uniform `(0, -9.81)` and said in
// phys/craftbody.h that 4.5 would replace it with a real field; this is that replacement.
//
// WHERE mu COMES FROM, AND WHY IT IS NOT A NEW NUMBER
// ---------------------------------------------------
// `sim/orbit.h` has always declared `double mu` and nothing anywhere filled it in. Rather
// than invent a planet mass, mu is DERIVED from the two numbers the project already
// committed to: the placeholder surface gravity 9.81 m/s^2 that 4.3 flew on, and the
// terrain's reference radius 318,550 m. `mu = g * R^2` is the definition of surface
// gravity, so the derived field is exactly 9.81 m/s^2 at the pad — every measurement taken
// during 4.4 stays valid — and falls off as 1/r^2 everywhere else, which the uniform field
// did not.
//
//   mu = 9.81 * 318550^2 = 9.9556e11 m^3 s^-2
//
// That makes circular orbital velocity at the surface sqrt(mu/R) = 1768 m/s and escape
// velocity 2500 m/s, which are the figures PLAN.md and external/box2d/APSIS-PATCHES.md
// already quote. Nothing here is a new decision; it is the old decision written down in the
// form the solver needs.
//
// If a real planet mass is ever chosen (Phase 8 gives every body its own), it goes in the
// planet's data and `gravityMu` becomes the fallback for bodies that only have a surface
// gravity quoted.

#pragma once

// The standard gravitational parameter of a body with `surface_g` m/s^2 at `radius` metres.
// Doubles because mu is ~1e12 and a float holds six digits of it.
double gravityMu(double surface_g, double radius);

// Gravitational acceleration, m/s^2, at distance `r` from the centre. Always positive —
// the caller owns the direction, because the caller is the one that knows which frame it
// wants the answer in.
//
// Guards r <= 0 by returning 0 rather than an infinity. A craft is never at the centre of a
// planet, but a re-anchor bug that put it there would otherwise turn into a NaN that
// propagates silently through Box2D and shows up three frames later as a vanished rocket.
double gravityAccel(double mu, double r);
