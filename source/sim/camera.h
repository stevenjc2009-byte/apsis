// APSIS — the camera: where you are looking, how far out, and how that becomes pixels.
// Phase 3.6.
//
// PLAN.md 3.6: *"Camera + zoom. Circle pad pan, L/R zoom (the touchscreen is resistive
// and single-touch — pinch-to-zoom is physically impossible, two touches average to a
// midpoint)."*
//
// This is the step where Phases 3.1–3.5 first become a picture. Terrain strips,
// atmosphere bands and star quads have all been built and asserted on the host for two
// days, and not one of them has been on a screen — because nothing knew where the eye
// was. This file is that.
//
// THE CAMERA IS ALWAYS UPRIGHT RELATIVE TO THE PLANET
// ---------------------------------------------------
// Screen-up is the local radial direction: straight away from the planet's centre,
// always, with no roll. That is not a simplification, it is a load-bearing contract —
// `atmosphere.h` says so in as many words, because the atmosphere band is a
// screen-aligned quad clipped in screen rows, and a rolled camera turns that into a
// rotated quad whose clipping has to be redone in the rotated frame.
//
// It is also what Spaceflight Simulator does, and what makes a 2D planet readable: the
// ground is at the bottom of the screen and space is at the top, wherever on the planet
// you are.
//
// TWO PROJECTIONS, NOT ONE — AND WHY
// -----------------------------------
// The modules built before this one emit their geometry in two DIFFERENT frames, and
// the difference is not an inconsistency to be tidied away:
//
//   `cameraProject`        PLANET-frame offsets from the camera, metres. What
//                          `terrainBuildStrip` emits — `r*cos(theta) - camera.x`. It has
//                          to be planet-frame, because terrain is a function of angle
//                          around the planet and the strip wraps around it.
//                          This projection ROTATES.
//
//   `cameraProjectAligned` SCREEN-ALIGNED offsets from the camera, metres: +x is screen
//                          right, +y is screen up. What `atmosphereBuildBand` emits —
//                          its band spans `±half_w_m` horizontally and `band_lo..band_hi`
//                          vertically, both already measured in screen directions.
//                          This projection does NOT rotate.
//
// Putting the band through the rotating projection would tilt the horizon-hugging
// gradient off the horizon as soon as the camera moved off theta = 90 degrees, and it
// would look almost right near the start position — which is the worst kind of bug.
//
// PIXEL CONVENTION
// ----------------
// Origin at the screen's centre; +x right, +y UP. That matches `Mtx_OrthoTilt(0..W,
// 0..H)` in the renderer, where y = 0 is the BOTTOM row — see scene/spike.c, where the
// terrain sits at low y and the stars at high y.
//
// PAN AND ZOOM ARE BOTH SCALE-FREE, AND BOTH HAD TO BE
// -----------------------------------------------------
// The zoom range is 0.05 m/px to 12,000 m/px — a factor of 240,000. Any control law
// with a fixed metric rate is unusable across that:
//
//   PAN is a fixed number of PIXELS per second (`CAM_PAN_PX_PER_S`), converted to metres
//   through `mpp` at the moment of use. The world therefore slides past at the same
//   visual speed at every zoom. A fixed metres-per-second pan would be a crawl at orbit
//   scale and a teleport on the surface.
//
//   ZOOM is a fixed RATIO per second (`CAM_ZOOM_RATE`, applied through exp()), not a
//   fixed number of metres-per-pixel per second. Every doubling therefore takes the same
//   time wherever you are in the range, and the whole range takes ~5 s. A linear zoom
//   rate spends its entire travel in the last decade of the range and never leaves the
//   launch pad.
//
// PANNING SIDEWAYS FOLLOWS THE CURVE
// -----------------------------------
// Pan is applied in POLAR coordinates — sideways changes the angle, up/down changes the
// radius — not by adding a screen-frame vector to the world position. Adding a vector
// would be a straight line in the planet frame, so panning "along the ground" would
// steadily climb away from it: at 100 km altitude, a 300 km sideways pan would gain
// 46 km of altitude without the player ever touching up. There is an assertion on this.

#pragma once

#include <stdbool.h>

#include "sim/vec2.h"
#include "sim/wvec2.h"

// Pan speed, screen pixels per second at full stick deflection. 240 px/s crosses the
// 400 px screen in 1.7 s, which is brisk without overshooting at the finest zoom.
#define CAM_PAN_PX_PER_S 240.0

// Zoom rate, in e-foldings per second at full press. The range spans ln(240000) = 12.4
// e-foldings, so held L or R takes 12.4 / 2.5 = 5.0 s to cross the whole thing.
#define CAM_ZOOM_RATE 2.5

// The circle pad's rest position is not exactly centre and it drifts with age, so a raw
// reading is never zero. Below this fraction of full deflection the stick is treated as
// released, and the live range is re-scaled to 0..1 above it so the response has no step
// at the edge of the dead zone.
#define CAM_DEADZONE 0.15

// The ground directly under the camera, as an absolute radius from the planet centre, at
// `angle`. `ctx` is whatever was handed to `cameraSetFloor` — the terrain, in practice.
//
// This is a callback rather than a number because the floor depends on WHERE the camera
// ends up, and only cameraPan knows that: it has to be evaluated at the angle AFTER the
// sideways step, not before it. A caller-side clamp applied after the fact would be a
// second pass every caller has to remember, and the one that forgets puts the eye inside
// a mountain — which is exactly the bug this replaces.
typedef double (*CameraFloorFn)(const void *ctx, double angle);

typedef struct {
	wvec2  pos;        // planet-centred, metres. The eye.
	double mpp;        // metres per pixel — the zoom.

	double mpp_min;    // closest zoom allowed
	double mpp_max;    // widest zoom allowed
	double r_min;      // closest the eye may come to the planet centre, metres
	double r_max;      // furthest out it may go, metres

	// Optional terrain-following floor, applied on top of r_min. NULL means r_min alone.
	CameraFloorFn floor_fn;
	const void   *floor_ctx;
	double        floor_clearance;   // metres held between the eye and the ground

	int    screen_w;
	int    screen_h;
} Camera;

// `pos` is planet-centred. A camera exactly at the centre has no defined "up", so
// `cameraUp` and both projections fall back to +y there rather than returning NaN — the
// clamp in `cameraPan` means a live camera never reaches it, but a caller building one
// directly can.
void cameraInit(Camera *c, wvec2 pos, double mpp, int screen_w, int screen_h);

// Zoom limits. Both are metres per pixel, so `mpp_min` is the CLOSEST view.
void cameraSetZoomRange(Camera *c, double mpp_min, double mpp_max);

// Radius limits, metres from the planet centre. Without these, holding the stick down
// walks the eye to the centre of the planet, where `terrainBuildStrip` gives up and
// returns zero vertices — the screen goes empty and nothing says why.
void cameraSetRadiusRange(Camera *c, double r_min, double r_max);

// Terrain-following floor. `r_min` remains a hard backstop below this — the floor raises
// the limit, it never lowers it, so a callback that returns nonsense can only ever keep
// the camera further out, never let it through the ground.
//
// `clearance` is the gap held between the eye and the surface. It is separate from the
// callback so the callback can stay a pure "where is the ground" question.
//
// Passing fn = NULL removes the floor.
void cameraSetFloor(Camera *c, CameraFloorFn fn, const void *ctx, double clearance);

// The radius the floor allows at `angle`: max(r_min, floor(angle) + clearance). Exposed
// because the readout and the tests both want to ask "how close to the ground am I
// allowed to be" without moving the camera to find out.
double cameraFloorRadius(const Camera *c, double angle);

double cameraRadius(const Camera *c);
double cameraAngle(const Camera *c);          // radians, planet frame
wvec2  cameraUp(const Camera *c);             // unit, planet frame, points away from centre
wvec2  cameraRight(const Camera *c);          // unit, planet frame, screen right

// Planet-frame offset from the camera, metres -> pixels from the screen centre, +y up.
vec2 cameraProject(const Camera *c, vec2 local);

// Screen-aligned offset from the camera, metres -> pixels from the screen centre.
// No rotation: +x is already screen right and +y already screen up.
vec2 cameraProjectAligned(const Camera *c, vec2 aligned);

// Pixels from the screen centre -> planet-frame world position. The inverse of
// `cameraProject` plus the camera's own position, in double, for picking and for tests.
wvec2 cameraUnproject(const Camera *c, double px, double py);

// Half the screen's diagonal in metres — the radius of the bounding circle every
// visibility test in terrain_view.c uses. Here so that a caller sizing something to the
// view does not re-derive it and get it subtly different.
double cameraScreenRadius(const Camera *c);

// Applies CAM_DEADZONE and re-scales. Input and output are both -1..1.
double cameraDeadzone(double axis);

// One frame of stick. `pad_x` / `pad_y` are -1..1 and are expected to have been through
// `cameraDeadzone` already. Sideways moves along the arc at constant radius; vertical
// changes the radius. Both clamp.
void cameraPan(Camera *c, double pad_x, double pad_y, double dt);

// One frame of L/R. `dir` is -1 to zoom IN, +1 to zoom OUT, 0 for neither — the sign
// follows metres-per-pixel, not the button. Clamps to the zoom range.
void cameraZoom(Camera *c, int dir, double dt);

// How far the followed craft may drift from the screen centre before the follow reels it
// back in, as a fraction of the SHORTER screen axis. 0.30 of 240 rows is 72 px, so the
// craft always sits inside the middle 144 px of the screen, and there is still room to
// pan the horizon or a landing site into view without fighting the camera for it.
#define CAM_FOLLOW_SLACK 0.30

// Track a moving target — Phase 12.1, the fix for "the camera does not follow the craft".
//
// `prev` and `now` are the target's world positions on the previous and the current
// frame. The camera is moved by the DIFFERENCE, not set to `now`:
//
//   1. It preserves the player's pan exactly. Snapping the eye onto the craft would make
//      the pan stick useless in flight — every pan would be undone on the next frame —
//      and panning is how you look at a landing site or the horizon before committing to
//      it. Riding the delta carries the panned-in offset along, so the view is the craft
//      PLUS wherever the player chose to look from.
//   2. It is frame-rate independent without a filter. The delta IS the craft's motion
//      over the frame that just ran, so a slow frame moves the camera exactly as far as
//      the craft went. A rate-limited chase falls behind at entry speeds — the 8.4 probe
//      measured 466 m of travel in a single frame, 1,864 px at that zoom.
//
// After the ride, the offset from the target is clamped to CAM_FOLLOW_SLACK of the
// shorter screen axis, so a craft under hard acceleration cannot walk off the edge, and a
// player who panned away is brought back to within sight of their rocket rather than left
// staring at empty sky.
//
// The radius limits (`r_min`, `r_max`, and the terrain floor) are re-applied afterwards,
// because the ride is a straight translation and a translation near the surface can push
// the eye into a hill that `cameraPan` would have refused.
//
// A zero-length delta is not a special case: it costs one clamp and holds the craft where
// it is while it sits on the pad.
void cameraFollow(Camera *c, wvec2 prev, wvec2 now);

// The widest zoom at which a planet of radius `r` still fits the screen with `margin`
// times its diameter to spare. Used to set `mpp_max` from the planet rather than from a
// number typed into a header, so a different planet cannot silently break the far end of
// the range.
double cameraFitRadius(const Camera *c, double r, double margin);
