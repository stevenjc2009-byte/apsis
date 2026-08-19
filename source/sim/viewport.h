// APSIS — the screen-rect reject. Phase 4.7, constraint C1.
//
// C1: *"Every part, plume, marker and terrain chunk is screen-rect tested before it
// generates a single vertex."*
//
// WHY THIS IS ONE FUNCTION AND NOT FOUR
//
// It was very nearly two. 4.6 wrote this test inside sim/plume.h as `plumeOnScreen`
// because that was the only caller; 4.7 needs the identical test for parts. Two copies of
// a screen-rect predicate is how the two quietly stop agreeing — one gets a tolerance
// added, the other does not, and a rocket's flame culls a frame before or after the
// rocket does. So it moved here, with the plume tests moving with it, and every future
// caller (Phase 6's markers and trajectory nodes, Phase 7's editor palette) gets the same
// arithmetic rather than its own.
//
// WHY A CIRCLE AND NOT THE REAL RECTANGLE
//
// Everything this culls is a quad that ROTATES with its craft, so the exact test is the
// projected rectangle's bounds, which costs a min and a max over four corners — i.e. it
// costs building the corners, which is the work the cull exists to avoid. A circumscribed
// circle needs only the two projected half-axes, which the caller has to compute anyway
// to build the quad if it is accepted.
//
// The error is one-sided by construction: a circle round a rectangle is always at least
// as big as the rectangle, so this test never rejects something that is visible. It only
// ever ACCEPTS something that is just off screen, and the cost of that is six vertices.
// The other way round — a test that is a little too tight — pops sprites out at the
// screen edge, which is a bug a player sees.
//
// WHAT IT DOES NOT DO
//
// No sub-pixel reject. Something whose projected size is under a pixel is still accepted
// here, because throwing it away is C3 and belongs to Phase 6 along with the icon
// promotion that has to come with it — a rocket that vanishes at map zoom instead of
// becoming a dot is not a cull, it is a missing feature.

#pragma once

#include <stdbool.h>

#include "sim/vec2.h"

// True if a quad centred at `centre` with circumscribed radius `radius` can touch the
// screen. `centre` is in CAMERA pixels — origin at the screen CENTRE, +y up, which is
// what cameraProject returns — and `radius` is in pixels too.
//
// A negative radius is clamped to zero rather than subtracted, so a caller that computes
// its radius from a degenerate quad gets "a point" and not an inverted test that culls
// the middle of the screen.
bool viewportAccepts(vec2 centre, float radius, int screen_w, int screen_h);

// The circumscribed radius of a quad whose projected half-axes are `ax` and `ay`.
//
// |ax| + |ay| rather than sqrt(|ax|^2 + |ay|^2): the true circumscribed radius of the
// parallelogram is |ax + ay| or |ax - ay|, whichever is longer, and the sum bounds both
// by the triangle inequality without a second sqrt or a branch. Slightly generous, which
// is the safe direction — see the header note.
float viewportRadius(vec2 ax, vec2 ay);
