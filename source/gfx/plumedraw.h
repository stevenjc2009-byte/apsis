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
#include "sim/plume.h"      // PLUME_DISK_COUNT, for the quad budget below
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

// Appends up to PLUME_QUADS_MAX quads per engine to `out`, in screen pixels with the
// origin at the BOTTOM-LEFT, and returns how many VERTICES it wrote.
//
// `throttle` is 0..1 and `density_norm` is the ambient density normalised to 1 at the
// reference radius — the craft's, not the part's, because at Phase 4 every engine on a
// craft is at the same altitude and running the same throttle. Per-engine throttle is
// Phase 5's problem and is a change to this array, not to this signature.
//
// `time_s` is a monotonic time in seconds and is used ONLY for P20's flicker; only
// differences matter, so the sim clock, the wall clock or a frame counter over 60 all
// work. Passing a constant gives the pre-P20 look of a flame that never breathes.
//
// P20 CHANGED WHAT ONE ENGINE COSTS. It was one quad, the orange flare. It is now that
// flare, a white-hot core over it, and up to PLUME_DISK_COUNT shock diamonds down the jet
// in dense air — see sim/plume.h for what each of those is and why. The return is
// therefore no longer 6 * engines, and any caller deriving an engine count from it must
// stop. Nothing in the project was.
//
// The off-screen cull is still decided ONCE per engine, against the outer flare, because
// the other quads are geometrically inside it.
#define PLUME_QUADS_MAX (2 + PLUME_DISK_COUNT)

int plumeDrawBuild(const PlumeSource *src, int count,
                   float throttle, float density_norm, float time_s,
                   wvec2 origin, float rot,
                   const Camera *cam, int screen_w, int screen_h,
                   Vertex *out, int max);
