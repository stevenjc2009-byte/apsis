// APSIS — the stage sequence a craft will fire in, and the one thing about it the player
// gets to choose. Phase 7.3.
//
// PLAN.md 7.3 is one line: *"Staging configuration UI."* This header is the model half of
// it, and the first thing it had to settle is what "configuration" can honestly mean here,
// because sim/staging.h already made a decision that most of it would contradict:
//
//   *"No stage list, no ordering data in parts.txt: the attachment graph already says
//   which stage is at the bottom, and a second source for it could disagree with the
//   first."*
//
// That decision stands. The ORDER decouplers fire in is not configurable and is not stored
// anywhere — it is read out of the graph, here, the same way stagingNext reads it, so the
// panel on screen and the button in flight can never disagree about what happens next.
//
// WHAT IS LEFT TO CONFIGURE, AND WHY IT IS EXACTLY ONE THING
//
// The graph fixes the order. It does NOT fix how many BUTTON PRESSES that order takes. A
// stack of tank / decoupler / tank / decoupler / engine has two separations, and whether
// they happen on two presses or one is a real choice with no right answer — an interstage
// and a fairing usually go together, a booster and its payload usually do not. So one flag
// per decoupler, `CraftPart.stage_link`: "fire me on the same press as the stage before
// me". Stage 0 can never be linked (there is no press before it) and the final stage is
// not fired at all, so both are refused rather than silently ignored.
//
// This is the whole of the configuration surface, and it is deliberately small. Grouping
// two SIMULTANEOUS separations in different branches — the thing SFS's staging panel is
// mostly used for — is not reachable yet: every node in data/parts.txt sits at x = 0, so
// every craft the editor can currently build is a single linear stack with exactly one
// decoupler at each depth. When radial attachment arrives, that grouping is the next thing
// this file grows, and `stage_link` is already the shape it would take.
//
// WHY THE SEQUENCE IS DERIVED COMBINATORIALLY AND NOT BY SIMULATING THE FIRINGS
//
// The obvious implementation is: copy the craft, call stagingNext/stagingFire in a loop,
// write down what happened. It would be correct and it would cost a 2.3 KB Craft on the
// stack of a handheld with a 32 KB main thread stack, per rebuild, every frame the panel
// is open.
//
// It is unnecessary. stagingNext fires the DEEPEST decoupler, so no decoupler is ever
// inside a subtree that has already left: if it were, it would be deeper than the one that
// fired, and it would have gone first. The fire order is therefore just every decoupler
// sorted by depth descending, ties by lower slot — no mutation, no copy, no allocation.
// Each stage then takes the part of its own subtree that has not already departed, which
// falls out of assigning stages in fire order and never overwriting.
//
// WHAT IS DELIBERATELY NOT HERE
//
// **No engine ignition per stage.** sim/engine.h has no per-engine on/off at all — every
// engine on a craft burns whenever the throttle is up — so assigning engines to stages
// would be a new concept in the flight model, not a UI over an existing one. PLAN.md does
// not ask for it in 7.3 and it is not invented here.
//
// **Nothing reads `stage_link` in flight yet.** The editor's craft has nowhere to go until
// 7.4 saves it and 7.4b flies it; the flag is part of the design so that it is there to be
// serialised when that happens.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"

// One row per separation, plus one for what is left at the end. A 96-part craft could in
// principle be 47 decouplers, but a rocket that is half interstage is not a rocket, and
// the panel has room for eight rows on a 240 px screen. Building past this is not an
// error: the extra decouplers land in the final stage, which is exactly what a player sees
// if the list runs off the bottom.
#define STAGE_MAX 16

typedef struct {
	int count;                          // rows in use, always >= 1 for a non-empty craft

	// The decoupler fired to begin this stage, in fire order — [0] goes first. -1 on the
	// LAST row, which is the part of the rocket nothing separates.
	int fire_slot[STAGE_MAX];

	// How many parts leave with this stage. The last row's count is what is left flying.
	int part_count[STAGE_MAX];

	// True if this row fires on the same press as the row before it. Always false for row
	// 0 and for the last row. Copied from the firing decoupler's CraftPart.stage_link.
	bool linked[STAGE_MAX];

	// Which press this row goes on, counting from 0. Row k is `activation[k-1]` when it is
	// linked and one past it when it is not, so the panel can draw a bracket round the rows
	// that go together without recomputing anything.
	int activation[STAGE_MAX];

	// The stage each slot leaves in, or -1 for a slot that is not part of the craft. Signed
	// char because STAGE_MAX is 16 and a 96-entry int array in a struct that gets rebuilt
	// on a whim is 384 bytes of nothing.
	signed char stage_of[CRAFT_PART_MAX];
} StageList;

// Read the sequence out of the craft. Never fails: an empty craft gives count 0, and a
// craft with no decouplers gives exactly one row holding everything.
//
// Pure — `c` is not modified — so a caller can rebuild it whenever the craft changes
// without having to decide whether it is safe to.
void stageListBuild(const Craft *c, StageList *out);

// How many presses the whole sequence takes: `activation[count-2] + 1` for a craft with
// separations, 0 for one with none. The final row is not a press.
int stageListActivationCount(const StageList *sl);

// Turn a row's merge link on or off, writing it to the firing decoupler so it belongs to
// the craft rather than to the panel. Returns false and changes NOTHING for row 0, the
// final row, an out-of-range row, or a row whose fire_slot is not a real slot.
//
// The caller must rebuild the StageList afterwards; this deliberately does not, so that a
// caller toggling several rows pays for one rebuild rather than one per toggle.
bool stageListSetLink(Craft *c, const StageList *sl, int row, bool linked);
