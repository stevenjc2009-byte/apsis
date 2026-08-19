// APSIS — the day/night terminator. Phase 3.7.
//
// PLAN.md 3.7: *"Day/night terminator as a vertex-colour ramp (no fragment shader
// available)."* The parenthesis is the whole design constraint. The PICA200 has no
// programmable fragment stage — only fixed-function TEV combiners — so there is nowhere
// to evaluate a lighting term per pixel. Every shade on the screen has to arrive as a
// vertex colour, computed on the ARM11, or be baked into a texture.
//
// That rules out the obvious implementation (a shadow gradient sampled per fragment) and
// leaves this: one scalar light level per terrain rung, multiplied into the colour the
// renderer was going to push anyway. It costs no extra vertices, no extra draw calls and
// no extra texture — the terminator is free except for the arithmetic below.
//
// THE SUN IS A DIRECTION, NOT A POSITION
// ---------------------------------------
// At the 1:20 system scale the home planet's orbit is 7.5e9 m and the planet is 318,550 m
// across. The sun's direction therefore changes by 318550 / 7.5e9 = 4.2e-5 rad — 8.8 arc
// seconds — from one limb to the other. Treating the sun as infinitely far away is
// accurate to a ten-thousandth of a degree, and it turns the whole lighting model into a
// single dot product against a constant unit vector.
//
// WHY THE RAMP IS IN COSINE SPACE, AND WHY IT IS NOT LAMBERT
// -----------------------------------------------------------
// The obvious physical model is Lambert: brightness = max(0, cos psi), where psi is the
// angle from the sub-solar point. On a 3D sphere lit from one side that is correct and it
// is what you want.
//
// APSIS is not looking at a 3D sphere. It is a 2D side view of a landscape, and Lambert
// applied to it means the ground dims steadily from noon to dusk across a whole quarter
// of the planet — so standing 40 degrees from the sub-solar point, in broad daylight, the
// ground would be at 77% brightness and falling, for no reason a player can see. What
// Spaceflight Simulator shows, and what reads correctly, is a day side that is simply
// LIT, a night side that is simply DARK, and a defined band between them.
//
// So the ramp is a smoothstep across a band centred on the terminator, and `cos psi` is
// used only as the coordinate to run it along — it is the cheapest available measure of
// "how far round the planet from the sub-solar point", available from one dot product
// with no atan2 anywhere.
//
// The band's half-width is specified as an ANGLE and converted with sin() at init.
// Near the terminator psi is 90 degrees, and cos(90 +/- w) = -/+ sin(w), so an angular
// half-width w becomes a cosine half-width sin(w). Specifying it in radians of longitude
// is the only form anyone can reason about: DAYNIGHT_TWILIGHT below is 0.12 rad, which on
// this planet is 38.2 km of ground, and that is a sentence with a meaning.
//
// WHY SMOOTHSTEP AND NOT A LINEAR RAMP
// -------------------------------------
// A linear ramp is C0 but not C1: its slope jumps from 0 to constant at the day edge and
// back to 0 at the night edge. Across a planet-wide gradient that kink is visible as a
// pair of hard lines where the shading changes rate — the same Mach banding that makes
// linear gradients look cheap. Smoothstep (3s^2 - 2s^3) has zero derivative at both ends,
// so it joins the flat day and flat night sides invisibly. There is an assertion on the
// derivative at both joins.
//
// ONE LIGHT PER RUNG, NOT PER VERTEX
// -----------------------------------
// The terrain strip emits two vertices per rung — the surface point and the skirt point
// directly below it at the same longitude. Both take the light computed from the SURFACE
// point. Computing the skirt's own light would be wrong as well as slower: zoomed out the
// skirt collapses to a fan converging on the planet's CENTRE, where there is no longitude
// and no normal, so a per-vertex evaluation would shade the fill by where its degenerate
// inner point happened to land.

#pragma once

// Angular half-width of the terminator band, radians of longitude. 0.12 rad is 6.9
// degrees; on the 318,550 m home planet that is 38.2 km of ground, so the transition
// takes a real journey to cross on foot and is a clean soft edge from orbit. Earth's
// civil twilight is about 6 degrees, so this is roughly life-sized rather than picked to
// look nice.
#define DAYNIGHT_TWILIGHT 0.12

// Light level on the night side. NOT zero: a planet whose dark half is pure black is
// indistinguishable from a hole in the star field, and there is no way to tell you are
// approaching ground you cannot see. 0.15 takes the terrain's daylight (0.42, 0.38, 0.34)
// down to (0.063, 0.057, 0.051) — legible against the sky, obviously night.
#define DAYNIGHT_AMBIENT 0.15f

typedef struct {
	// Unit vector pointing at the sun, in the planet frame. Stored rather than the angle
	// because every query wants the vector and none of them wants the angle.
	double sun_x, sun_y;
	double sun_angle;     // kept for the readout and for round-tripping

	// The terminator half-width in COSINE units — sin(angular half-width). Precomputed
	// because it is a constant of the configuration and the per-vertex path is hot.
	double cos_halfwidth;

	float ambient;        // night-side level, 0..1
} DayNight;

// `twilight` is the angular half-width in radians; `ambient` the night-side level.
// A twilight of 0 gives a hard terminator — supported, and the tests use it to prove the
// band is doing something.
void dayNightInit(DayNight *d, double sun_angle, double twilight, float ambient);

// Moves the sun. Nothing in Phase 3 calls this — the terminator is static, because a day
// length is a Phase 6 decision that belongs with time warp, not a number invented here.
// It exists so that when time does arrive, the sun moves by setting one angle.
void dayNightSetSunAngle(DayNight *d, double sun_angle);

double dayNightSunAngle(const DayNight *d);

// The light level, 0..1, from the cosine of the angle to the sub-solar point. This is the
// hot path: a caller that already has the surface radius in hand (the renderer does, it
// needs it for the atmosphere's ground clip) computes `dot / radius` itself and calls
// this, paying no second sqrt.
float dayNightLightFromCos(const DayNight *d, double cos_psi);

// The light level at a planet-frame POINT. Only the direction matters — the magnitude
// divides out — so this is safe to call with a point at any radius. Returns the night
// level at the exact planet centre, where there is no direction to speak of, rather than
// dividing by zero.
float dayNightLightAtPoint(const DayNight *d, double px, double py);

// The light level at a planet-frame ANGLE. The form the tests and the readout want, and
// the slow one: it costs a cos() that the point and cosine forms do not.
float dayNightLightAtAngle(const DayNight *d, double angle);
