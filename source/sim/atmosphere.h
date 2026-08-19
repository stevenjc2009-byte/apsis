// APSIS — atmosphere as one pre-baked gradient quad. Phase 3.4, constraint C11.
//
// PLAN.md 3.4: *"One pre-baked gradient quad, clipped to the visible band, skipped when
// outside."* Verified by: *"overdraw meter — atmosphere adds at most 1.0 to the overdraw
// factor."*
//
// WHY A TEXTURE AND NOT VERTEX COLOURS
// ------------------------------------
// Atmospheric density falls off exponentially. A quad has four corners, so vertex colours
// can only ever give a LINEAR ramp, and the PICA200 has no programmable fragment shader to
// fix that up. So the exponential is baked once at startup into a column of texels and the
// quad samples it. One quad, four vertices, one draw call, no texture change — the
// gradient costs the same whatever shape it is.
//
// "Pre-baked" is the whole point: `atmosphereBakeGradient` runs once at init. Nothing in
// the per-frame path evaluates an exp().
//
// WHAT C11 ACTUALLY BUYS
// ----------------------
// A full-screen alpha quad is the single most expensive thing a 2D game can draw on this
// hardware — it is 96,000 blended pixels whatever else is happening, and the Phase 1
// measurement already carries one. C11 says: draw the band, not the screen.
//
//   1. SKIPPED ENTIRELY when the camera is above the top of atmosphere. From out there the
//      quad is not clipped small, it is not emitted at all — zero vertices, zero fill.
//   2. CLIPPED TO THE BAND when inside: the quad spans the screen horizontally but only
//      the rows between the ground and the top of atmosphere. Above the atmosphere is
//      space and below it is opaque ground; both are wasted fill.
//
// The overdraw contribution is therefore `band_height_px / screen_h`, which is <= 1.0 by
// construction and usually far less. That is the plan's criterion, and it is geometry
// rather than a measurement, so it is checked on the host.
//
// THE BOTTOM EDGE IS A CURVE, AND IS CLIPPED AS ONE
// -------------------------------------------------
// The ground is not a horizontal line on screen — it falls away towards both edges. Clip
// the band at the ground directly below the camera and a wedge of sky at each corner goes
// unpainted. So the bottom clip uses the ground's LOWEST point across the screen width,
// `sqrt(r_ground^2 - (w/2)^2) - rc`, which is exact and costs one sqrt per frame.
//
// The atmosphere is drawn BEFORE the terrain, so the band running slightly under the
// ground is hidden rather than wrong.
//
// DEPENDS ON THE CAMERA BEING UPRIGHT
// -----------------------------------
// The band is a screen-aligned quad, which is only correct while screen-up is the local
// radial up. That is how the camera behaves near a planet and it is 3.6's job to keep it
// that way. If 3.6 ever lets the camera roll relative to the planet, this becomes a
// rotated quad and the clipping has to be redone in the rotated frame.

#pragma once

#include <stdbool.h>

#include "sim/vec2.h"

// Texels in the baked gradient column. 32 matches the atlas cell size, and over a 50 km
// atmosphere it is 1.6 km per texel — well under a pixel at every zoom where the
// atmosphere is on screen at all, and bilinear filtering smooths the rest.
#define ATMO_GRADIENT_ROWS 32

// Earth's sea-level density, kg/m^3, and the value `atmosphereInit` leaves in `rho0`.
// aero.h's AERO_RHO0 is this, so the number exists in exactly one place.
#define ATMO_DEFAULT_RHO0 1.225

typedef struct {
	double radius;        // the planet's reference radius, metres
	double height;        // top of atmosphere, metres ABOVE the reference radius
	double scale_height;  // density e-folding height, metres

	// Density AT the surface, kg/m^3. `atmosphereDensity` is normalised 0..1 and knows
	// nothing about this; aero.c multiplies by it to get real kg/m^3.
	//
	// 8.1 ADDED THIS. Until the solar system existed there was one atmosphere, so aero.c
	// carried Earth's 1.225 as the compile-time constant AERO_RHO0 and that was honest.
	// With eight bodies it stops being honest: Venus's air is 53x Earth's at the surface
	// and Mars's is 1/60th of it, and a Mars entry that decelerates like an Earth entry
	// is not Mars. `atmosphereInit` defaults this to AERO_RHO0, so every caller written
	// before 8.1 behaves exactly as it did.
	double rho0;

	unsigned char colour[3];   // sky colour where the atmosphere is densest
} Atmosphere;

typedef struct {
	vec2  pos;      // local float metres, relative to the camera — same as the terrain strip
	float u, v;
} AtmoVertex;

typedef struct {
	bool   visible;        // false = C11 emitted nothing at all this frame
	bool   camera_outside; // true = the skip was the "camera above the atmosphere" case

	double band_lo, band_hi;   // the clipped band, metres relative to the camera, +up
	double band_px;            // its height in pixels
	double overdraw;           // band_px / screen_h — the plan's criterion
	double v_lo, v_hi;         // the gradient range the clipped band samples
} AtmoBandInfo;

void atmosphereInit(Atmosphere *a, double radius, double height, double scale_height,
                    unsigned char r, unsigned char g, unsigned char b);

// Normalised density at an altitude above the reference radius: 1.0 at the ground, and
// EXACTLY 0.0 at the top of atmosphere. The zero at the top matters — an exponential that
// merely gets small leaves a visible hard edge where the quad stops.
double atmosphereDensity(const Atmosphere *a, double altitude);

// Bakes the gradient column. Writes `rows * 4` bytes as RGBA8.
// **Row 0 is the GROUND (densest, opaque) and row `rows-1` is the top (alpha 0).**
// The caller decides how that maps to V; see atlas.c.
void atmosphereBakeGradient(const Atmosphere *a, unsigned char *rgba, int rows);

// Builds the band for one view. Writes 4 vertices in triangle-strip order
// (bottom-left, bottom-right, top-left, top-right) and returns the number written —
// 4, or 0 when C11 skips it.
//
// `camera_radius` is the camera's distance from the planet centre; the band is
// screen-aligned, so nothing else about the camera's position matters.
//
// `ground_radius` is the LOWEST surface radius currently on screen — read it off the
// terrain strip that was just built. It is a per-frame value rather than a property of
// the planet on purpose: using the height envelope's global minimum makes the bottom
// clip 8 km too generous and C11 stops clipping anything at close zoom, which is where
// the fill actually costs something. Passing the reference radius is a safe, if weaker,
// fallback before a strip exists.
int atmosphereBuildBand(const Atmosphere *a, double camera_radius, double ground_radius,
                        double mpp, int screen_w, int screen_h,
                        AtmoVertex *out, AtmoBandInfo *info);
