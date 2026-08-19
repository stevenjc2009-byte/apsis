// APSIS — the 5.1 measurement. Phase 5.1.
//
// PLAN.md 5.1's verify, in full: *"80-part craft physics step measured against the 1-part
// craft. Target: **under 2x the cost**, not 80x."*
//
// That is a claim about the device, so it is measured on the device. This builds two real
// crafts out of the shipping part table, drops each on the real terrain, steps each through
// `craftBodyStep` exactly as the game does, and reports the per-step cost of both.
//
// WHY IT IS A ONE-SHOT AT BOOT AND NOT A SCENE
//
// scene/spike.c is a whole second scene because Phase 1's measurement is an interactive
// worst frame that has to be watched and provoked. This one is a number: two crafts, a
// fixed number of steps, no input, no drawing. A scene for it would be several hundred
// lines of frame loop around one printf.
//
// It runs only when SELECT+X are held at boot (see source/main.c) and costs nothing
// otherwise. It is kept in the tree rather than deleted after 5.1 for the same reason the
// spike is: a benchmark that cannot be re-run cannot explain a regression, and 5.2, 5.3 and
// 5.5 all add work to the physics step this number bounds.
//
// WHAT IT DELIBERATELY DOES NOT DO
//
// **No drawing, no atlas, no camera.** The claim is about the physics step. Charging it for
// a renderer would make the ratio look better by adding a constant to both sides, which is
// the arithmetic that turns a failed target into a passed one.
//
// **No warm-up discard.** The first step of each craft builds the terrain window and is the
// most expensive one there is; it is included, and reported separately as the max, because
// the first frame after a staging event will have exactly that shape.

#pragma once

#include <stdbool.h>

typedef struct {
	int   parts;        // how many parts the craft had
	int   steps;        // how many craftBodyStep calls were timed
	float total_ms;     // the whole run
	float mean_ms;      // per step
	float max_ms;       // the worst single step, which is the terrain-window build
	float mass_kg;      // what the craft weighed, as a check that it is the craft intended
	float inertia;      // Box2D's moment of inertia, kg m^2
	float weld_inertia; // sim/weld.h's analytic one, for the same body
	bool  ok;           // false if the craft or its body would not build
} WeldBenchResult;

// Build, step and tear down a stack of `parts` parts: one engine_small with
// `parts - 1` tank_small welded above it. Steps it `steps` times at the fixed physics dt
// with the throttle wide open, so the run includes thrust, fuel burn, the per-frame density
// rewrite and ground contact — the whole step, not the solver alone.
//
// Returns ok=false if the part table, the craft or the body could not be built. Everything
// it allocates is released before it returns.
WeldBenchResult weldBenchRun(int parts, int steps, float drop, float throttle);

// Run the 5.1 comparison and print both results plus the ratio to the bottom-screen
// console. Returns true if the 80-part step came in under 2x the 1-part step — the target
// PLAN.md states — and false if it did not or if either craft failed to build.
bool weldBenchReport(void);
