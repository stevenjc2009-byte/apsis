// APSIS — the debris budget: which loose bodies stop being simulated. Phase 5.4, C16.
//
// C16 is one sentence: *"Hard cap on loose parts; oldest despawn first. Debris outside the
// viewport and outside atmosphere is deleted, not simulated."* That is TWO rules, and this
// file is both of them, one function each:
//
//   * `debrisExpired`  — the rule with a reason. Off screen AND above the atmosphere means
//     nothing the player can see or hear depends on it any more, so it goes.
//   * `debrisOldest`   — the rule with a budget. When every slot is full and a stage or a
//     break needs one, the oldest loose body is the one that loses.
//
// The two are separate because they answer at different moments. The first runs every frame
// and usually says nothing; the second runs only when a slot is actually needed. Merging
// them would mean deciding "is the budget full" inside a per-frame sweep that has no reason
// to care.
//
// THIS MODULE IS PURE SIM. It holds no Box2D handle and no camera; the caller has already
// done the projection and the altitude lookup and hands over the ANSWERS. That is what makes
// a despawn policy testable on the host, where the alternative is watching a handheld and
// hoping to notice something disappear that should not have.
//
// WHY THE CALLER DOES THE SCREEN TEST
//
// `on_screen` is a bool here, not a position and a radius. scene/world.c already projects
// every body through `cameraProject` and already knows its group radius in metres, so it can
// call `viewportAccepts` (sim/viewport.h) — the SAME predicate the parts and the plumes use.
// Re-deriving the test here would be a second copy of a screen-rect check, which is exactly
// the mistake sim/viewport.h was created to undo.
//
// WHAT IS DELIBERATELY NOT A REASON TO DESPAWN
//
//   * **Being far away but inside the atmosphere.** A booster falling through air is going to
//     hit the ground, and the player may well pan back to watch it. It stays.
//   * **Being on screen but tiny.** Sub-pixel promotion to an icon is C3 and belongs to
//     Phase 6's map view; deleting something the player is looking at, however small, is not
//     a cull but a disappearing rocket.
//   * **Being out of fuel, or being asleep.** A landed spent stage sitting on the pad is
//     scenery the player earned. C15 already makes it free — Box2D takes a sleeping body out
//     of the solver entirely — so there is nothing to reclaim.

#pragma once

#include <stdbool.h>

// One loose body, as the caller sees it.
//
// `age` is a SPAWN SEQUENCE NUMBER, not a time: smaller is older. A counter rather than a
// clock because "oldest first" only ever needs an ordering, and a counter cannot be made
// wrong by a frame that took 99 ms. It is unsigned and never reset, which at one spawn per
// staging event is not a wrap this game can reach.
//
// `active` marks the body the player is flying. It is a field rather than an index passed
// alongside because every rule here has the same exception, and an exception expressed once
// per rule is an exception that eventually gets missed in one of them.
typedef struct {
	unsigned age;
	bool     on_screen;
	bool     active;
	float    altitude;   // metres above the planet's reference radius, same datum as the atmosphere
} DebrisInfo;

// Everything that has left BOTH the screen and the atmosphere, written into `out` OLDEST
// FIRST. Returns how many were written, never more than `max_out`.
//
// Oldest first so that a caller which can only afford to remove one this frame removes the
// one that has been gone longest, and so the order is stable rather than depending on where
// in the array a body happens to sit.
//
// The active body is never reported, whatever its altitude. Flying out of the atmosphere is
// the point of the game.
int debrisExpired(const DebrisInfo *d, int n, float atmo_top, int *out, int max_out);

// The oldest non-active entry, or -1 if every entry is the active body (or there are none).
// This is the eviction the hard cap makes: a new body has to exist, so the loose one that has
// been around longest stops existing.
int debrisOldest(const DebrisInfo *d, int n);
