// APSIS — docking: two bodies becoming one craft, mid-flight. Phase P7.
//
// Staging (sim/staging.h) cuts one craft into two by handing a subtree a fresh group id.
// Docking is that sentence read backwards: two groups become one, the smaller body's id is
// retired into the larger's, and the join is recorded so the pair can be told apart from a
// stack that was bolted together in the builder. Nothing about Box2D appears in this file —
// like staging, the sim half owns which parts belong to which group, and phys/craftbody.h's
// rebuild turns the new graph into the one rigid body the player sees.
//
// THE CAPTURE RULE (master spec v0.7)
// -----------------------------------
// Two BODIES dock when each has an undocked docking-port face pointing at the other, the
// faces are within the port's `dock` range of data/parts.txt (3.0 m as shipped), and the
// closing speed is under DOCK_CAPTURE_SPEED. All three checks are pure geometry over the
// poses the caller supplies — this file never reaches into a CraftBody, which is what makes
// the whole capture decision host-testable without an instance of Box2D in the building.
//
// A port captures through EITHER face (top or bottom), because the part is an inline ring:
// which face matters is the caller's business, and this file just judges the two poses it
// is handed.
//
// THE SOFT WELD, AND WHY CAPTURE IS NOT THE SAME FRAME AS THE MERGE
// -----------------------------------------------------------------
// Snapping two bodies into one rigid body across a 1 m/s closing speed reads as a crash:
// the solver would have to eat the relative momentum in a single step. So a capture opens a
// ~DOCK_WELD_TIME window in which the scene layer bleeds the two bodies' velocities toward
// their common momentum and eases the remaining gap closed (the "magnetic" pull), and only
// when the pair has nearly stopped relative to itself does it call dockingWeld below. The
// damping itself lives at the call site because it writes Box2D velocity; what lives here is
// the arithmetic both sides agree on — the constants, and the survivor rule.
//
// THE WELD
// --------
// dockingWeld renumbers every slot of `gone_group` into `keep_group` and rewrites their
// craft-space offsets so the merged hull compiles exactly where the two bodies physically
// are — a group keeps craft space (craft.h), so a merge that did not rewrite offsets would
// resurrect the sections at wherever they sat when they first separated. The transform is
// written out in the .c next to the code that performs it.
//
// TWO RULES THE STAGING CODE HOLDS THAT A MERGE MUST NOT BREAK:
//
//   * Group ids are never recycled while the craft exists (staging.h). A weld FREES an id
//     rather than allocating one — and freeing is the one way an id comes back into play,
//     because after a full merge NO slot carries it and staging's "one past the highest"
//     will hand it out again. That is safe for a reason worth stating once: the rule
//     exists to stop a body that OUTLIVES its group being handed parts from another
//     rocket, and nothing outlives a weld — the scene layer destroys the dying body in
//     the same frame, before anything can step. Welding never hands out an id ITSELF;
//     eight groups in use weld to seven, never to nine.
//
//   * A part's parent slot always has a LOWER index than the part (craft.h) — and unlike
//     the walks, this one is load-bearing outside the process: craftfile parsing refuses a
//     later parent, so a graft that ignored it would build a docked pair that could not
//     survive its own save. The graft direction therefore depends on slot order, and there
//     is an island arrangement (rare, hand-written-file territory) where no legal join
//     exists and the weld refuses outright.
//
// UNDOCK
// ------
// There is none here, on purpose. The incoming section's root is grafted onto the port
// join, so the decoupler chain the pair was built with still separates them: firing it
// re-splits exactly along the seam the magnets made, through code that predates docking
// and has not changed. The shipping port deliberately carries no `separate` of its own —
// as a decoupler it would sit DEEPER in the queue than the real separator under it and
// eject itself first (data/parts.txt). A pair joined without any decoupler between them,
// two lone islands say, has nothing to fire and stays docked; that limitation is the
// price of not inventing a second separation mechanism.
//
// THE LINK TABLE, AND WHY IT IS NOT DERIVED FROM THE GRAPH
// --------------------------------------------------------
// After a weld the two port slots sit in one group and nothing about the graph says "dock"
// as opposed to "built this way". The table records the pairs, for two jobs: a port in a
// link is OCCUPIED (one dock per port), and a pair in a link will not RE-capture until they
// have separated beyond capture range again — without which undocking would be impossible,
// because a freshly split pair sits 0 m apart at well under 1 m/s and would snap straight
// back together the same frame. The table persists through world.sav (additive `link`
// lines, version unchanged — the islands precedent) via the two bridge functions at the
// bottom, which is also why this otherwise-pure module holds state: it keeps scene/world.c's
// entire docking footprint down to one call per site.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"
#include "sim/worldsave.h"
#include "sim/vec2.h"

// Master spec v0.7. Closing speed ABOVE this refuses capture: a 1 m/s kiss is a landing,
// not a docking, and welding into it would read as the impact the soft weld exists to
// avoid. There is deliberately no LOWER bound — a pair drifting apart at 0.1 m/s still
// captures, because refusing would mean two ports that grazed past each other could never
// come back while the player watches, which no magnet ever did.
#define DOCK_CAPTURE_SPEED 1.0f

// Seconds of soft-weld damping the scene layer aims for between capture and merge. Four
// steps at 60 fps: long enough that the eye reads a magnetic pull rather than a snap,
// short enough that a player cannot fly one half of a pairing away mid-weld.
#define DOCK_WELD_TIME 0.25f

// The soft weld closes whatever gap remained at capture, but never faster than this, so a
// pair captured at the full 3 m glides for up to three seconds instead of yanking. Same
// figure as the capture limit on purpose: the pull is "the magnet finishing the approach",
// and a magnet that pulls harder than the approach speed it accepts would be a winch.
#define DOCK_APPROACH_SPEED 1.0f

// Everything the capture test needs to know about one port face, in WORLD terms. The caller
// derives these from its bodies once per frame; nothing in here knows how.
typedef struct {
	vec2  pos;   // metres, the attach-node centre of this face
	vec2  vel;   // m/s, the velocity of THAT point (centre + spin term), not the CoM's
	vec2  axis;  // unit vector out of the face — the direction this port captures along
	float reach; // metres of capture reach, straight from data/parts.txt's `dock`
} DockPortPose;

// True when the two faces may dock right now: each axis points at the other, they are
// inside the SHYER port's reach (two ranges would let one oversized port volunteer its
// neighbour's geometry), and the closing speed is under DOCK_CAPTURE_SPEED.
//
// Pure, and symmetric in the obvious way: the answer does not depend on which port is `a`.
bool dockingCanCapture(const DockPortPose *a, const DockPortPose *b);

// 0 when body `a` is the survivor, 1 when `b` is. Heavier wet mass wins; a tie keeps `a`,
// because some rule has to and the first-listed is the one a player reading the HUD thinks
// of as "the" craft. The scene layer feeds mass_now, so fuel travels with the title.
int dockingPickSurvivor(float mass_a, float mass_b);

// Merge `gone_group` into `keep_group`: every gone slot takes the keep id and has its
// offset rewritten from the gone body's frame into the keep body's frame, so the merged
// hull compiles exactly across the gap the two bodies actually closed.
//
// `keep_origin`/`keep_rot` and `gone_origin`/`gone_rot` are the two CRAFT-frame origins and
// angles in world terms — craftBodyOrigin/craftBodyDrawRot at the call site, anything at
// all in a test. `port_keep` is the surviving side's port slot, used to graft the incoming
// section's root onto the port join when the graph does not already join the pair (an
// island's root has no parent at all); pass -1 to demand the existing join.
//
// Returns false and changes NOTHING when the groups are missing, identical, disconnected,
// or no legal graft exists (see the header note on parent-below-index). On success the
// freed id is retired, never reused, and craftGroupConnected(keep_group) is guaranteed —
// checked before committing, rolled back if the graph somehow disagrees.
bool dockingWeld(Craft *c, int keep_group, int gone_group,
                 vec2 keep_origin, float keep_rot,
                 vec2 gone_origin, float gone_rot,
                 int port_keep);

// ---- the docked-link table -------------------------------------------------------------

// One persisted docked pair, by craft SLOT. Slots are the only part identity saves have
// (craftfile writes parts in slot order), so they are the only identity a link can survive
// on. At most DOCK_LINK_MAX pairs: a fleet of eight bodies cannot produce more interesting
// dockings than that, and the cap is what keeps the save line format bounded.
#define DOCK_LINK_MAX 8

// P24, wave 7: dockingLinksToSave/dockingLinksFromSave (docking.c) bound their loops by
// DOCK_LINK_MAX while writing into WorldSave.link[WORLDSAVE_LINK_MAX] (worldsave.h) — two
// independently-defined caps with nothing tying them together, unlike WORLD_BODY_MAX and
// WORLDSAVE_BODY_MAX, which get exactly this assert at world.c. Both happen to be 8 today;
// if DOCK_LINK_MAX is ever raised without raising WORLDSAVE_LINK_MAX to match, the save
// format silently truncates the docked-link table instead of failing to compile.
_Static_assert(DOCK_LINK_MAX <= WORLDSAVE_LINK_MAX,
               "the docked-link cap outgrew the save format - raise WORLDSAVE_LINK_MAX");

typedef struct {
	int a_slot;
	int b_slot;
} DockLink;

// Empty the table. Called when a world is applied over a running one, so a loaded save
// cannot inherit the previous flight's docks.
void dockingLinksClear(void);

// Record a docked pair. False (and unchanged) if the table is full or the pair is already
// in it — duplicates would make every later occupancy test answer twice.
bool dockingLinkAdd(int a_slot, int b_slot);

// Forget pair `i`. The order of the rest is unspecified afterwards, like every parallel
// array swap this codebase does.
void dockingLinkDrop(int i);

int             dockingLinkCount(void);
const DockLink *dockingLinkGet(int i);

// True if THIS pair (either order) is linked — the re-capture lock between two specific
// ports. True if EITHER port is linked to anything — the one-dock-per-port rule.
bool dockingLinksPaired(int a_slot, int b_slot);
bool dockingLinksOccupied(int slot);

// Save/load bridges. `link <a> <b>` lines in world.sav, written once per pair with the
// lower slot first so the text form is canonical and a diff of two saves of the same world
// is quiet.
void dockingLinksToSave(WorldSave *ws);
void dockingLinksFromSave(const WorldSave *ws);
