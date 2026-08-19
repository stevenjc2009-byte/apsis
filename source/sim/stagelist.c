#include "sim/stagelist.h"

// How far `slot` is from the craft's root along the parent chain. 0 for the root.
//
// This is sim/staging.c's depthInGroup with the group test dropped, and dropping it is the
// point: a craft in the editor has never staged, so every part is in CRAFT_GROUP_ROOT and
// the group test would be a comparison that is always true. Depth is distance down the
// stack either way, because parts are attached downward from the root (craft.h).
//
// `parent` is always a smaller index than the slot, so this terminates without a visited
// set, and the guard below is belt-and-braces against a graph that broke that invariant.
static int depthFromRoot(const Craft *c, int slot)
{
	int depth = 0;
	int at = slot;

	while (c->part[at].parent >= 0) {
		at = c->part[at].parent;
		depth++;
		if (depth > c->count)
			return -1;
	}
	return depth;
}

// True if `slot` is `anc` or hangs off it. Walks up rather than down for the same reason
// sim/placement.c does — one chain to follow instead of a search over children.
static bool inSubtree(const Craft *c, int anc, int slot)
{
	int at = slot;
	int steps = 0;

	while (at >= 0) {
		if (at == anc)
			return true;
		at = c->part[at].parent;
		if (++steps > c->count)
			break;
	}
	return false;
}

void stageListBuild(const Craft *c, StageList *out)
{
	if (!out)
		return;

	out->count = 0;
	for (int i = 0; i < CRAFT_PART_MAX; i++)
		out->stage_of[i] = -1;

	if (!c || !c->table || c->count <= 0)
		return;

	// ---- fire order ---------------------------------------------------------------------
	//
	// Every decoupler that could separate something, deepest first, ties broken by the lower
	// slot index — the same rule stagingNext applies one firing at a time, applied to all of
	// them at once. The root is excluded because separating it would move the whole craft and
	// leave nothing behind, which stagingSplitAt refuses (staging.h).
	//
	// Insertion sort, because the list is at most a couple of dozen entries on a craft anyone
	// would build and the alternative is a qsort call for a handful of ints.
	int fire[STAGE_MAX];
	int fire_depth[STAGE_MAX];
	int fires = 0;

	for (int i = 0; i < c->count; i++) {
		if (c->part[i].parent < 0)
			continue;                                    // the root, see above
		if (!partIsDecoupler(&c->table->part[c->part[i].part]))
			continue;

		const int d = depthFromRoot(c, i);
		if (d < 0)
			continue;                                    // broken chain; it fires nothing

		// Where it goes: after everything deeper, and after anything at the same depth with a
		// lower slot index.
		int at = 0;
		while (at < fires && (fire_depth[at] > d ||
		                      (fire_depth[at] == d && fire[at] < i)))
			at++;

		// Past the row budget, and deeper than nothing already in it: it fires later than
		// every row we can hold, so it stays with what is left at the end. See STAGE_MAX.
		if (at >= STAGE_MAX - 1)
			continue;

		// The list is full: the last entry is the shallowest, i.e. the last to fire, and it is
		// the one that drops off rather than this one.
		if (fires >= STAGE_MAX - 1)
			fires = STAGE_MAX - 2;

		for (int k = fires; k > at; k--) {
			fire[k]       = fire[k - 1];
			fire_depth[k] = fire_depth[k - 1];
		}
		fire[at]       = i;
		fire_depth[at] = d;
		fires++;
	}

	// ---- which parts leave with which stage ---------------------------------------------
	//
	// In fire order, and never overwriting: stage k takes the part of its subtree that has
	// not already departed with a deeper stage. See the header on why that is the whole of
	// the "minus what already left" arithmetic.
	for (int k = 0; k < fires; k++) {
		int n = 0;
		for (int i = 0; i < c->count; i++) {
			if (out->stage_of[i] >= 0)
				continue;
			if (!inSubtree(c, fire[k], i))
				continue;
			out->stage_of[i] = (signed char)k;
			n++;
		}
		out->fire_slot[k]  = fire[k];
		out->part_count[k] = n;
	}

	// The last row: everything nothing separates. It always exists, even when it is empty,
	// because "what is still flying at the end" is a row the player expects to see.
	{
		int n = 0;
		for (int i = 0; i < c->count; i++) {
			if (out->stage_of[i] >= 0)
				continue;
			out->stage_of[i] = (signed char)fires;
			n++;
		}
		out->fire_slot[fires]  = -1;
		out->part_count[fires] = n;
	}

	out->count = fires + 1;

	// ---- links and presses ---------------------------------------------------------------
	for (int k = 0; k < out->count; k++) {
		const bool fires_at_all = (k < out->count - 1);
		out->linked[k] = fires_at_all && k > 0 &&
		                 c->part[out->fire_slot[k]].stage_link != 0;

		if (!fires_at_all)
			out->activation[k] = -1;                     // the last row is never a press
		else if (k == 0)
			out->activation[k] = 0;
		else
			out->activation[k] = out->activation[k - 1] + (out->linked[k] ? 0 : 1);
	}
}

int stageListActivationCount(const StageList *sl)
{
	if (!sl || sl->count < 2)
		return 0;
	return sl->activation[sl->count - 2] + 1;
}

bool stageListSetLink(Craft *c, const StageList *sl, int row, bool linked)
{
	if (!c || !sl)
		return false;
	if (row <= 0 || row >= sl->count - 1)
		return false;                                    // row 0 has no press before it; the
		                                                 // last row is not fired at all

	const int slot = sl->fire_slot[row];
	if (slot < 0 || slot >= c->count)
		return false;

	c->part[slot].stage_link = linked ? 1 : 0;
	return true;
}
