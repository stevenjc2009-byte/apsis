// APSIS — the astronaut outside the rocket. P23.
//
// steve asked for this in half a sentence on 2026-08-24, at the end of the overnight brief:
// *"maybe add some sort of astronaut leaving the command pod so you can walk around and
// stuff."* This is that astronaut, and this header is the whole of what it IS. The drawing
// and the key bindings live in scene/world.c, because those need the camera, the atlas and
// the terrain; everything below needs none of them, which is why it is here and testable.
//
// WHAT AN ASTRONAUT IS, IN THIS GAME
// -----------------------------------
// A LONGITUDE. Not a Box2D body, not a craft, not a part — one angle around the primary,
// plus which way it is facing and how far through its walk cycle it is. The figure is drawn
// standing on terrainRadiusAt(theta), the same way the launchpad is seated (scene/world.c's
// "THE FRAME"), so it follows hills and crater rims for free and can never sink into the
// ground or float above it.
//
// THAT IS A DELIBERATE FLOOR, NOT A SHORTCUT. The alternative was a real dynamic body with
// contact, friction and a jump — which is a platformer, on a machine whose physics budget is
// already spent on the rocket, and which steve did not ask for. He asked to leave the pod and
// walk around. Walking around is what this does, and it does it exactly, with no way to fall
// through the planet and no second solver to keep in step.
//
// WHY IT IS AVAILABLE ONLY WHEN LANDED
// -------------------------------------
// Because a longitude is not a trajectory. An astronaut who stepped out in orbit would be
// standing on the ground a hundred kilometres below the ship, which is not "floating free" —
// it is a bug that looks like a feature until the player zooms out. scene/world.c gates the
// hatch on worldCraftLanded() and on the craft actually carrying a CREWED pod, and this
// module simply never turns on without being asked.
//
// SIGN CONVENTION, WHICH IS THE ONE THING EASY TO GET WRONG
// ----------------------------------------------------------
// Screen-right is DECREASING theta (sim/camera.h, and scene/world.c's pad frame says the same
// in its own words). So a stick pushed right walks theta DOWN. `evaWalk` takes the stick, not
// an angle, precisely so that this sign is written once, here, and no caller can disagree
// with the launchpad about which way right is.

#pragma once

#include <stdbool.h>

// Metres of ground covered per second at full stick. A spacesuit walk, not a sprint: 2.4 m/s
// is a brisk human pace and it is also slow enough that the 12 m of screen either side of the
// rocket at flight zoom takes a couple of seconds to cross, which is what makes the walk
// readable rather than a twitch.
#define EVA_WALK_MPS   2.4f

// How far along the surface the astronaut appears when the hatch opens, screen-right of the
// craft. Clear of the widest stock stack (tank_wide is 4 m across, so 2 m of half-width) with
// enough air left that the figure is not standing inside an engine bell.
#define EVA_EXIT_M     5.0f

// How close, in metres of ground, the astronaut has to be to the craft to climb back in. It
// is larger than EVA_EXIT_M on purpose: stepping out and immediately pressing board again
// must work, and a boarding radius tighter than the exit offset would make the first press
// after every hatch opening a silent refusal.
#define EVA_BOARD_M    7.0f

// The figure's full height in metres, boots to helmet crown. A suited astronaut is about
// this; it is also the number the draw code scales every limb off, so changing it here
// changes the whole figure and nothing else.
#define EVA_HEIGHT_M   1.9f

// One full stride per this many metres walked. Two strides to cover a body length reads as
// walking; far fewer reads as skating and far more as running on the spot.
#define EVA_STRIDE_M   1.1f

typedef struct {
	// Outside the craft. Everything else in this struct is meaningless while false, and
	// evaExit is the only thing that sets it.
	bool   on;

	// Where the astronaut is standing: an angle about the primary's centre, the same frame
	// terrainRadiusAt speaks. Not clamped or wrapped — the caller only ever takes its cos
	// and sin, and wrapping it would put a seam in the one place a walker could cross it.
	double theta;

	// -1 walking screen-LEFT, +1 walking screen-RIGHT. Held through a stop, so an astronaut
	// standing still keeps looking the way they last went instead of snapping to a default.
	float  facing;

	// 0..1 through the walk cycle, advanced by DISTANCE and not by time — so the legs stop
	// when the stick does, and a half-speed walk swings at half the rate rather than moon-
	// walking. Wraps rather than saturating.
	float  step;
} Eva;

// Back to nothing: inside the craft, facing right, mid-stride reset. Called on world load and
// whenever the flown craft goes away underneath the astronaut.
void evaReset(Eva *e);

// Open the hatch. `craft_theta` is the flown craft's longitude and `primary_r` the body's
// reference radius, both needed because the exit offset is specified in METRES of ground and
// has to become an angle. Facing is set to +1 — the astronaut steps out to the right and is
// therefore looking that way.
//
// Idempotent while already out: re-exiting would teleport a walker back to the ship, which is
// a control that undoes the player's last twenty seconds by accident.
void evaExit(Eva *e, double craft_theta, double primary_r);

// Climb back in. Refuses, returning false, unless the astronaut is actually within
// EVA_BOARD_M of the craft — so the caller can print the refusal rather than guessing.
bool evaBoard(Eva *e, double craft_theta, double primary_r);

// Advance one frame. `stick` is the circle pad's x in -1..1 ALREADY dead-zoned; the sign
// convention above is applied here and nowhere else. A zero stick advances nothing at all,
// including the walk phase.
void evaWalk(Eva *e, float stick, float dt, double primary_r);

// Metres of ground between the astronaut and the craft, always positive, taking the short way
// round the planet. This is the number the board test and the on-screen prompt both read, so
// they cannot disagree about what "close enough" means.
double evaArcToCraft(const Eva *e, double craft_theta, double primary_r);
