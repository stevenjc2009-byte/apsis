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
			const vec2 host_node = v2Add(c->part[s].offset,
			                             v2Rot(host->node[hi].pos, c->part[s].rot));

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
		moved++;
	}
	return moved;
}

// A point is inside a CCW convex hull iff it is never to the right of one of its edges.
// The point is transformed into the part's own frame instead of transforming the hull —
// same answer, one rotation instead of up to PART_HULL_MAX of them.
static bool editorPointInHull(const Part *part, vec2 offset, float rot, vec2 p)
{
	if (part->hull_count < 3)
		return false;

	const vec2 local = v2Rot(v2Sub(p, offset), -rot);

	for (int k = 0; k < part->hull_count; k++) {
		const vec2 a = part->hull[k];
		const vec2 b = part->hull[(k + 1) % part->hull_count];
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
		if (editorPointInHull(part, c->part[i].offset, c->part[i].rot, p))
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
