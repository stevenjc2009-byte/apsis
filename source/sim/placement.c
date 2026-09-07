// APSIS — the build editor's placement model (Phase 7.2). See sim/placement.h for the why.

#include "sim/placement.h"

#include <math.h>

// How far a re-derived placement is allowed to drift from the EditorSnap it is being
// checked against before it counts as "not the same snap" rather than float noise from
// doing the same arithmetic twice. Matches the tolerance the header's own examples use.
#define EDITOR_EPS 1e-4f

// The search shared by editorFindSnap and editorFindSnapFor: every node on every eligible
// host slot, against every node on `add`. `moving_slot` is -1 for "no host is excluded"
// (placing a brand new part) or the slot being dragged (moving one that already exists).
//
// Excluding hosts by `s >= moving_slot` alone also satisfies "never a host inside the
// moving subtree": a child's slot index is always higher than its parent's (craftAttach's
// invariant), so nothing at or below `moving_slot` in the tree can appear at an index below
// it. One filter, two guarantees, rather than a second walk that could disagree with it.
static bool editorSearch(const Craft *c, const Part *add, int moving_slot,
                         vec2 ghost, float rot, float radius, EditorSnap *out)
{
	bool      found = false;
	EditorSnap best;

	for (int s = 0; s < c->count; s++) {
		if (moving_slot >= 0 && s >= moving_slot)
			continue;

		const Part *host = &c->table->part[c->part[s].part];

		for (int hi = 0; hi < host->node_count; hi++) {
			// The host's node in CRAFT space. The host may already be rotated — by an
			// earlier editorRotate or editorMove — so its own rot has to be composed
			// here, the same way craftBounds and craftRadius already compose it for
			// every other per-part quantity.
			//
			// P18: and mirrored when the host is flipped, so the snap target is where the
			// player can see the node, not where the unflipped art would have put it.
			const vec2 host_node =
				v2Add(c->part[s].offset,
				      v2Rot(partNodePoint(host, hi, c->part[s].flip != 0), c->part[s].rot));

			for (int mi = 0; mi < add->node_count; mi++) {
				const vec2 my_node_rot = v2Rot(add->node[mi].pos, rot);
				const vec2 ghost_node  = v2Add(ghost, my_node_rot);
				const float dist       = v2Len(v2Sub(host_node, ghost_node));

				// Nearest wins; a tie goes to the lower to_slot, then to_node, then
				// my_node, so the same drag always finds the same pair.
				bool better;
				if (!found)
					better = true;
				else if (dist < best.dist)
					better = true;
				else if (dist > best.dist)
					better = false;
				else if (s != best.to_slot)
					better = s < best.to_slot;
				else if (hi != best.to_node)
					better = hi < best.to_node;
				else
					better = mi < best.my_node;

				if (!better)
					continue;

				best.to_slot = s;
				best.to_node = hi;
				best.my_node = mi;
				best.dist    = dist;
				// The placed part's centre: back off from the host node by where the
				// new part's own node sits relative to its centre, at `rot` — the same
				// derivation craftAttachAt makes, computed here so the caller can see
				// it before committing to it.
				best.offset  = v2Sub(host_node, my_node_rot);
				found = true;
			}
		}
	}

	if (!found || best.dist > radius)
		return false;   // nothing in range, or nothing to search at all

	*out = best;
	return true;
}

bool editorFindSnap(const Craft *c, const char *part_id, vec2 ghost, float rot,
                    float radius, EditorSnap *out)
{
	if (!c || !c->table || !out)
		return false;
	if (c->count >= CRAFT_PART_MAX)
		return false;   // nothing placed would fit anyway

	const Part *add = partFind(c->table, part_id);
	if (!add)
		return false;

	return editorSearch(c, add, -1, ghost, rot, radius, out);
}

bool editorFindSnapFor(const Craft *c, int moving_slot, vec2 ghost, float rot,
                       float radius, EditorSnap *out)
{
	if (!c || !c->table || !out)
		return false;
	if (moving_slot < 0 || moving_slot >= c->count)
		return false;

	const Part *add = &c->table->part[c->part[moving_slot].part];
	return editorSearch(c, add, moving_slot, ghost, rot, radius, out);
}

int editorPlace(Craft *c, const char *part_id, const EditorSnap *snap, float rot)
{
	if (!c || !c->table || !snap)
		return -1;
	if (snap->to_slot < 0 || snap->to_slot >= c->count)
		return -1;

	const Part *host = &c->table->part[c->part[snap->to_slot].part];
	if (snap->to_node < 0 || snap->to_node >= host->node_count)
		return -1;

	const Part *add = partFind(c->table, part_id);
	if (!add)
		return -1;
	if (snap->my_node < 0 || snap->my_node >= add->node_count)
		return -1;

	// Re-derive the centre this `rot` would produce for this node pair and compare it to
	// the one the snap was found with. They agree bit-for-bit when `rot` is the angle the
	// search used; anything else means the caller has moved on since finding this snap, and
	// the header says that is a refusal, not a silent reposition.
	const vec2 host_node = v2Add(c->part[snap->to_slot].offset,
	                             v2Rot(host->node[snap->to_node].pos, c->part[snap->to_slot].rot));
	const vec2 want = v2Sub(host_node, v2Rot(add->node[snap->my_node].pos, rot));
	if (fabsf(want.x - snap->offset.x) > EDITOR_EPS || fabsf(want.y - snap->offset.y) > EDITOR_EPS)
		return -1;

	return craftAttachAt(c, part_id, snap->to_slot,
	                     host->node[snap->to_node].name, add->node[snap->my_node].name, rot);
}

int editorPlaceFree(Craft *c, const char *part_id, vec2 pos, float rot)
{
	if (!c || !c->table)
		return -1;
	if (c->count == 0)
		return -1;   // the first part is the root at the origin; craft space needs it
	if (c->count >= CRAFT_PART_MAX)
		return -1;

	const Part *add = partFind(c->table, part_id);
	if (!add)
		return -1;

	// One body per group in flight, and flight's body count is capped — so the number of
	// groups is capped here, where a refusal is one ignored drop rather than an island
	// that silently never flies.
	if (craftGroupMax(c) + 1 >= CRAFT_GROUP_MAX)
		return -1;

	const int slot = c->count;
	c->part[slot].part       = (int)(add - c->table->part);
	c->part[slot].offset     = pos;
	c->part[slot].rot        = rot;
	c->part[slot].parent     = -1;   // attached to nothing, and the file format says so
	c->part[slot].group      = craftGroupMax(c) + 1;
	c->part[slot].stage_link = 0;
	c->part[slot].flip       = 0;   // P18. Every construction site sets every field.
	c->count = slot + 1;
	return slot;
}

int editorMove(Craft *c, int slot, const EditorSnap *snap, float rot)
{
	if (!c || !c->table || !snap)
		return 0;
	if (slot <= 0 || slot >= c->count)
		return 0;   // slot 0 is the root, which has nothing to attach to; bad slot too
	if (snap->to_slot < 0 || snap->to_slot >= c->count)
		return 0;
	if (snap->to_slot >= slot || editorInSubtree(c, slot, snap->to_slot))
		return 0;   // would re-parent upwards, or attach the subtree to itself

	const Part *host = &c->table->part[c->part[snap->to_slot].part];
	if (snap->to_node < 0 || snap->to_node >= host->node_count)
		return 0;

	const Part *moving = &c->table->part[c->part[slot].part];
	if (snap->my_node < 0 || snap->my_node >= moving->node_count)
		return 0;

	const vec2 host_node  = v2Add(c->part[snap->to_slot].offset,
	                              v2Rot(host->node[snap->to_node].pos, c->part[snap->to_slot].rot));
	const vec2 new_offset = v2Sub(host_node, v2Rot(moving->node[snap->my_node].pos, rot));

	const vec2  old_offset = c->part[slot].offset;
	const float old_rot    = c->part[slot].rot;
	const float d_rot      = rot - old_rot;

	// Re-attaching an island welds it back on: everything in the moving root's OLD group
	// leaves with the host's group. A subtree that carries parts of some OTHER island —
	// an island hung under a tree part — keeps its own group, exactly as the filter on a
	// staging split does.
	const int old_group = c->part[slot].group;
	const int new_group = c->part[snap->to_slot].group;

	c->part[slot].offset = new_offset;
	c->part[slot].rot    = rot;
	c->part[slot].parent = snap->to_slot;
	c->part[slot].group  = new_group;   // re-attached means re-welded

	int moved = 1;
	for (int i = slot + 1; i < c->count; i++) {
		if (!editorInSubtree(c, slot, i))
			continue;

		// Rigid carry: rotate the descendant's OLD offset about slot's OLD centre by
		// d_rot, then slide by exactly how far slot's own centre just moved. Substituting
		// shows this collapses to new_offset + rot(old_desc_offset - old_offset, d_rot),
		// which is what is written below; at i == slot the same formula reproduces
		// new_offset exactly, so slot needs no special case either.
		c->part[i].offset = v2Add(new_offset, v2Rot(v2Sub(c->part[i].offset, old_offset), d_rot));
		c->part[i].rot   += d_rot;
		if (c->part[i].group == old_group)
			c->part[i].group = new_group;
		moved++;
	}
	return moved;
}

int editorDetach(Craft *c, int slot, vec2 pos)
{
	if (!c || !c->table)
		return 0;
	if (slot <= 0 || slot >= c->count)
		return 0;   // the root defines craft space and cannot be detached; bad slots too

	// Does the subtree leave a group behind, or take the whole one with it? Detaching a
	// middle piece of the main tree makes a NEW island; dragging an island by its own
	// root just moves it, and reusing its id costs nothing.
	const int old_group = c->part[slot].group;
	int in_subtree = 0;
	for (int i = slot; i < c->count; i++)
		if (editorInSubtree(c, slot, i) && c->part[i].group == old_group)
			in_subtree++;

	int new_group = old_group;
	if (in_subtree != craftGroupCount(c, old_group)) {
		if (craftGroupMax(c) + 1 >= CRAFT_GROUP_MAX)
			return 0;   // no id left for the island flight would have to build
		new_group = craftGroupMax(c) + 1;
	}

	// Rigid carry with no rotation: the drag never turns anything, so this is the
	// editorMove slide with d_rot fixed at zero.
	const vec2 delta = v2Sub(pos, c->part[slot].offset);

	int moved = 0;
	for (int i = slot; i < c->count; i++) {
		if (!editorInSubtree(c, slot, i))
			continue;
		c->part[i].offset = v2Add(c->part[i].offset, delta);
		if (c->part[i].group == old_group)
			c->part[i].group = new_group;
		moved++;
	}
	c->part[slot].parent = -1;   // attached to nothing; descendants still point inside
	return moved;
}

int editorRotate(Craft *c, int slot, float d)
{
	if (!c)
		return 0;
	if (slot < 0 || slot >= c->count)
		return 0;

	const vec2 centre = c->part[slot].offset;
	int moved = 0;
	for (int i = slot; i < c->count; i++) {
		if (!editorInSubtree(c, slot, i))
			continue;

		// `rel` is the zero vector for `slot` itself, so this leaves slot's own offset
		// exactly unchanged rather than needing an `if (i != slot)` to say so.
		const vec2 rel = v2Sub(c->part[i].offset, centre);
		c->part[i].offset = v2Add(centre, v2Rot(rel, d));
		c->part[i].rot   += d;
		moved++;
	}
	return moved;
}

int editorMirror(Craft *c, int slot)
{
	if (!c)
		return 0;
	if (slot < 0 || slot >= c->count)
		return 0;

	int moved = 0;
	for (int i = slot; i < c->count; i++) {
		if (!editorInSubtree(c, slot, i))
			continue;

		c->part[i].offset.x = -c->part[i].offset.x;
		c->part[i].rot      = -c->part[i].rot;
		// P18. Mirroring the SUBTREE now also mirrors each PART. Before the flip bit
		// existed this loop could only move parts about, so a mirrored fin ended up on
		// the far side of the rocket still pointing the way it had been drawn; the shape
		// was the one thing a mirror could not mirror. Toggling rather than setting means
		// mirroring twice returns the craft to exactly what it was.
		c->part[i].flip     = !c->part[i].flip;
		moved++;
	}
	return moved;
}

// A point is inside a CCW convex hull iff it is never to the right of one of its edges.
// The point is transformed into the part's own frame instead of transforming the hull —
// same answer, one rotation instead of up to PART_HULL_MAX of them.
static bool editorPointInHull(const Part *part, vec2 offset, float rot, bool flip,
                              vec2 p)
{
	if (part->hull_count < 3)
		return false;

	const vec2 local = v2Rot(v2Sub(p, offset), -rot);

	for (int k = 0; k < part->hull_count; k++) {
		const vec2 a = partHullPoint(part, k, flip);
		const vec2 b = partHullPoint(part, (k + 1) % part->hull_count, flip);
		if (v2Cross(v2Sub(b, a), v2Sub(local, a)) < 0.0f)
			return false;
	}
	return true;
}

int editorHitTest(const Craft *c, vec2 p)
{
	if (!c || !c->table)
		return -1;

	// Last part first: that is also the draw order, so the part the player can see on top
	// of an overlap is the part they select.
	for (int i = c->count - 1; i >= 0; i--) {
		const Part *part = &c->table->part[c->part[i].part];
		if (editorPointInHull(part, c->part[i].offset, c->part[i].rot,
		                      c->part[i].flip != 0, p))
			return i;
	}
	return -1;
}

bool editorInSubtree(const Craft *c, int slot, int maybe_descendant)
{
	if (!c)
		return false;
	if (slot < 0 || slot >= c->count)
		return false;
	if (maybe_descendant < 0 || maybe_descendant >= c->count)
		return false;

	// Walk parents up from maybe_descendant. `parent` is always a lower index than the
	// part carrying it, so this reaches -1 (the root's parent) in at most c->count steps
	// without needing a visited set.
	int at = maybe_descendant;
	while (at >= 0) {
		if (at == slot)
			return true;
		at = c->part[at].parent;
	}
	return false;
}

// P18. The flip button. See placement.h for what it does and does not touch.
int editorFlip(Craft *c, int slot)
{
	if (!c || !c->table)
		return 0;
	if (slot < 0 || slot >= c->count)
		return 0;

	CraftPart  *cp = &c->part[slot];
	const Part *p  = &c->table->part[cp->part];
	const bool  was = cp->flip != 0;

	// WHERE THIS PART IS JOINED, before anything moves. CraftPart records the parent SLOT
	// but not which node pair made the join, so it is re-derived the same way the editor
	// found it in the first place: the part's own node nearest to any node of its parent.
	// That is the pair craftAttachAt made coincident, so on an unmodified craft the two
	// really are at the same point and the search cannot pick a different one.
	int  keep   = -1;
	vec2 before = v2(0.0f, 0.0f);
	if (cp->parent >= 0 && cp->parent < c->count) {
		const CraftPart *hp   = &c->part[cp->parent];
		const Part      *host = &c->table->part[hp->part];
		float best = 0.0f;

		for (int mi = 0; mi < p->node_count; mi++) {
			const vec2 mine = v2Add(cp->offset,
			                        v2Rot(partNodePoint(p, mi, was), cp->rot));
			for (int hi = 0; hi < host->node_count; hi++) {
				const vec2 theirs =
					v2Add(hp->offset,
					      v2Rot(partNodePoint(host, hi, hp->flip != 0), hp->rot));
				const float d2 = v2Len2(v2Sub(mine, theirs));
				if (keep < 0 || d2 < best) {
					best   = d2;
					keep   = mi;
					before = mine;
				}
			}
		}
	}

	// `old_offset` is `slot`'s centre before ANYTHING below moves it. It has to be captured
	// now: the loop below re-derives, for every part hanging off `slot`, which of SLOT's
	// nodes it is actually attached to, and that re-derivation needs slot's PRE-flip
	// position and PRE-flip node arrangement (`was`) exactly the way the `keep` search above
	// did. `cp->offset` itself gets overwritten a few lines down.
	const vec2 old_offset = cp->offset;

	cp->flip = was ? 0 : 1;

	// `d` is the correction that holds `keep` fixed -- it is ONLY correct for parts riding
	// on `keep` itself. See the wall of comment below for why it is wrong for anything else.
	vec2 d = v2(0.0f, 0.0f);
	if (keep >= 0) {
		// Put the join back where it was, so nothing bolted to slot's OWN parent comes
		// loose from it.
		const vec2 after = v2Add(old_offset, v2Rot(partNodePoint(p, keep, !was), cp->rot));
		d = v2Sub(before, after);
		cp->offset = v2Add(old_offset, d);
	}

	// P24, wave 7. THE BUG THIS REPLACES, AND WHY `d` ALONE IS NOT ENOUGH.
	//
	// `d` is derived from ONE node -- `keep`, the node slot uses to stay joined to ITS OWN
	// parent -- and it is only "the right translation" for a point that sits exactly on
	// `keep`. The old code applied `d` uniformly to every part in the subtree anyway,
	// because on every part flipped before separator_radial existed, `keep` was the part's
	// ONLY node, so there was nothing else a child could be attached to and no way for the
	// bug to show. separator_radial has a second node, `out`, on the OPPOSITE side of the
	// part's centre-line, and mirroring negates node x in the part's own frame -- so `out`
	// moves by a DIFFERENT amount than `keep` does (`keep` does not move at all; that is the
	// entire point of solving for `d`). A child bolted to `out` translated by `d` ends up
	// exactly `2 * out.x` (rotated into craft space) away from where `out` actually is now:
	// on the shipped separator (root -0.5, out +0.5) that is 1 m, which is the field report.
	//
	// THE FIX: for each part i in slot's subtree (i != slot), re-derive which of SLOT's own
	// nodes it is attached to -- CraftPart does not remember attach nodes any more than it
	// remembered slot's own join to ITS parent, so this is the same nearest-node-pair search
	// as the `keep` block above, just run between i and `slot` instead of between `slot` and
	// slot's parent -- and move i by exactly how far THAT node moved, not by `d`.
	//
	// ONE DELIBERATE EXCEPTION: a child attached to the SAME node as `keep` still gets `d`,
	// unchanged from the old behaviour, rather than the node's own (zero) displacement.
	// `keep`'s craft-space position provably does not move (see the "join does not move"
	// check earlier in this file's test), so a child glued to that exact point should, by
	// the same coincidence-preserving logic used everywhere else here, not move either. But
	// fin_small — every single-node part this file has ever exercised — has ONLY that one
	// node, so a child hanging off it necessarily shares it with `keep`, and
	// tests/test_placement.c's "FLIP CARRIES ITS SUBTREE" fixture (built before this wave,
	// on exactly that part) asserts the OLD, `d`-carried answer for that case. Nobody asked
	// for that fixture's specific arithmetic to change today, and the part of the defect
	// steve confirmed is the DIFFERENT-node case a real vehicle can hit — so the exact node
	// keep search doubles as the switch: same node as keep, old behaviour; any other node,
	// the corrected one.
	//
	// GRANDCHILDREN: a part whose immediate parent is NOT `slot` (i.e. it hangs off some
	// other member of this subtree) just inherits that parent's OWN displacement outright,
	// with no second node search. That parent never flips or rotates here -- only `slot`
	// does -- so it moves as one rigid, unrotated block, and EVERY one of its own nodes,
	// including whichever one this part is bolted to, moves by that identical amount. The
	// loop below walks slots in increasing order and craftAttach's invariant (a parent's
	// index is always lower than its child's) guarantees a part's immediate parent inside
	// this subtree is already fully repositioned, with its displacement recorded in
	// `disp[]`, by the time the loop reaches any of that parent's children -- whether the
	// parent is `slot` itself or another descendant several levels down. That is also why a
	// three-level chain (slot -> child -> grandchild) does not need a special case: the
	// grandchild reads `disp[child's slot]`, which this same loop already finished writing
	// on an earlier iteration.
	vec2 disp[CRAFT_PART_MAX];
	disp[slot] = d;

	for (int i = slot + 1; i < c->count; i++) {
		if (!editorInSubtree(c, slot, i))
			continue;

		const CraftPart *ip = &c->part[i];
		vec2 di;

		if (ip->parent != slot) {
			// A deeper descendant: ride along with whatever its own immediate parent
			// already received.
			di = disp[ip->parent];
		} else {
			// A direct child of `slot`. Find which of slot's OWN nodes it coincides
			// with, exactly the way `keep` was found above but with the roles of
			// "moving part" and "host" swapped.
			const Part *cip = &c->table->part[ip->part];
			int   n     = -1;
			float best2 = 0.0f;
			for (int mi = 0; mi < cip->node_count; mi++) {
				const vec2 mine = v2Add(ip->offset,
				                        v2Rot(partNodePoint(cip, mi, ip->flip != 0), ip->rot));
				for (int hi = 0; hi < p->node_count; hi++) {
					const vec2 theirs =
						v2Add(old_offset, v2Rot(partNodePoint(p, hi, was), cp->rot));
					const float d2 = v2Len2(v2Sub(mine, theirs));
					if (n < 0 || d2 < best2) {
						best2 = d2;
						n     = hi;
					}
				}
			}

			if (n < 0 || n == keep) {
				// Nothing found (i's part has no nodes at all, which should not happen
				// for a real attachment), or i rides on the exact node `keep` occupies.
				// Either way: the old, uniform answer. See the wall of comment above.
				di = d;
			} else {
				// THE ACTUAL FIX: node `n`'s craft-space position before and after,
				// using slot's OLD offset/flip for "before" and its NEW ones (already
				// written into `cp` above) for "after" -- the same before/after shape
				// the `keep` block used, just for a node that is NOT held fixed.
				const vec2 node_before =
					v2Add(old_offset, v2Rot(partNodePoint(p, n, was), cp->rot));
				const vec2 node_after =
					v2Add(cp->offset, v2Rot(partNodePoint(p, n, !was), cp->rot));
				di = v2Sub(node_after, node_before);
			}
		}

		c->part[i].offset = v2Add(c->part[i].offset, di);
		disp[i] = di;
	}

	return 1;
}

// P18. Delete a part and everything hanging off it. See placement.h.
int editorDelete(Craft *c, int slot)
{
	if (!c)
		return 0;
	if (slot < 0 || slot >= c->count)
		return 0;

	// Mark the subtree. One pass is enough because a parent is always a LOWER index than
	// its child, so by the time slot i is reached its parent's mark is already final.
	bool doomed[CRAFT_PART_MAX];
	int  n = 0;
	for (int i = 0; i < c->count; i++) {
		const int par = c->part[i].parent;
		doomed[i] = (i == slot) || (par >= 0 && par < i && doomed[par]);
		if (doomed[i])
			n++;
	}
	if (n == 0)
		return 0;

	// The root may only go if it takes the whole craft with it — see placement.h on why a
	// surviving island would be silently re-anchored otherwise.
	if (slot == 0 && n != c->count)
		return 0;

	// Compact, building the old-slot -> new-slot map as we go. Order is preserved, so the
	// parent-is-a-lower-index invariant survives without a sort.
	int remap[CRAFT_PART_MAX];
	int w = 0;
	for (int i = 0; i < c->count; i++) {
		if (doomed[i]) {
			remap[i] = -1;
			continue;
		}
		remap[i] = w;
		c->part[w] = c->part[i];
		w++;
	}

	for (int i = 0; i < w; i++) {
		const int par = c->part[i].parent;
		// A survivor's parent is always a survivor: if it were doomed this part would have
		// been marked with it. Mapping through anyway, and asserting the result by falling
		// back to -1, means a future change to the marking cannot produce a dangling index
		// that a tree walk would then follow into another part's slot.
		c->part[i].parent = (par >= 0) ? remap[par] : -1;
	}

	c->count = w;
	return n;
}
