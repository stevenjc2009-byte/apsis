// APSIS — Phase 1 worst-case scene.
//
// This is not the game and contains no gameplay. It is the synthetic worst frame
// APSIS is ever expected to draw, built now so that "60 FPS is achievable" stops
// being an estimate from the spec sheet and becomes a measured number.
//
// PLAN.md step 1.1 defines it exactly, and this file implements that list and
// nothing else:
//   80 textured quads from one atlas, a full-screen alpha atmosphere gradient,
//   8 alpha plume quads, a 200-point trajectory line strip, a 512-vertex terrain
//   strip, one Box2D body resting on terrain colliders, and a star-field layer.

#pragma once

#include <stdbool.h>

bool spikeInit(void);

// Steps the physics world. Separate from spikeDraw because physics happens outside
// the C3D frame, and C3D_GetProcessingTime cannot see anything outside it — the
// split is what keeps the "cmdlist" and "work" figures meaning different things.
void spikeUpdate(float dt);

void spikeDraw(void);
void spikeExit(void);

// PLAN.md step 1.2 — the staging burst. Requests that 200 loose Box2D bodies exist for
// exactly one physics step, on the next spikeUpdate. This is the worst frame the game
// will ever have, and it is a separate control because the average case is not what
// breaks vsync.
//
// The 200 bodies are simulated AND drawn — 1200 extra vertices on that one frame, on
// top of the standing scene's 3008. steve left the choice to me on 2026-08-18 and this
// is the honest one: a real staging event both simulates and renders its debris, so
// simulating 200 bodies and drawing none would measure half of the worst frame.
void spikeStageBurst(void);

// How many bodies the world held at the end of the last step, for the readout.
int spikeBodyCount(void);

// The largest body count ever reached. Latched, because the burst lives for a single
// step and no screenshot could otherwise show that it happened.
int spikePeakBodies(void);

// The last burst frame, split. "The burst costs 27 ms" is not actionable; "the spawn
// costs X and the step costs Y" points at which one to fix. Latched for the same reason
// as the peak count — the frame is long gone before anyone reads the screen.
float spikeBurstSpawnMs(void);
float spikeBurstStepMs(void);

// Two temporary diagnostics lived here on 2026-08-18 and have been removed now that
// they have done their job — a "bypass the atlas, replay the vertex colour" switch
// and a "draw the whole atlas full-screen over UV 0..1" viewer. Between them they
// turned a black top screen into two located bugs in two runs. Both are trivial to
// re-add; the reason they are gone is that a branch in the draw path has no business
// being in a build whose only purpose is measurement.
