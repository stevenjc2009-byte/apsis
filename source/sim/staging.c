#include "sim/staging.h"

// How far `slot` is from the root of its own group, counting parent links that stay inside
// the group. 0 for the group's root. -1 for a slot that leaves the group before reaching a
// root, which craftGroupConnected already calls disconnected — returning -1 here rather than
// a plausible depth keeps a broken graph from choosing which decoupler fires.
//
// `parent` is always a smaller index than the slot (craft.h), so this terminates without a
// visited set. Worst case it is 96 steps, run once per part when the stage button is pressed.
static int depthInGroup(const Craft *c, int slot)
{
	const int group = c->part[slot].group;
	int depth = 0;
	int at = slot;

	while (c->part[at].parent >= 0 && c->part[c->part[at].parent].group == group) {
		at = c->part[at].parent;
		depth++;
		if (depth > c->count)
			return -1;   // cannot happen while parents decrease; not worth trusting
	}
	return depth;
}

int stagingNext(const Craft *c, int group)
{
	if (!c)
		return -1;

	const int root = craftGroupRoot(c, group);
	if (root < 0)
		return -1;   // empty, or two islands sharing an id. Nothing safe to cut.

	int best = -1, best_depth = -1;
	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group != group || i == root)
			continue;   // the root is skipped here for the reason stagingFire refuses it
		if (!partIsDecoupler(&c->table->part[c->part[i].part]))
			continue;

		const int d = depthInGroup(c, i);
		if (d > best_depth) {   // strictly greater, so ties keep the LOWER slot index
			best_depth = d;
			best = i;
		}
	}
	return best;
}

int stagingFire(Craft *c, int slot)
{
	if (!c || slot < 0 || slot >= c->count)
		return -1;
	if (!partIsDecoupler(&c->table->part[c->part[slot].part]))
		return -1;

	// Everything else about firing a decoupler is just the cut. 5.3 factored it out so a
	// broken weld takes the identical path — see staging.h.
	return stagingSplitAt(c, slot);
}

int stagingSplitAt(Craft *c, int slot)
{
	if (!c || slot < 0 || slot >= c->count)
		return -1;

	const int group = c->part[slot].group;
	if (craftGroupRoot(c, group) == slot)
		return -1;   // would move the whole group and leave nothing behind — see staging.h

	// One past the highest id in use, never a recycled one. See staging.h.
	int next = CRAFT_GROUP_ROOT;
	for (int i = 0; i < c->count; i++)
		if (c->part[i].group >= next)
			next = c->part[i].group + 1;

	// P24 — THE CEILING, which this was the only id-minting site to be missing.
	// sim/placement.c guards it twice and sim/craftfile.c guards it on load; craftfile.c's
	// own comment even lists the sites that guard it, and does not list this one.
	//
	// Ids are never recycled (staging.h says so deliberately), so the eighth separation of a
	// flight computes 8 whether or not the earlier boosters have been evicted. Nothing
	// crashed on that, which is why it was invisible: scene/world.c builds bodies with
	// `for (g = 1; g < CRAFT_GROUP_MAX)`, so the subtree simply moved into an id no body is
	// ever built for. A stage the player watched fire and then never saw again — drawn by
	// nothing, simulated by nothing, reported nowhere.
	//
	// A refusal rather than a clamp: both callers in scene/world.c already treat a negative
	// return as "this separation does not happen" and put the part groups back, so the player
	// gets a decoupler that does nothing on a rocket that is still whole. Clamping to
	// CRAFT_GROUP_MAX-1 would instead weld the new stage to whatever is already flying under
	// that id, across whatever distance is between them.
	if (next >= CRAFT_GROUP_MAX)
		return -1;

	// Only the parts still in THIS group. See craft.h on why the unfiltered version reaches
	// down past a stage that separated earlier and takes that too.
	craftGroupAssignSubtreeFrom(c, slot, group, next);
	return next;
}
