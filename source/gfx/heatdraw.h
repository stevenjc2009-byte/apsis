// APSIS — reentry glow quads. Phase 8.4, constraint C12.
//
// The geometry half of sim/heating.h, and the exact counterpart of gfx/plumedraw.h: one
// quad per body, six vertices, appended to the SAME contiguous run of the shared vertex
// buffer as the plumes and the parts. So the glow, the flame and the rocket are still one
// C3D_DrawArrays and C19 survives 8.4.
//
// NO NEW ART
//
// It draws ATLAS_PLUME, which is already a soft radial orange-to-yellow falloff, and
// tints it. That is not laziness dressed up: a bow shock and a rocket flame are the same
// thing to look at — hot air, bright in the middle, fading at the edge — and painting a
// second cell of it would cost 32x32 texels of a 512x256 atlas to produce a picture the
// player could not tell apart. It also means `data/parts_atlas.bin` does not have to be
// regenerated for this phase, so nothing that already ships changes.
//
// ORDER MATTERS AND IS THE CALLER'S JOB
//
// Same rule as plumedraw.h — there is no depth buffer (gfx/screen.h), so submission order
// IS the layering. The glow must be built BEFORE the parts so the rocket draws on top of
// its own shock rather than being washed out by it. world.c builds glow, then plumes, then
// parts, then submits the whole span once.
//
// IT IS ALIGNED TO THE VELOCITY, NOT TO THE CRAFT
//
// The one design decision in this file. A bow shock is a property of the AIRFLOW: it sits
// ahead of the vehicle along the direction of travel and stays there however the vehicle
// is pointing. Aligning the quad to the craft's own rotation instead would make a tumbling
// reentry — which is the common case, because a craft with no attitude authority left is
// exactly the craft that reenters hot — spin its own fireball around with it, which reads
// as a bug even to a player who could not say why.
//
// That is also why this takes a world-space direction and not a craft rotation, and why
// it needs no `rot` argument at all.

#pragma once

#include "gfx/vertex.h"
#include "sim/camera.h"
#include "sim/vec2.h"
#include "sim/wvec2.h"

// How far ahead of the craft's centre the glow sits, in craft radii. A bow shock stands
// off a blunt body by a fraction of its own size; 0.6 puts the bright core just clear of
// the nose and still overlaps the vehicle, so there is no gap between the two.
#define HEATDRAW_LEAD 0.60f

// The quad's half-size in craft radii, at the two ends of the glow ramp. It grows with
// temperature because that is the cue the player actually reads — a reentry that is going
// badly should LOOK bigger, not just yellower.
#define HEATDRAW_SIZE_MIN 1.10f
#define HEATDRAW_SIZE_MAX 2.20f

// Peak alpha, reached at `glow` = 1. The alpha scales with glow from zero, so the layer
// fades in from nothing at the ignition threshold instead of popping on — sim/heating.h
// latches `glowing` at exactly the temperature `heatingGlow` returns 0 at, so anything
// other than zero here would be a visible step the moment the craft starts to heat.
#define HEATDRAW_ALPHA 0.85f

// The tint at `glow` = 0 and at `glow` = 1, modulated over ATLAS_PLUME's orange-to-yellow
// cell (the TexEnv is GPU_MODULATE). Dull red at the bottom of the ramp, untinted at the
// top, so the glow runs red hot -> orange -> white hot as the temperature climbs. Written
// as a tint rather than as a second atlas cell for the reason at the top of this file.
#define HEATDRAW_COOL_R 1.00f
#define HEATDRAW_COOL_G 0.30f
#define HEATDRAW_COOL_B 0.12f

// Appends six vertices to `out`, in screen pixels with the origin at the BOTTOM-LEFT, and
// returns how many it wrote — 6 if the glow was drawn, 0 if it was culled.
//
// `glow` is sim/heating.h's 0..1 ramp; anything at or below zero emits nothing, which is
// what keeps this layer off the frame for every ascent, every coast and every craft that
// is merely warm. `radius` is the body's bounding radius in metres (craftGroupRadius).
// `vel_dir` is the craft's velocity in WORLD metres per second — not normalised, this
// normalises it, and a craft that is not moving emits nothing because a bow shock with no
// flow through it is not a thing. `origin` is the body's draw origin, the same one the
// plumes and the parts are built from.
//
// Returns 6 or 0 rather than void so the caller can report the cull working rather than
// assert that it does — the same discipline plumeDrawBuild follows.
int heatDrawBuild(float glow, float radius, vec2 vel_dir,
                  wvec2 origin,
                  const Camera *cam, int screen_w, int screen_h,
                  Vertex *out, int max);

// -------------------------------------------------------------------------------
// PLASMA (P9). The shock STACK — the arc and the sheath behind it.
// -------------------------------------------------------------------------------
//
// 8.4's quad is the fireball. P9 adds the shock itself: HEAT_PLASMA_QUADS translucent
// quads stacked back along -velocity from the SAME anchor, so the pair reads as one flow
// field — white-hot at the nose, cooling orange over the vehicle — instead of two decals
// that happen to touch. sim/heating.h owns the offsets and the alphas (they are the heat
// model's numbers, and thresholds the drawing layer re-derives drift); this side owns only
// pixels.
//
// NO NEW ART, AGAIN — same reasoning as above, one line further: the stack samples
// ATLAS_PLUME exactly as the fireball does, tinted. A bow-shock sheath and a flame are the
// same picture to the eye, and the alternative was regenerating data/parts_atlas.bin for
// a cell nobody could tell apart from this one.
//
// ORDER MATTERS AND IS STILL THE CALLER'S JOB: world.c builds the 8.4 fireball, then this
// stack, then plumes, then parts. Later submissions draw over earlier ones (no depth
// buffer), which puts the white nose arc OVER its own fireball core and the rocket over
// everything — the layering the physics implies.
//
// WHY THE QUADS DO NOT TAPER: a real sheath stays roughly constant-radius over the couple
// of craft radii this stack spans, and a taper invented here would be a shape nobody
// measured. Alpha alone carries the fade (heatingPlasmaAlpha).

// The tint at the NOSE quad (k = 0): white hot. Modulated over ATLAS_PLUME's
// orange-to-yellow cell, so pure white here is the brightest the cell can go.
#define PLASMA_NOSE_R 1.00f
#define PLASMA_NOSE_G 1.00f
#define PLASMA_NOSE_B 1.00f

// The tint at the LAST quad: dull orange, the cooled sheath. Intermediate quads lerp
// linearly between the two — presentation-side art direction, which is why it lives here
// and not in sim/heating.h beside the alphas.
#define PLASMA_TAIL_R 1.00f
#define PLASMA_TAIL_G 0.45f
#define PLASMA_TAIL_B 0.10f

// Appends up to HEAT_PLASMA_QUADS * 6 vertices to `out`, in screen pixels with the origin
// at the BOTTOM-LEFT, and returns how many it wrote.
//
// Arguments mean exactly what they mean for heatDrawBuild — same glow ramp, same bounding
// radius, same UNNORMALISED velocity, same draw origin — because the two builders describe
// one flow field and must not disagree about any of them. Stops on a whole quad, never on
// three vertices.
//
// Returns the vertex count rather than void so the caller can charge the frame's overdraw
// accounting honestly — the same discipline heatDrawBuild follows.
int plasmaDrawBuild(float glow, float radius, vec2 vel_dir,
                    wvec2 origin,
                    const Camera *cam, int screen_w, int screen_h,
                    Vertex *out, int max);
