// APSIS — the terrain contact window. Phase 4.3, and the whole of C17.
//
// C17 says terrain colliders are generated ONLY beneath the craft. The reason is not
// subtle: the planet is 2 million metres around, and a collider per metre of it would be
// two million static fixtures for a rocket that can only ever touch about fifty of them.
// Box2D's broad phase would spend the entire frame on ground the craft is nowhere near.
//
// So the ground the physics knows about is a short polyline — a window — sampled from the
// same terrainHeight() the renderer draws, converted into the physics frame, and rebuilt
// only when the craft approaches its edge. Everything outside the window does not exist as
// far as the solver is concerned, which is correct: the craft cannot reach it this frame.
//
// This module is deliberately Box2D-free. It decides WHERE the ground is and WHEN the
// window is stale; source/phys/craftbody.c is the only thing that turns the result into a
// b2ChainShape. That split is what lets the host suite characterise C17 at all — the craft
// does not move at Phase 4.3, so the rebuild path could not otherwise be exercised until
// 4.4 gave it thrust, and an untested rebuild is how a rocket falls through the floor.
//
// WINDING MATTERS. Box2D takes an edge's normal as (e.y, -e.x) for e = v2 - v1, so the
// ground only pushes UP if the points run in DECREASING x. In the physics frame +x is the
// frame's `right`, which points at decreasing longitude, so sampling longitude ASCENDING
// produces descending x — and that is why the loop runs the way it does rather than the
// other way. Reverse it and the craft falls through a floor that is pushing it down.

#pragma once

#include <stdbool.h>

#include "sim/frame.h"
#include "sim/terrain.h"

// Bounded because b2cAddStaticChain's own limit (B2C_CHAIN_MAX, 64) is a stack buffer and
// refuses anything longer. 48 is under it with room, and over a window a few tens of metres
// wide it puts a vertex roughly every metre — finer than a landing leg is wide.
#define GROUNDWIN_MAX 48

typedef struct {
	// Interleaved x, y pairs in the PHYSICS frame, metres, x DESCENDING. Interleaved
	// rather than two arrays because that is the layout b2cAddStaticChain takes, and a
	// repack per rebuild would be a copy that exists only to undo a choice made here.
	float  xy[GROUNDWIN_MAX * 2];
	int    count;

	float  lo_x, hi_x;      // the span actually covered, physics frame
	double centre_angle;    // the longitude it was centred on
	float  half_width;      // metres, as asked for
} GroundWindow;

// Sample `points` surface points spanning `half_width` metres either side of
// `centre_angle`, in the frame `f`.
//
// Returns the number of points written, or 0 if the request could not be met exactly —
// fewer than 2 points, more than GROUNDWIN_MAX, or a planet with no radius. A refusal
// rather than a clamp: a silently shortened window is a hole in the ground, and a hole in
// the ground is a rocket that vanishes.
int groundWinBuild(GroundWindow *w, const Terrain *t, const PhysFrame *f,
                   double centre_angle, float half_width, int points);

// Is a craft at physics-frame x still comfortably inside this window?
//
// `margin` should be at least the craft's bounding radius, so the answer is about the whole
// rocket rather than about its origin — a craft whose origin is inside the window but whose
// nose is outside it is a craft with a fixture over open space.
bool groundWinCovers(const GroundWindow *w, float craft_x, float margin);
