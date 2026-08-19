// APSIS — exhaust plume quads. Phase 4.6, constraint C12.
//
// The geometry half of sim/plume.h. One quad per engine, six vertices, appended to the
// SAME contiguous run of the shared vertex buffer as gfx/partdraw.h's parts — so the
// plumes and the rocket are still one C3D_DrawArrays and C19 survives 4.6.
//
// ORDER MATTERS AND IS THE CALLER'S JOB
//
// There is no depth buffer (gfx/screen.h), so submission order IS the layering. Plumes
// must be built BEFORE the parts, so the engine bell draws over the top of its own
// flame rather than the flame washing over the bell. That is why this returns a vertex
// count and does not own the buffer: world.c builds plumes, then parts, then submits the
// whole span once.
//
// WHY IT DOES NOT TAKE A Craft
//
// The same reason partdraw.h does not: Phase 5 welds a craft into one body with one
// transform, Phase 7's editor draws loose parts with no craft at all, and Phase 6's map
// view collapses the lot to a single quad. A flat array of mount points plus one
// transform is the shape that survives all three.

#pragma once

#include "gfx/vertex.h"
#include "sim/camera.h"
#include "sim/vec2.h"
#include "sim/wvec2.h"

// One engine's nozzle. `mount` is the engine node's position in CRAFT space in metres —
// the point the flame hangs from, which sim/part.h's `engine_node` already names — and
// `rot` is the part's own rotation within the craft (zero for anything rigidly attached,
// which at Phase 4 is everything). `nozzle` is the engine's width in metres, which is
// what sim/plume.h scales the whole flame off.
//
// Resolved ONCE at craft build, exactly like PartSprite's sprite index: none of these
// three numbers can change while the craft is the same craft.
typedef struct {
	vec2  mount;
	float rot;
	float nozzle;
} PlumeSource;

// Appends up to six vertices per engine to `out`, in screen pixels with the origin at
// the BOTTOM-LEFT, and returns how many it wrote.
//
// `throttle` is 0..1 and `density_norm` is the ambient density normalised to 1 at the
// reference radius — the craft's, not the part's, because at Phase 4 every engine on a
// craft is at the same altitude and running the same throttle. Per-engine throttle is
// Phase 5's problem and is a change to this array, not to this signature.
//
// Returns 6 * (engines that were neither throttle-culled nor off-screen), so the caller
// can report the cull working rather than assert that it does.
int plumeDrawBuild(const PlumeSource *src, int count,
                   float throttle, float density_norm,
                   wvec2 origin, float rot,
                   const Camera *cam, int screen_w, int screen_h,
                   Vertex *out, int max);
