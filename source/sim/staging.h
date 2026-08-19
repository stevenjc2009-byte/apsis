// APSIS — staging: cutting one craft into two. Phase 5.2.
//
// PLAN.md 5.2: *"A decoupler splits one body into two, recomputing both hulls. The recompile
// must be amortised or fast enough to fit one frame — a staging hitch is exactly the dip we
// are refusing to ship."*
//
// This header owns the SIM half of that sentence — which parts end up in which group — and
// knows nothing about Box2D. phys/craftbody.h owns the recompile, and it is split this way
// for the same reason craft.h is: a stage that separates into two disconnected islands is a
// printed number on the PC rather than a rocket that flies in formation with its own booster
// on a handheld.
//
// WHAT FIRING A DECOUPLER DOES
// -----------------------------
// The decoupler AND EVERYTHING ATTACHED BELOW IT move to a fresh group id. The parts above
// it keep the group they were in, so the player's stage keeps its id, its Box2D body and its
// place in world.c's array — only the discarded half is new. That is the cheaper half to
// build and the one it is safe to get wrong.
//
// The separator leaves WITH THE STAGE IT DISCARDS rather than staying behind on the rocket.
// Two reasons, in order of weight: it is one call to `craftGroupAssignSubtree` rather than a
// subtree walk with one node excepted, and it takes its 100 kg with it, which is the mass a
// player expects to lose when they drop a stage. It also matches how a real interstage is
// built — the ring belongs to the booster, not to the payload.
//
// WHY A FIRED DECOUPLER CANNOT FIRE TWICE, WITHOUT A `fired` FLAG
// ----------------------------------------------------------------
// After the cut the decoupler is the ROOT of its new group — the only member whose parent is
// outside it. `stagingFire` refuses to fire a group's root, because separating it would move
// every part in the group and leave nothing behind, which is not a separation. So the flag
// that would normally be needed to stop a spent decoupler firing again is a consequence of
// the graph instead of a second piece of state that can disagree with it.
//
// ORDER: THE DEEPEST DECOUPLER FIRES FIRST
// -----------------------------------------
// Parts are attached downward from the root (craft.h), so depth along the `parent` chain IS
// distance down the stack, and the deepest decoupler is the one holding on the bottom stage.
// That is the one that goes first, which is what every rocket does and what SFS's stage
// button does. No stage list, no ordering data in parts.txt: the attachment graph already
// says which stage is at the bottom, and a second source for it could disagree with the
// first.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"

// The decoupler in `group` that should fire next — the deepest one, ties broken by the lower
// slot index so the answer never depends on table order. Returns -1 if the group has no
// decoupler that could separate anything, which includes the case where its only decoupler is
// its own root (a spent one, see the header note).
//
// Pure: it changes nothing, so the caller can grey out a stage button with it.
int stagingNext(const Craft *c, int group);

// Fire the decoupler at `slot`: it and its whole subtree move to a fresh group id, which is
// returned. Returns -1 and changes NOTHING if the slot does not exist, is not a decoupler, or
// is its group's root.
//
// The new id is one past the highest in use, so ids are never recycled while the craft
// exists. Recycling would let a body that outlived its group (a booster still falling when
// the next stage separates) be handed parts that belong to a different rocket entirely.
int stagingFire(Craft *c, int slot);

// 5.3. The cut itself, with no decoupler check: `slot` and everything still in ITS OWN GROUP
// below it move to a fresh id, which is returned. -1 and no change if the slot does not exist
// or is its group's root.
//
// This exists because a JOIN THAT BREAKS and a DECOUPLER THAT FIRES do exactly the same thing
// to the group graph, and the id-allocation rule above is the part that must not be written
// twice. `stagingFire` is now this function plus "is it a decoupler", and sim/damage.h's
// caller is this function plus "did it fail". A second copy of the allocation would be a
// second place for a recycled id to appear, and a recycled id is silent — it hands live parts
// to the wrong body rather than crashing.
int stagingSplitAt(Craft *c, int slot);

// True if `group` has anything left to stage. Exactly `stagingNext(c, group) >= 0`, named
// because that is what the caller means and world.c should not have to know that -1 is how
// "nothing" is spelled here.
static inline bool stagingCanFire(const Craft *c, int group)
{
	return stagingNext(c, group) >= 0;
}
