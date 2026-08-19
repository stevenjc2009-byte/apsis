// APSIS — the physics frame. Phase 4.3.
//
// Box2D is a FLAT world: gravity is a constant vector, positions are 32-bit floats, and a
// body 318 kilometres from the origin has centimetre precision at best. APSIS's world is a
// disc — "down" is a different direction at every longitude, and the planet's radius is
// 318,550 m. Handing Box2D planet-frame coordinates directly would be wrong twice over.
//
// So the physics runs in a LOCAL Cartesian frame that is planted on the surface under the
// craft: the origin is a point at a chosen longitude and radius, +y is straight up there,
// and +x runs along the ground. Inside that frame the planet is locally flat, gravity is a
// constant (0, -g), and every coordinate Box2D sees is a small number of metres. The frame
// is re-planted when the craft wanders far from it — the same floating-origin idea as 2.1,
// applied to the solver instead of the renderer.
//
// This header is deliberately Box2D-free and float/double-honest so the host suite can
// characterise the transform. The transform is exactly the class of thing that looks right
// and is quietly mirrored or rotated a quarter turn: Phase 4.2 shipped a rocket lying on
// its side for precisely that reason, and it was caught by a screenshot rather than by a
// test. This time there are tests.
//
// THE BASIS IS THE CAMERA'S BASIS. sim/camera.c defines up = normalize(pos) and
// right = (up.y, -up.x), and this uses the identical pair. That is not a coincidence to be
// tidied up later — it is what makes "screen right" and "physics +x" the same direction, so
// a craft drifting right on screen has a positive x velocity and not a negative one.
//
// Handedness: right is up rotated by -90 degrees, so up is right rotated by +90 and
// cross(right, up) = +1. A right-handed pair, which is what Box2D assumes; getting it
// backwards mirrors every torque and turns a gravity turn the wrong way.

#pragma once

#include "sim/vec2.h"
#include "sim/wvec2.h"

typedef struct {
	wvec2  anchor;   // the planet-frame point that is (0, 0) in physics space
	double angle;    // the planet-frame longitude the frame is planted at, radians
	wvec2  up;       // planet-frame unit vector, physics +y
	wvec2  right;    // planet-frame unit vector, physics +x
} PhysFrame;

// Plant the frame at (longitude, radius) in the planet frame.
void physFrameSet(PhysFrame *f, double angle, double radius);

// Planet frame -> physics frame. The subtraction happens in double and only the RESULT is
// narrowed, which is the whole point of the split: p and anchor are both ~318,550 m, and
// their difference is a handful of metres.
vec2 physFrameToLocal(const PhysFrame *f, wvec2 p);

// Physics frame -> planet frame.
wvec2 physFrameToWorld(const PhysFrame *f, vec2 p);

// A DIRECTION through the same rotation, with no translation. Separate from the point
// transform because using the point transform on a direction adds the anchor and is wrong
// by 318 kilometres — a mistake that is invisible at the origin and enormous anywhere else.
wvec2 physFrameDirToWorld(const PhysFrame *f, vec2 d);

// The same direction transform the other way. Added at 4.4 for re-anchoring: when the frame
// is replanted under a moving craft, the body's VELOCITY has to come out of the old frame
// and back into the new one, and a velocity is a direction — running it through
// physFrameToLocal would subtract the anchor from it and turn 300 m/s into 318 km/s.
vec2 physFrameDirToLocal(const PhysFrame *f, wvec2 d);

// A Box2D body angle -> the rotation gfx/partdraw.h wants.
//
// partDrawBuild's `rot` is defined so that v2Rot(v2(0,1), rot) is the craft's UP in the
// planet frame. A body at angle 0 in the physics frame is upright, its up is the frame's
// up, which is at planet-frame angle f->angle; v2Rot(v2(0,1), rot) points at rot + PI/2.
// Hence rot = body + f->angle - PI/2. Derived here once rather than at each call site.
float physFrameDrawRot(const PhysFrame *f, float body_angle);

// The longitude a physics-frame x lands at, to the accuracy of a flat-ground arc.
//
// Used to decide which stretch of terrain to sample, NOT to position anything: the sample
// points themselves are converted through physFrameToLocal, which is exact. `radius` is the
// planet's reference radius; terrain relief makes this off by (height / radius), around one
// part in a hundred, which changes how WIDE a terrain window is and never where its points
// are.
double physFrameLongitudeAt(const PhysFrame *f, float x, double radius);
