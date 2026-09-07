// APSIS — a craft: parts attached at nodes, and the mass properties that follow.
//
// Phase 4.3. This header is the SIM half and knows nothing about Box2D or citro3d:
// source/phys/craftbody.h turns a Craft into one rigid body, source/gfx/partdraw.h turns
// it into one batch of quads, and both read the same array built here. That split is what
// lets the whole of the assembly and mass maths be tested on the PC, where a wrong centre
// of mass is a printed number rather than a rocket that tips over on a handheld.
//
// WHY NODES AND NOT COORDINATES
//
// A part is placed by naming two attach nodes — "this part's `top` goes on that part's
// `bottom`" — never by typing an offset. The offset is then derived, so two parts cannot
// be placed overlapping or with a gap between them by arithmetic error, and Phase 7's
// build editor gets its snapping for free rather than as a second placement system.
// 4.1 defined the nodes for exactly this.
//
// WHY DENSITY PER FIXTURE, NOT A MASS SET ON THE BODY
//
// `craftPartDensity` exists because parts carry a MASS in kilograms (data/parts.txt) and
// Box2D wants a DENSITY per fixture. Handing Box2D a density of mass/area per part lets
// it compute the combined mass, centre of mass and rotational inertia itself, from the
// real polygon geometry, instead of us computing them and overriding its. One source of
// truth, and the moment of inertia — the number that decides whether a rocket rotates
// like a pencil or like a brick — comes out of the actual shapes rather than a guess.
//
// The assumption baked in is that a part's mass is spread uniformly over its hull. For a
// tank that is very nearly true. For a fuel tank that is DRAINING it stops being true,
// and Phase 4.4 is where that gets confronted.
//
// WHAT IS DELIBERATELY NOT HERE
//
// **No staging, no fuel flow, no throttle.** 4.4 and 5.2.
//
// PHASE 5.1 ADDED: the attachment GRAPH and welded GROUPS. Every slot now records the slot
// it was attached to (`parent`) and which welded body it belongs to (`group`). A Craft is
// still what the rocket IS, so a group id is part of the design and not of the state — a
// decoupler that has fired has changed the rocket, not just its fuel level. The mass
// arithmetic for a group lives in sim/weld.h; this file owns the graph.

#pragma once

#include <stdbool.h>

#include "sim/part.h"
#include "sim/vec2.h"

// Phase 5's target is an 80-part craft. 96 leaves headroom without making a Craft big
// enough to matter: at 28 bytes a slot this is 2688 bytes.
//
// RAISED TO 160 AT 7.6, and the reason is in PLAN.md rather than here: the editor stress
// test's stated worst case is "150 parts, full palette open, dragging". 96 could not hold
// the test, so the cap had to move before the phase could be run at all. 160 keeps the same
// proportion 96 had to Phase 5's 80 — a round number a little over the target, so that the
// worst case being measured is not also the edge of the array.
//
// The cost lands almost entirely in .bss, spread over everything that sizes an array by this:
// the Craft itself (28 B a slot, and there are two live — the editor holds one and the flight
// scene another), weld.h's WeldCache (28 B a slot), phys/craftbody.h's per-body engine and rcs
// index arrays, world.c's per-slot sprite and plume tables, fuel.h's `remaining`,
// stagelist.h's `stage_of`. The measured before/after is in the vault log for 7.6.
//
// The one place it was NOT free is the STACK. scene/editor.c's drawParts held a
// `PartSprite ps[CRAFT_PART_MAX]` local — 32 bytes a slot, so 3,072 bytes at 96 and 5,120 at
// 160, on a main thread that gets 32 KB. It is a file-scope static now; see the comment
// there. sim/aero.c's two Span arrays (12 B a slot, 3,840 bytes the pair) and
// phys/craftbody.c's ThrustPoint array are still locals and still fit, which is written down
// so the next raise knows where to look first.
#define CRAFT_PART_MAX 160

// The group every part starts in. There is exactly one until a decoupler fires (5.2).
#define CRAFT_GROUP_ROOT 0

// FREE PLACEMENT. How many welded groups one craft may hold: the main tree plus islands —
// parts the editor left detached, each its own rigid body at flight. Flight builds ONE BODY
// PER GROUP and bounds how many bodies exist (scene/world.c's WORLD_BODY_MAX), so the count
// of groups is bounded here, where refusing is one ignored drop rather than an island that
// silently never flies. world.c static-asserts the two agree.
#define CRAFT_GROUP_MAX 8

// 5.2. A `group` argument meaning "every part, whatever group it is in". The whole-craft
// geometry functions below are the group ones called with this, rather than a second loop
// with the filter left out — a filter that exists in one copy cannot be right in one and
// wrong in the other, which is exactly how a separated booster ends up claiming its
// parent's silhouette.
#define CRAFT_GROUP_ALL (-1)

typedef struct {
	int  part;      // index into the PartTable this craft was built from
	vec2 offset;    // the part's CENTRE, in craft space, metres
	float rot;      // radians, relative to the craft. Zero for everything at Phase 4.

	// 5.1. The slot this part was attached to, -1 for the root. This is the attachment
	// GRAPH, and it is recorded rather than re-derived from geometry: two parts whose
	// hulls happen to touch are not attached, and a decoupler (5.2) has to cut a specific
	// join rather than everything within a millimetre of it. Always LESS than the slot's
	// own index, because a part can only be attached to one that already exists — which is
	// what lets every walk up the tree terminate without a visited set.
	int parent;

	// 5.1. Which welded body this part belongs to. One Box2D body per group; every part in
	// a group is one rigid object with one combined mass, centre of mass, moment of
	// inertia and collision hull. All CRAFT_GROUP_ROOT until 5.2 splits one.
	int group;

	// 7.3. Only meaningful on a DECOUPLER: non-zero means "fire me on the same press as the
	// stage before me". It is the entire configuration surface of the staging panel, and it
	// lives on the part rather than in the panel so that it belongs to the design — a craft
	// saved in 7.4 keeps its staging, and a decoupler dragged to a different join keeps its
	// intent. sim/stagelist.h states why the ORDER stages fire in is deliberately NOT stored
	// here and is read out of the attachment graph instead.
	int stage_link;

	// P18. Non-zero means this part is MIRRORED about its own local Y axis — steve's flip
	// button, so that one fin part serves both sides of a rocket instead of needing a
	// left-handed twin in data/parts.txt.
	//
	// It lives on the SLOT and not on the Part for the same reason `rot` does: it is where
	// this copy was placed, not what the part is. Everything that reads geometry out of a
	// slot goes through partHullPoint/partNodePoint (sim/part.h) rather than indexing
	// `p->hull` directly, which is what makes one bit reach the collision hull, the aero
	// cross-section, the welded body's mass properties and the drawn sprite together.
	//
	// An INT and not a bool because CraftPart is serialised as a row of integers by
	// sim/craftfile.c, and a bool in the middle of that would be the one field needing its
	// own conversion at both ends.
	int flip;
} CraftPart;

typedef struct {
	const PartTable *table;   // borrowed, not owned; must outlive the craft
	CraftPart part[CRAFT_PART_MAX];
	int       count;
} Craft;

// Craft space has its ORIGIN AT THE ROOT PART'S CENTRE and +y along the rocket's own
// "up" — the direction its engines push it. Everything else is derived from the root, so
// there is exactly one place a craft's frame is defined.
void craftInit(Craft *c, const PartTable *table);

// The first part. Returns its slot index, or -1 if the id is not in the table.
int craftSetRoot(Craft *c, const char *part_id);

// Attach `part_id` by its own node `my_node` onto slot `to_slot`'s node `to_node`.
//
// The offset is derived: the new part's centre lands where its node coincides with the
// existing one. Returns the new slot index, or -1 on any failure — unknown part, unknown
// node on either side, bad slot, or no room. It never places a part it could not place
// exactly.
int craftAttach(Craft *c, const char *part_id,
                int to_slot, const char *to_node, const char *my_node);

// 7.2. The same, with the new part turned `rot` radians relative to the craft.
//
// This is the change the comment inside craftAttach promised. The new part's own node
// offset is ROTATED by `rot` before it is subtracted, so the two nodes still land exactly
// coincident and "attached" still means what it meant. `CraftPart.rot` is set, and every
// consumer of it — partdraw, plumedraw, craftbody's fixtures and thrust direction, aero's
// cross section, weld's hull — already composes it, so a rotated part draws, collides and
// flies correctly the moment it can be created.
//
// craftAttach is now this with `rot` = 0, so there is one placement path and not two.
int craftAttachAt(Craft *c, const char *part_id,
                  int to_slot, const char *to_node, const char *my_node, float rot);

// P16. Whether ANY part on this craft can fly it — steve's launch rule, stated in his own
// words on 2026-08-23: "rockets cannot launch unless they have a command pod".
//
// It lives here, in the sim layer, and not in scene/editor.c where the LAUNCH button is,
// for the reason every predicate in this header lives here: the editor is the FIRST place
// that asks the question, not the only place that ever will — a mission or a rescue
// contract asks the same thing of a craft nobody is looking at — and a rule the PC test
// suite can execute is a rule that goes red on a PC rather than on a handheld.
//
// It walks EVERY slot, including parts in islands the editor left detached, because the
// question the launch gate is really asking is "is there a pilot on this thing at all".
// A craft with no parts answers false, which is the answer an empty canvas deserves.
bool craftHasCommand(const Craft *c);

// Wet mass — dry plus a full load of propellant. Fuel BURN is 4.4's; until then a craft
// weighs what it weighs on the pad, which is the only mass Phase 4.3 can be honest about.
float craftWetMass(const Craft *c);
float craftDryMass(const Craft *c);

// Centre of mass in craft space, mass-weighted over the parts' centres. Returns the
// origin for an empty craft.
//
// This is the ANALYTIC centre, from part masses and offsets. Box2D computes its own from
// the fixture polygons, and tests/test_craft.c checks the two agree to within the
// difference a hull that is not centred on its part explains — which is the check that
// catches a part whose hull and whose declared size disagree.
vec2 craftCentreOfMass(const Craft *c);

// The density to hand Box2D for one part's fixture: its wet mass over its hull's area.
// Returns 0 for a massless or degenerate part rather than dividing by zero.
float craftPartDensity(const Craft *c, int slot);

// The signed area of a CCW convex polygon, in square metres. Exposed because
// craftPartDensity needs it and so does every test that wants to know whether a hull is
// the size it claims.
float craftHullArea(const vec2 *v, int n);

// The axis-aligned bounds of every part's hull, in craft space. Both outputs are set to
// the origin for an empty craft.
//
// `lo.y` is the one that matters at 4.3: it is how far the craft sticks out below its own
// origin, and therefore how high the origin has to be for the rocket to be standing ON the
// pad rather than buried in it. Deriving it from the hulls rather than from a part's
// declared size means a part whose art and collision disagree cannot make the craft float.
void craftBounds(const Craft *c, vec2 *lo, vec2 *hi);

// 5.2. The same bounds over ONE group. `lo.y` here is what a separated stage sits on —
// using the whole craft's would give a booster the ground clearance of the rocket it just
// let go of, which reads as a stage that lands two hundred metres in the air.
void craftGroupBounds(const Craft *c, int group, vec2 *lo, vec2 *hi);

// The craft's bounding radius from its own origin, in metres — the furthest any part's
// hull vertex reaches. Used by the viewport reject (4.7) and by the terrain-contact
// window (4.3, C17), both of which need "how big is this thing" without walking every
// vertex every frame.
float craftRadius(const Craft *c);

// 5.2. The same radius over ONE group, still measured from the CRAFT's origin rather than
// from the group's own centre — because that origin is where the group's Box2D body sits
// (every group keeps craft space, which is what makes a split a change of group id and not
// a change of coordinates), and the terrain window is built around the body.
float craftGroupRadius(const Craft *c, int group);

// ---- 5.1: welded groups ----------------------------------------------------------------
//
// A GROUP is the set of slots that compile to one rigid body. `craftBodyInit` builds a body
// from exactly one of them, so a craft with two groups is two bodies that can move
// independently — which is what staging is, and why the id lives on the part rather than
// being worked out at separation time.

// The group a slot belongs to, or -1 for a slot that does not exist.
int craftGroupOf(const Craft *c, int slot);

// How many parts are in a group. Zero for a group id nothing uses.
int craftGroupCount(const Craft *c, int group);

// The highest group id any part carries, or -1 for an empty craft. Group ids are handed
// out as "highest so far plus one", which keeps them contiguous from 0 — and contiguous is
// what lets flight find every island by scanning 0..CRAFT_GROUP_MAX-1 instead of keeping
// a list.
int craftGroupMax(const Craft *c);

// The group's ROOT — its only member whose parent is outside the group (or is -1). Returns
// -1 if the group is empty or has more than one such member, which is the same thing as
// saying it is not connected.
int craftGroupRoot(const Craft *c, int group);

// True if every member of the group reaches the group's root by walking `parent` links that
// stay INSIDE the group.
//
// This is the property the phrase "a CONNECTED part group" names, and it is worth a
// function because it is the one thing staging can break: cutting the wrong join leaves two
// islands sharing a group id, which Box2D would then weld into one body across empty space —
// a rocket flying in formation with its own booster, rigidly.
bool craftGroupConnected(const Craft *c, int group);

// Put `slot` and every part attached BELOW it — its whole subtree — into `group`. Returns
// how many slots were moved.
//
// The subtree, not a flood fill, because that is what a decoupler cuts: everything hanging
// off the far side of one join. Walking children of children is O(n^2) in the worst case and
// n is 96, so this is a few thousand integer compares once per staging event and not per
// frame.
int craftGroupAssignSubtree(Craft *c, int slot, int group);

// 5.2. The same, but only moving parts that are CURRENTLY in `from_group`. Pass
// CRAFT_GROUP_ALL to move the whole subtree, which is what the call above does.
//
// Staging needs this and the unfiltered version would be a bug there. The parent tree is the
// rocket's DESIGN and separating a stage does not rewrite it, so a booster jettisoned two
// minutes ago is still in the subtree of every decoupler above it. Firing one of those with
// no filter would silently pull that booster — wherever it is by now — into the group being
// created, and the body still flying it would find its parts had joined another rocket.
int craftGroupAssignSubtreeFrom(Craft *c, int slot, int from_group, int to_group);
