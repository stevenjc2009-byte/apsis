#include "sim/craft.h"

#include <math.h>
#include <string.h>

void craftInit(Craft *c, const PartTable *table)
{
	c->table = table;
	c->count = 0;
}

int craftSetRoot(Craft *c, const char *part_id)
{
	if (!c->table || c->count != 0)
		return -1;

	const Part *p = partFind(c->table, part_id);
	if (!p)
		return -1;

	// The root defines craft space, so its offset is the origin by construction rather
	// than by arithmetic. Everything else in the craft is measured from here.
	c->part[0].part   = (int)(p - c->table->part);
	c->part[0].offset = v2(0.0f, 0.0f);
	c->part[0].rot    = 0.0f;
	c->part[0].parent = -1;             // 5.1. The root is the one part attached to nothing.
	c->part[0].group  = CRAFT_GROUP_ROOT;
	c->part[0].stage_link = 0;          // 7.3. Nothing fires before the first stage anyway.
	c->part[0].flip       = 0;          // P18. A part arrives drawn the way it was drawn.
	c->count = 1;
	return 0;
}

int craftAttach(Craft *c, const char *part_id,
                int to_slot, const char *to_node, const char *my_node)
{
	// One placement path, not two. 7.2 added the angle; upright is the angle zero.
	return craftAttachAt(c, part_id, to_slot, to_node, my_node, 0.0f);
}

int craftAttachAt(Craft *c, const char *part_id,
                  int to_slot, const char *to_node, const char *my_node, float rot)
{
	if (!c->table || to_slot < 0 || to_slot >= c->count || c->count >= CRAFT_PART_MAX)
		return -1;

	const Part *host = &c->table->part[c->part[to_slot].part];
	const Part *add  = partFind(c->table, part_id);
	if (!add)
		return -1;

	const int hi = partNodeIndex(host, to_node);
	const int ai = partNodeIndex(add,  my_node);
	if (hi < 0 || ai < 0)
		return -1;   // an unplaceable part is not placed. See the header.

	// The host node's position in CRAFT space, then back off by where the new part's own
	// node sits relative to its centre. The two nodes end up coincident, which is what
	// "attached" means — there is no gap term and no overlap term to get wrong.
	//
	// 7.2. BOTH node positions are now rotated: the host's by the host's own angle, the
	// new part's by the angle it is being placed at. Before 7.2 every part was upright and
	// neither term existed; with a rotated part in the craft, leaving the host term out
	// would put every child of a turned part at the position it would have had if the
	// parent had never turned — visibly detached, and detached by more the further the node
	// is from the part's centre.
	//
	// P18. And the host's node is mirrored when the host is: a fin flipped by the editor
	// keeps its nodes where the sprite now shows them, or the next part attached to it
	// snaps to where the node used to be.
	const vec2 host_node = v2Add(c->part[to_slot].offset,
	                             v2Rot(partNodePoint(host, hi, c->part[to_slot].flip != 0),
	                                   c->part[to_slot].rot));

	const int slot = c->count++;
	c->part[slot].part   = (int)(add - c->table->part);
	c->part[slot].offset = v2Sub(host_node, v2Rot(add->node[ai].pos, rot));
	c->part[slot].rot    = rot;

	// 5.1. The graph, recorded at the moment the join is made. `to_slot` is always smaller
	// than `slot` because it had to exist to be attached to, which is the invariant every
	// tree walk below relies on to terminate.
	c->part[slot].parent = to_slot;
	c->part[slot].group  = c->part[to_slot].group;   // attached means welded, until 5.2 cuts it

	// 7.3. A part arrives with its own press: linking it to the stage before it is a choice
	// the player makes in the staging panel, never a default. See sim/stagelist.h.
	c->part[slot].stage_link = 0;

	// P18. Unflipped, always. The editor's flip button is the only thing that sets this bit,
	// and a Craft is a plain struct that nothing memsets — leaving the field out here is how
	// a fin arrived attached to a MIRRORED copy of a root node that was never flipped, which
	// is exactly the failure tests/test_placement.c caught the first time it looked.
	c->part[slot].flip = 0;
	return slot;
}

int craftGroupOf(const Craft *c, int slot)
{
	if (slot < 0 || slot >= c->count)
		return -1;
	return c->part[slot].group;
}

int craftGroupCount(const Craft *c, int group)
{
	int n = 0;
	for (int i = 0; i < c->count; i++)
		if (c->part[i].group == group)
			n++;
	return n;
}

int craftGroupMax(const Craft *c)
{
	int max = -1;
	for (int i = 0; i < c->count; i++)
		if (c->part[i].group > max)
			max = c->part[i].group;
	return max;
}

int craftGroupRoot(const Craft *c, int group)
{
	int root = -1;
	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group != group)
			continue;

		const int p = c->part[i].parent;
		if (p >= 0 && p < c->count && c->part[p].group == group)
			continue;   // has a parent inside the group, so it is not the root

		if (root >= 0)
			return -1;  // two roots means two islands sharing an id. See the header.
		root = i;
	}
	return root;
}

bool craftGroupConnected(const Craft *c, int group)
{
	const int root = craftGroupRoot(c, group);
	if (root < 0)
		return false;

	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group != group)
			continue;

		// Walk up. `parent` is always a smaller index, so this cannot loop; the only way
		// out other than the root is stepping onto a part in a different group, which is
		// exactly the disconnection being looked for.
		int at = i;
		while (at != root) {
			const int p = c->part[at].parent;
			if (p < 0 || c->part[p].group != group)
				return false;
			at = p;
		}
	}
	return true;
}

int craftGroupAssignSubtree(Craft *c, int slot, int group)
{
	return craftGroupAssignSubtreeFrom(c, slot, CRAFT_GROUP_ALL, group);
}

int craftGroupAssignSubtreeFrom(Craft *c, int slot, int from_group, int to_group)
{
	if (slot < 0 || slot >= c->count)
		return 0;
	if (from_group != CRAFT_GROUP_ALL && c->part[slot].group != from_group)
		return 0;

	c->part[slot].group = to_group;
	int moved = 1;

	// Everything after `slot` that reaches `slot` by walking parents. Only slots AFTER it
	// need testing: a part attached before `slot` existed cannot be below it.
	//
	// The walk is against the PARENT tree and not against the group ids, deliberately — if
	// it followed group ids it would stop at the first part already moved and the answer
	// would depend on the order of the sweep.
	//
	// 5.2. `from_group` is a MEMBERSHIP filter on the parts that get moved, not a change to
	// how the tree is walked, and the two are not the same thing. A stage that separated
	// earlier is still below this slot in the parent tree for ever — the graph is the
	// rocket's design and separating does not rewrite it — so without the filter, firing an
	// upper decoupler would reach down past a booster that left minutes ago and drag it into
	// the new group. Measured as exactly that: after firing D2 and then D1 on a three-stage
	// stack, group 1 held nothing and group 2 held five parts.
	for (int i = slot + 1; i < c->count; i++) {
		if (from_group != CRAFT_GROUP_ALL && c->part[i].group != from_group)
			continue;

		int at = c->part[i].parent;
		while (at > slot)
			at = c->part[at].parent;

		if (at == slot) {
			c->part[i].group = to_group;
			moved++;
		}
	}
	return moved;
}

bool craftHasCommand(const Craft *c)
{
	// No table means no parts to ask about — a craft that was never craftInit'd, which
	// the editor can hand us on the very first frame of a fresh world. Every other
	// function in this file takes a live craft for granted; this one cannot, because it
	// is asked by a UI control that exists before the craft does.
	if (!c || !c->table)
		return false;
	for (int i = 0; i < c->count; i++)
		if (partIsCommand(&c->table->part[c->part[i].part]))
			return true;
	return false;
}

float craftWetMass(const Craft *c)
{
	float m = 0.0f;
	for (int i = 0; i < c->count; i++)
		m += partWetMass(&c->table->part[c->part[i].part]);
	return m;
}

float craftDryMass(const Craft *c)
{
	float m = 0.0f;
	for (int i = 0; i < c->count; i++)
		m += c->table->part[c->part[i].part].dry_mass;
	return m;
}

vec2 craftCentreOfMass(const Craft *c)
{
	float m_total = 0.0f;
	vec2  sum     = v2(0.0f, 0.0f);

	for (int i = 0; i < c->count; i++) {
		const float m = partWetMass(&c->table->part[c->part[i].part]);
		sum     = v2Add(sum, v2Scale(c->part[i].offset, m));
		m_total += m;
	}

	if (m_total <= 0.0f)
		return v2(0.0f, 0.0f);
	return v2Scale(sum, 1.0f / m_total);
}

float craftHullArea(const vec2 *v, int n)
{
	if (n < 3)
		return 0.0f;

	// The shoelace formula. The hull is guaranteed CCW and convex by part.c, so this is
	// positive without needing an absolute value — and if it ever came out negative that
	// would mean the guarantee had broken, which is worth not hiding.
	float area2 = 0.0f;
	for (int i = 0; i < n; i++)
		area2 += v2Cross(v[i], v[(i + 1) % n]);
	return area2 * 0.5f;
}

float craftPartDensity(const Craft *c, int slot)
{
	if (slot < 0 || slot >= c->count)
		return 0.0f;

	const Part *p    = &c->table->part[c->part[slot].part];
	const float area = craftHullArea(p->hull, p->hull_count);
	// P24, wave 7. Consistency with sim/fuel.c's craftFuelDensity, which does the identical
	// division and got the identical guard: `area <= 0.0f` is false for a NaN area.
	// Reachability is low — hull geometry comes from the static data/parts.txt, not runtime
	// input — so this is a consistency fix rather than a proven bug.
	if (!(area > 0.0f))
		return 0.0f;

	// kg per square metre. APSIS is 2D, so "density" here is areal, and Box2D's mass
	// integration over the polygon then returns exactly partWetMass for this fixture —
	// which is the property tests/test_craft.c asserts rather than assumes.
	return partWetMass(p) / area;
}

void craftBounds(const Craft *c, vec2 *lo, vec2 *hi)
{
	craftGroupBounds(c, CRAFT_GROUP_ALL, lo, hi);
}

void craftGroupBounds(const Craft *c, int group, vec2 *lo, vec2 *hi)
{
	vec2 mn = v2(0.0f, 0.0f);
	vec2 mx = v2(0.0f, 0.0f);
	bool any = false;

	for (int i = 0; i < c->count; i++) {
		// 5.2. One group, or every group for CRAFT_GROUP_ALL.
		if (group != CRAFT_GROUP_ALL && c->part[i].group != group)
			continue;

		const Part *p = &c->table->part[c->part[i].part];
		for (int k = 0; k < p->hull_count; k++) {
			// Same order as craftRadius and as the renderer: the part's own rotation
			// first, then its offset in the craft.
			const vec2 w = v2Add(c->part[i].offset,
			                     v2Rot(partHullPoint(p, k, c->part[i].flip),
			                           c->part[i].rot));
			if (!any) {
				mn = mx = w;
				any = true;
				continue;
			}
			if (w.x < mn.x) mn.x = w.x;
			if (w.y < mn.y) mn.y = w.y;
			if (w.x > mx.x) mx.x = w.x;
			if (w.y > mx.y) mx.y = w.y;
		}
	}

	if (lo) *lo = mn;
	if (hi) *hi = mx;
}

float craftRadius(const Craft *c)
{
	return craftGroupRadius(c, CRAFT_GROUP_ALL);
}

float craftGroupRadius(const Craft *c, int group)
{
	float far2 = 0.0f;

	for (int i = 0; i < c->count; i++) {
		if (group != CRAFT_GROUP_ALL && c->part[i].group != group)
			continue;

		const Part *p = &c->table->part[c->part[i].part];
		for (int k = 0; k < p->hull_count; k++) {
			// Hull vertices are part-local, so they need the part's own rotation before
			// its offset — the same order the renderer and the physics body use. At
			// Phase 4 rot is always zero and v2Rot is the identity; writing it out costs
			// nothing at load time and stops this being wrong the day it is not.
			const vec2 w = v2Add(c->part[i].offset,
			                     v2Rot(partHullPoint(p, k, c->part[i].flip),
			                           c->part[i].rot));
			const float d2 = v2Len2(w);
			if (d2 > far2)
				far2 = d2;
		}
	}

	return sqrtf(far2);
}
