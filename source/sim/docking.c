// APSIS — docking implementation. Phase P7. See sim/docking.h for the contract; the .c
// carries only the arithmetic and the reasons the arithmetic is shaped the way it is.

#include "sim/docking.h"

#include <math.h>
#include <string.h>

#include "sim/wvec2.h"

// --------------------------------------------------------------------------------------
// Capture
// --------------------------------------------------------------------------------------

bool dockingCanCapture(const DockPortPose *a, const DockPortPose *b)
{
	if (!a || !b)
		return false;

	// The shyer port's reach governs. Summing the two would let a future long-range port
	// capture through a short-range one at a range neither player-facing number admits;
	// the master spec's 3 m is a distance between PORTS, not a budget they split.
	const float reach = (a->reach < b->reach) ? a->reach : b->reach;

	const vec2 sep = v2Sub(b->pos, a->pos);
	const float dist = v2Len(sep);
	if (!(dist <= reach))
		return false;

	// P24 — COINCIDENT FIRST, and this test used to sit BELOW the facing checks, where it
	// could never run. `sep` is the zero vector when the two ports share a position, so
	// both of the dots below are exactly 0.0f and both strict `> 0.0f` tests refuse — a
	// pair that had closed the whole way was rejected as though it were back to back, and
	// the comment promising otherwise described a branch nothing could reach. That is not
	// an exotic input: docking.h's soft weld damps the residual gap TOWARD zero on purpose,
	// so it is where a normal approach ends up.
	//
	// Above the facing checks rather than merged into them because at zero separation there
	// is no direction left to have an opinion about — sep carries the geometry, and a zero
	// vector carries none. The facing rule is untouched for every pair that is actually
	// apart, including one a millimetre out and pointing the wrong way (tests/test_docking.c
	// pins that case beside this one).
	if (dist <= 0.0f)
		return true; // coincident: the magnet has won already

	// Each face must point TOWARD the other. A strict test on a normalised dot against
	// zero means two ports side by side, or back to back, are refused even inside range —
	// which is the whole point of the facing check. `sep` need not be normalised for the
	// sign to be right.
	if (!(v2Dot(a->axis, sep) > 0.0f))
		return false;
	if (!(v2Dot(b->axis, v2Neg(sep)) > 0.0f))
		return false;

	// Closing speed: how fast the GAP is shrinking, which is the relative velocity
	// projected onto the line between the ports — not onto either port's axis, because
	// two ports sliding past each other on parallel axes are closing zero gap while
	// approaching each other not at all. Distances live in float here (vec2); the
	// -Wdouble-promotion discipline is about the ORBITAL doubles in wvec2, not this.

	const vec2 rel = v2Sub(b->vel, a->vel);
	const float closing = -v2Dot(rel, sep) / dist;
	return closing < DOCK_CAPTURE_SPEED;
}

// --------------------------------------------------------------------------------------
// Survivor
// --------------------------------------------------------------------------------------

int dockingPickSurvivor(float mass_a, float mass_b)
{
	return (mass_a >= mass_b) ? 0 : 1;
}

// --------------------------------------------------------------------------------------
// The weld
// --------------------------------------------------------------------------------------

bool dockingWeld(Craft *c, int keep_group, int gone_group,
                 vec2 keep_origin, float keep_rot,
                 vec2 gone_origin, float gone_rot,
                 int port_keep)
{
	if (!c || keep_group < 0 || gone_group < 0 || keep_group == gone_group)
		return false;
	if (keep_group >= CRAFT_GROUP_MAX || gone_group >= CRAFT_GROUP_MAX)
		return false;

	// Refuse-and-change-nothing starts here: every check that can fail happens before the
	// first write, and the one check that cannot (final connectivity) rolls back.
	int keep_n = 0, gone_n = 0;
	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group == keep_group)
			keep_n++;
		else if (c->part[i].group == gone_group)
			gone_n++;
	}
	if (keep_n == 0 || gone_n == 0)
		return false;
	// A disconnected group compiles to a body flying in formation with itself (craft.h);
	// welding garbage would only make the garbage bigger.
	if (!craftGroupConnected(c, keep_group) || !craftGroupConnected(c, gone_group))
		return false;

	const int root = craftGroupRoot(c, gone_group);
	if (root < 0)
		return false;

	// THE GRAFT. The incoming section needs exactly one parent edge into the merged group,
	// and the port join is the honest choice: it is where the magnets met, so it is the
	// seam an undock should reopen. The edge may only point from a higher slot index to a
	// lower one (header note: craftfile parsing refuses anything else), so when the port
	// sits ABOVE the incoming root there is no legal port join and the weld falls back to
	// whatever join the graph already had — a separated stage's root still parents to the
	// tank it decoupled from. An island with neither is refused outright rather than
	// silently welded by some invented edge.
	int graft = -1;
	if (port_keep >= 0 && port_keep < c->count &&
	    c->part[port_keep].group == keep_group && port_keep < root)
		graft = port_keep;
	if (graft < 0) {
		const int old_parent = c->part[root].parent;
		if (old_parent >= 0 && old_parent < c->count &&
		    c->part[old_parent].group == keep_group && old_parent < root)
			graft = old_parent;
	}
	if (graft < 0)
		return false;

	// Snapshot only what the mutation touches, indexed through the touched list, so a
	// rollback is three restores per slot instead of a leap of faith. The arrays are
	// CRAFT_PART_MAX because a group can in principle be the whole craft; together they
	// are ~2.6 KB, which the 32 KB main-thread stack carries for the one frame a weld
	// takes without noticing.
	int   touched[CRAFT_PART_MAX];
	vec2  off_old[CRAFT_PART_MAX];
	float rot_old[CRAFT_PART_MAX];
	int   grp_old[CRAFT_PART_MAX];
	int   touched_n = 0;
	int   root_parent_old = c->part[root].parent;

	for (int i = 0; i < c->count; i++) {
		if (c->part[i].group != gone_group)
			continue;
		touched[touched_n] = i;
		off_old[touched_n] = c->part[i].offset;
		rot_old[touched_n] = c->part[i].rot;
		grp_old[touched_n] = c->part[i].group;
		touched_n++;
	}

	// GEOMETRY. A craft-space point p drawn by the gone body lands at
	//
	//     x_w = R(gone_rot) * p + gone_origin
	//
	// and the same world point must be produced by the keep body drawing rewritten
	// coordinates q:
	//
	//     R(keep_rot) * q + keep_origin = x_w
	//     q = R(gone_rot - keep_rot) * p + R(-keep_rot) * (gone_origin - keep_origin)
	//
	// Part rotation composes additively for the same reason: the part's world angle was
	// gone_rot + rot, and it must stay that under keep_rot + rot'.
	const float drot = gone_rot - keep_rot;
	const vec2 shift = v2Rot(v2Sub(gone_origin, keep_origin), -keep_rot);

	for (int k = 0; k < touched_n; k++) {
		CraftPart *cp = &c->part[touched[k]];
		cp->offset = v2Add(v2Rot(off_old[k], drot), shift);
		cp->rot    = rot_old[k] + drot;
		cp->group  = keep_group;
	}
	c->part[root].parent = graft;

	// The gate. Every input group was checked connected above and the graft rules were
	// built to preserve single-rootedness, so reaching here with a broken graph would
	// mean one of those beliefs was wrong — which is exactly the situation a rollback
	// exists for, and why the caller gets `false` instead of a rocket welded to itself.
	if (!craftGroupConnected(c, keep_group)) {
		for (int k = 0; k < touched_n; k++) {
			CraftPart *cp = &c->part[touched[k]];
			cp->offset = off_old[k];
			cp->rot    = rot_old[k];
			cp->group  = grp_old[k];
		}
		c->part[root].parent = root_parent_old;
		return false;
	}

	return true;
}

// --------------------------------------------------------------------------------------
// The link table
// --------------------------------------------------------------------------------------

static DockLink s_link[DOCK_LINK_MAX];
static int      s_linkCount;

void dockingLinksClear(void)
{
	s_linkCount = 0;
}

bool dockingLinkAdd(int a_slot, int b_slot)
{
	if (dockingLinksPaired(a_slot, b_slot))
		return false; // already recorded: a duplicate would answer every test twice
	if (s_linkCount >= DOCK_LINK_MAX)
		return false;
	// Canonical order, lower slot first — the save text and every comparison then agree
	// without either side remembering which way the pair was added.
	if (a_slot > b_slot) {
		const int t = a_slot;
		a_slot = b_slot;
		b_slot = t;
	}
	s_link[s_linkCount].a_slot = a_slot;
	s_link[s_linkCount].b_slot = b_slot;
	s_linkCount++;
	return true;
}

void dockingLinkDrop(int i)
{
	if (i < 0 || i >= s_linkCount)
		return;
	s_link[i] = s_link[s_linkCount - 1];
	s_linkCount--;
}

int             dockingLinkCount(void) { return s_linkCount; }
const DockLink *dockingLinkGet(int i) { return (i >= 0 && i < s_linkCount) ? &s_link[i] : NULL; }

bool dockingLinksPaired(int a_slot, int b_slot)
{
	for (int i = 0; i < s_linkCount; i++) {
		const int lo = (a_slot < b_slot) ? a_slot : b_slot;
		const int hi = (a_slot < b_slot) ? b_slot : a_slot;
		if (s_link[i].a_slot == lo && s_link[i].b_slot == hi)
			return true;
	}
	return false;
}

bool dockingLinksOccupied(int slot)
{
	for (int i = 0; i < s_linkCount; i++)
		if (s_link[i].a_slot == slot || s_link[i].b_slot == slot)
			return true;
	return false;
}

void dockingLinksToSave(WorldSave *ws)
{
	if (!ws)
		return;
	ws->link_count = 0;
	for (int i = 0; i < s_linkCount && ws->link_count < DOCK_LINK_MAX; i++) {
		ws->link[ws->link_count].a_slot = s_link[i].a_slot;
		ws->link[ws->link_count].b_slot = s_link[i].b_slot;
		ws->link_count++;
	}
}

void dockingLinksFromSave(const WorldSave *ws)
{
	dockingLinksClear();
	if (!ws)
		return;
	for (int i = 0; i < ws->link_count && s_linkCount < DOCK_LINK_MAX; i++)
		dockingLinkAdd(ws->link[i].a_slot, ws->link[i].b_slot);
}
