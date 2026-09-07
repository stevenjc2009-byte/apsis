// APSIS — the build editor's placement model. Phase 7.2.
//
// WHY THIS FILE IS NOT CALLED editor.c
//
// It was, and it did not link. devkitPro's 3ds_rules puts every object in ONE flat build
// directory keyed by BASENAME, so source/sim/editor.c and source/scene/editor.c both
// produced editor.o and one silently replaced the other. The verbatim failure was
// `multiple definition of 'editorPaletteVerts'` followed by `undefined reference to
// 'editorFindSnap'` — the scene's symbols duplicated and the sim's missing, from a single
// collision. Source basenames are globally unique in this project as a result, and that
// is a build-system constraint rather than a naming preference. The API keeps the
// `editor` prefix because it is the editor's model; only the file moved.
//
// This is the half of the editor that has no screen in it. Where a part lands when the
// stylus lets go, which node pair it snapped to, what rotating and mirroring do to the
// craft — all of it is arithmetic over a Craft, so all of it can be tested on the PC.
// `scene/editor.c` owns the touch input and the drawing and calls into here; it makes no
// placement decisions of its own. That split is the same one sim/ and scene/ have had
// since 4.3, and it matters more here than anywhere else in the project, because the 3DS
// stylus is the one input the desktop harness cannot drive at all (H20). Everything below
// is proven on the host or it is not proven.
//
// WHY SNAPPING IS A SEARCH OVER NODE PAIRS
//
// sim/craft.h already refuses to place a part except by naming two attach nodes, and
// derives the offset so the two coincide. So the editor never computes a position: it
// picks the PAIR whose two nodes are closest to where the player has dragged the ghost,
// and hands that pair to craftAttach. There is exactly one placement code path, the one
// the flight craft was already built with, and "snapping" is choosing its arguments.
//
// A consequence worth stating, and the one deliberate change from 7.2's rule: a drag that
// is not near any node pair now places the part WHERE THE PEN LET GO rather than nowhere.
// A part attached to nothing is an ISLAND — its own welded group — and flight already
// knows what to do with one: one body per group, so an island launches beside the rocket
// and falls under gravity exactly like a separated booster. The 7.2 refusal existed because
// "attached to nothing" had no meaning the physics could honour; free placement gives it
// one. editorPlaceFree and editorDetach below are that path, and CRAFT_GROUP_MAX bounds
// how many islands one craft may hold.
//
// ROTATION
//
// craftAttach never composed part rotation, and said so: *"When 5.x introduces rotated
// attachment this is the one place that changes, and CraftPart.rot is already carried for
// it."* 7.2 is where that happens — craftAttachAt is craftAttach with an angle, the node
// offset rotated by it, and craftAttach is now that function called with zero. Every
// consumer of `CraftPart.rot` (partdraw, plumedraw, craftbody, aero, weld) already
// composes it, so a rotated part draws, collides and drags correctly the moment it can be
// created.
//
// DELETION AND FLIP — ADDED IN P18, BECAUSE HE ASKED FOR THEM
//
// This section used to read *"No deletion. PLAN.md 7.2 is 'stylus placement, attach-node
// snapping, drag, rotate, mirror' and delete is not in it. It is not an oversight to be
// helpfully corrected here."* That was the right call at 7.2 and it is superseded, not
// wrong: on 2026-08-24 steve asked for both in his own words —
//
//   *"make sure there's a way to, like, delete parts. Like, if you've accidentally taken
//   out a part that you didn't mean to bring out, make it... so if you drag it to, like,
//   the bottom of the screen or something, it gets rid of it. And also add a flip button.
//   So say you take out one of, like, the aerodynamic small fins, you can click on it and
//   click the little flip button, and it'll flip the part."*
//
// So the paragraph is kept above rather than deleted, because "not in the plan" and "the
// player asked for it" are different reasons and the file should show which one changed.
//
// **Still not here: no undo, no symmetry mode, no part inspector.** Nobody has asked.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"
#include "sim/part.h"
#include "sim/vec2.h"

// A chosen node pair and the placement it implies. `dist` is how far apart the two nodes
// were BEFORE snapping, i.e. how far the ghost is about to jump — the editor shows the
// ghost at the snapped position, so this is the number that decides whether the jump is
// small enough to feel like a snap rather than a teleport.
typedef struct {
	int   to_slot;   // existing slot the new part attaches onto
	int   to_node;   // node index on that slot's part
	int   my_node;   // node index on the part being placed
	vec2  offset;    // where the placed part's CENTRE ends up, craft space, metres
	float dist;      // metres between the two nodes before the snap
} EditorSnap;

// The best node pair for dropping a NEW part `part_id`, drawn with its centre at `ghost`
// and rotated `rot` radians, anywhere within `radius` metres.
//
// "Best" is nearest, and ties go to the LOWER to_slot then the lower to_node then the
// lower my_node, so the same drag always produces the same craft. Returns false and
// leaves `out` untouched when nothing is in range, when the part id is unknown, or when
// the craft is full.
bool editorFindSnap(const Craft *c, const char *part_id, vec2 ghost, float rot,
                    float radius, EditorSnap *out);

// The same search for MOVING a part that is already placed. `moving_slot` and everything
// hanging off it are excluded as hosts — a part cannot be attached to itself or to
// anything it is carrying, which is the cycle this rules out.
//
// Also refuses any host whose slot index is >= `moving_slot`. CraftPart.parent is an ARRAY
// INDEX and every walk in sim/craft.c terminates because a parent is always a lower index
// than its child; re-parenting upwards would break that invariant for every one of them.
// The restriction is visible to the player as "you cannot hang the bottom of the rocket
// off the top of something you added later", and it is enforced here rather than left to
// be discovered as an infinite loop on a handheld.
bool editorFindSnapFor(const Craft *c, int moving_slot, vec2 ghost, float rot,
                       float radius, EditorSnap *out);

// Place a new part using a snap from editorFindSnap. Returns the new slot, or -1.
// `rot` must be the same angle the snap was found with; passing a different one is
// rejected rather than silently placing the part somewhere else.
int editorPlace(Craft *c, const char *part_id, const EditorSnap *snap, float rot);

// FREE PLACEMENT. Place `part_id` with its centre at `pos`, attached to NOTHING: its own
// welded group, so at flight it is its own body beside the rocket. Refuses an empty craft
// — the FIRST part goes through the scene's set-root path instead — and refuses once
// CRAFT_GROUP_MAX groups exist, because flight cannot fly a body for each. Returns the
// new slot, or -1.
int editorPlaceFree(Craft *c, const char *part_id, vec2 pos, float rot);

// Re-attach `slot` — and rigidly carry its whole subtree — to the join in `snap`.
// Returns the number of parts moved (always >= 1) or 0 on refusal. Refuses the root, a
// snap whose to_slot is inside the moving subtree, and a to_slot >= slot (see above).
//
// Re-attaching an ISLAND is what welds it back on: every moved part that was in the
// moving root's old group leaves with the host's group. Parts of the subtree that belonged
// to some OTHER island keep their own group — dragging a tree part that has an island
// hanging under it carries the island along without swallowing it.
int editorMove(Craft *c, int slot, const EditorSnap *snap, float rot);

// FREE DETACH. Move `slot` and its rigidly-carried subtree so the root of the moved piece
// sits at `pos`, attached to nothing. If the subtree was the whole of its welded group it
// keeps that group; otherwise it gets a fresh one (and refuses when CRAFT_GROUP_MAX ids
// are gone). Refuses the root — slot 0 defines craft space — and any bad slot. Returns
// parts moved, or 0 on refusal.
int editorDetach(Craft *c, int slot, vec2 pos);

// Turn `slot` and its subtree by `d` radians about `slot`'s own centre. The subtree turns
// WITH it: a rotated tank carries its engine round, which is what a player dragging a
// rotation handle means by rotating a part. Returns parts affected, 0 for a bad slot.
int editorRotate(Craft *c, int slot, float d);

// Mirror `slot` and its subtree about the craft's own vertical axis (x -> -x, rot ->
// -rot). Returns parts affected, 0 for a bad slot.
//
// About the CRAFT's axis and not the part's, because the thing a player wants when they
// mirror a side booster is for it to appear on the other side of the rocket. Mirroring
// about the part's own centre would leave it exactly where it is, which is a no-op with
// extra steps for anything symmetric.
//
// Mirroring twice is the identity, and the test suite asserts that rather than trusting
// it — a sign error here is invisible on a symmetric craft and fatal on an asymmetric one.
int editorMirror(Craft *c, int slot);

// The slot whose hull contains `p` (craft space), searched from the LAST part backwards so
// the most recently added part wins an overlap — that is also the draw order, so the part
// the player can see is the part they select. -1 if nothing contains it.
int editorHitTest(const Craft *c, vec2 p);

// P18. MIRROR ONE PART IN PLACE — the flip button. Toggles `slot`'s own flip bit so its
// sprite, its collision hull, its aero silhouette and its attach nodes all mirror about the
// part's local Y axis. Returns 1, or 0 for a bad slot.
//
// It flips ONE PART, not a subtree, because that is what he asked for: *"you can click on
// it and click the little flip button, and it'll flip the part."* editorMirror is still the
// function that mirrors a whole side booster across to the other side of the rocket, and
// since P18 it toggles this bit on everything it moves so that the parts arrive mirrored as
// well as relocated.
//
// THE JOIN IS HELD STILL. A fin's attach node is off to one side, so mirroring the part
// would move that node — and the fin would visibly jump away from the tank it is bolted to.
// So the join is found first (the part's own node nearest to any node of its parent),
// mirrored, and the whole moved piece translated back by the difference. A part attached to
// nothing has no join to hold, and keeps its centre instead.
int editorFlip(Craft *c, int slot);

// P18. DELETE `slot` AND ITS WHOLE SUBTREE — the drag-to-the-bottom-of-the-screen gesture.
// Returns how many parts were removed, or 0 on refusal.
//
// The SUBTREE goes with it, which is the same rule dragging already follows: editorMove and
// editorDetach carry everything hanging off the part being dragged, so a drag that ends over
// the bin removing exactly what a drag that ended anywhere else would have carried is the
// only version that is not a surprise.
//
// Refuses to delete the ROOT unless the root's subtree is the entire craft — i.e. unless the
// craft ends up empty. Slot 0 defines craft space and every other offset is measured from
// it, so deleting a root that still has detached islands beside it would silently re-anchor
// them; refusing is honest, and "delete everything" still works because it usually IS
// everything.
//
// Surviving slots are compacted down and every `parent` index remapped, so the invariant the
// whole of sim/craft.c relies on — a parent is always a LOWER index than its child — holds
// afterwards. tests/test_placement.c asserts that rather than trusting it.
int editorDelete(Craft *c, int slot);

// True if `maybe_descendant` is `slot` itself or hangs off it. Exposed because both
// editorFindSnapFor and editorMove need it and a second copy of a subtree walk is a
// second chance to get the termination condition wrong.
bool editorInSubtree(const Craft *c, int slot, int maybe_descendant);
