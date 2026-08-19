// APSIS — the trajectory line, turned into vertices. Phase 6.2, the emitting half of C9.
//
// sim/trajectory.c decides WHERE the points go and WHICH segments can be seen. This file
// does the two things that cannot be host-tested because they need citro3d's types: it
// projects world points through the Camera, and it extrudes each surviving segment into
// a quad.
//
// ⚠ THE PICA200 HAS NO LINE PRIMITIVE. This is the fact that shapes the whole file. A
// "200-point trajectory" is 199 quads and 1194 vertices, every one of them alpha
// blended, and Phase 1 measured it as the second-largest vertex producer in the entire
// worst-case scene. There is no cheap way to draw a line here — there is only drawing
// fewer of them, which is what C9 is for.
//
// One consequence worth stating because it is easy to forget when reading the numbers
// below: the cull saves VERTEX and FILL cost, not sampling cost. Every point is still
// sampled (that is one conic evaluation, measured under 0.2 ms for 200 in Phase 2.5);
// what a rejected segment skips is six vertices and its share of the blended fill, which
// is the expensive half on this GPU.

#pragma once

#include "gfx/vertex.h"
#include "sim/camera.h"
#include "sim/wvec2.h"

typedef struct {
	// Half the drawn line width, in pixels. 1.5 gives a 3 px line, which is what the
	// Phase 1 spike used and what reads legibly on a 400x240 top screen.
	float half_w;

	// Line colour, 0..1.
	float r, g, b;

	// Alpha at the craft end and at the far end of the sampled span. Interpolating
	// between them fades the line away from the rocket, which is how the player can tell
	// which way round the orbit they are going — a uniform ring cannot show direction.
	float a_head;
	float a_tail;
} TrajStyle;

// Vertices per emitted segment: two triangles.
#define TRAJ_VERTS_PER_SEG 6

// Projects `pts` (planet-frame world positions, as produced by trajSample) through
// `cam`, drops every segment that cannot put a fragment on screen, and writes
// TRAJ_VERTS_PER_SEG vertices for each survivor.
//
// Returns the number of vertices written. `*culled`, if given, receives the number of
// segments REJECTED — which is the instrument for C9, because a cull that silently does
// nothing and a cull that is working both draw a correct-looking line. `*emitted`, if
// given, receives the number kept.
//
// Emission stops on a whole segment when `max` would be exceeded, never mid-quad: half a
// quad is a stray triangle across the screen, which is far more alarming than a
// trajectory that stops short.
int trajDrawBuild(const wvec2 *pts, int count, const Camera *cam,
                  int screen_w, int screen_h, const TrajStyle *style,
                  Vertex *out, int max, int *emitted, int *culled);
