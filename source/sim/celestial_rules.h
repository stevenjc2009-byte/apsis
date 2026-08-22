// APSIS — the celestial rules. Phase P8 of the master-spec gap plan.
//
// Three ways a world can kill a craft that are NOT its surface, decided here as pure
// functions over a BodyDef row and a distance, so the whole file is host-testable and
// scene/world.c only ever executes the verdicts:
//
//   THE SUN KILL. A star-classed body destroys anything inside its `kill_radius` — not
//   by heating (sim/heating.h's model is an atmospheric drag-power balance, and near
//   the Sun there is no air to drag against), but by direct radiation damage. The rule
//   is deliberately independent of the heat state: heat shields are an answer to
//   reentry, and no shield answers flying into a star. The destruction itself rides
//   5.3's break machinery through the SAME one-flag handshake a HEAT_BURNUP uses —
//   this file refuses to own a second destruction path, for heating.h's reason: two
//   systems deciding independently when a craft is destroyed is how the two answers
//   eventually disagree.
//
//   THE GAS GIANT PASS-THROUGH. A gas-classed body has no solid surface. A craft that
//   descends through its cloud tops is not landing and cannot crash; it takes the
//   heavy drag of the row's own atmosphere (a gas row declares atmo_height reaching at
//   least to `cloud_top`, so craftbody.c's existing drag applies with no new force
//   plumbing), and below `kill_radius` it is destroyed by pressure outright —
//   "CRUSHED IN THE ATMOSPHERE". Solid bodies keep every behaviour they had: for them
//   both fields are zero and every function here answers no.
//
// THE KILL RADIUS IS MEASURED FROM THE CENTRE, on purpose, in both cases. "Altitude"
// needs a surface to measure from, and these are exactly the two body classes where
// the surface is the wrong reference — a star's is lethal long before you reach it,
// and a giant's is a fiction anyway. One field, one meaning, stated once.
//
// THE ~2 SECOND BUDGET, AND WHERE IT COMES FROM
// ---------------------------------------------
// The spec number is "destroyed within about two seconds regardless of shields". The
// mechanism that delivers it is the break cascade: while the rule holds, the caller
// re-raises the burn flag every frame, and breakJoints sheds ONE join per body per
// frame — the cadence 5.3 already caps CRAFTBODY_BREAK_MAX at. A craft therefore comes
// apart at sixty joins a second, which puts any craft buildable today (eleven parts in
// data/parts.txt) under half a second, and the worst case the format can even express
// — CRAFT_PART_MAX = 160 slots — at 160 frames = 2.67 s, just over the budget. The
// "~" is doing honest work there; tightening it would mean raising 5.3's cap, which is
// a physics-fidelity decision owned by that phase, not by a celestial rule.

#pragma once

#include <stdbool.h>

#include "sim/bodies.h"

// How a craft dies out here. The values are RING TAGS, not achievement flags: they are
// written into MissionEntry.flag by missionLogDeath and must never collide with the
// single-bit MISSION_* space (MISSION_ALL = 0x0F), so the world save parser can tell
// the two apart with one range test. 0x10 upward keeps that true even if mission.h
// grows more achievements later.
typedef enum {
	CELEST_DEATH_NONE  = 0,
	CELEST_DEATH_SOLAR = 0x10,   // inside a star's kill_radius: "SOLAR HEAT"
	CELEST_DEATH_CRUSH = 0x11    // below a gas giant's kill_radius: "CRUSHED IN THE ATMOSPHERE"
} CelestDeath;

// Highest legal ring tag. Lives beside the enum so the parser and this header cannot
// drift apart about what a death entry may contain.
#define CELEST_DEATH_MAX CELEST_DEATH_CRUSH

// The spec budget, in seconds, that the break cascade delivers against: one join per
// frame is 60 joins a second, so a craft of N parts dies in N/60 s and the budget holds
// for everything buildable today with room to spare. Pinned here rather than left as a
// comment so a test can do the arithmetic against the same number the header argues from.
#define CELEST_KILL_MAX_S 2.0f

// Which lethal rule, if any, holds for a craft at distance `r` from BODY `b`'s centre,
// in metres. A solid, harmless body — every row that does not set star or gas —
// answers NONE at every radius, including r = 0: what happens to a craft inside a
// solid planet is the terrain collision's business, and was before this file existed.
CelestDeath celestialRule(const BodyDef *b, double r);

// True while a craft is inside a gas body's cloud tops — the heavy-drag band between
// `cloud_top` (an altitude above the surface, atmo_height's convention) and
// `kill_radius`. This is a ZONE, not a verdict: nothing dies here, a craft simply
// falls through an atmosphere that never ends. False for every solid body, and false
// below kill_radius too — past crush depth the death rule outranks the drag zone they
// both live in.
bool celestialInGasCloud(const BodyDef *b, double r);

// The mission-log death reason for a verdict, or "?" for anything that is not one.
// Lives here rather than in sim/mission.c because the words are the RULES' words —
// the log only remembers the byte.
const char *celestialDeathText(CelestDeath d);
