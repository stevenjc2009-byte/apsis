// APSIS — the mission log and per-body achievements. Phase 8.5.
//
// PLAN.md gives this one line: "Mission log / achievements per body." It is two halves of
// the same object and they are deliberately not separated, because separating them is how
// they drift: the log would say the craft landed on the Moon and the achievement table
// would not, and there would be no way to tell which was right.
//
// WHAT AN ACHIEVEMENT IS HERE
//
// A flag that can be earned ONCE, at one body, and never lost. `missionEarn` returns true
// only the first time, and that return IS the log trigger — there is no second decision
// about whether an event is worth recording, so the log cannot disagree with the table.
// Landing on the Moon twice is one achievement and one log line; that is the difference
// between an achievement and a counter, and world.c already has counters (`s_touchdowns`,
// `s_burnups`) for the things that are counters.
//
// The four flags are the four things the game can already observe without new machinery:
// which body is the primary (8.2's hand-off), whether the craft is on rails about it with
// a periapsis clear of the ground (6.1's capture), and whether it is parked on the surface
// (8.3's touchdown). Nothing here computes anything the simulation does not already know;
// it only remembers.
//
// A FLYBY IS DERIVED, NOT STORED
//
// `MISSION_ARRIVED | MISSION_LEFT` without an orbit and without a landing IS a flyby, so
// storing a fifth flag for it would be storing a fact that is already in the other four
// and could contradict them.
//
// WHY THE STRUCT IS PLAIN OLD DATA
//
// Phase 8.6 is the persistent world save, and this is the part of the world that most
// obviously has to survive a power cycle. No pointers, no doubles that are really indices,
// fixed-size arrays, and body indices taken from bodies.h's APPEND-ONLY enum — that
// enum's comment already names the mission log as one of the two reasons it may never be
// reordered.

#pragma once

#include <stdbool.h>

#include "sim/bodies.h"

// The achievements, in the order they are normally earned. Powers of two because a body's
// whole record is one byte, which is what makes the table cheap to save and cheap to
// compare.
typedef enum {
	MISSION_ARRIVED = 1 << 0,   // this body became the craft's primary
	MISSION_ORBIT   = 1 << 1,   // captured on rails about it, periapsis clear of the ground
	MISSION_LANDED  = 1 << 2,   // parked on its surface
	MISSION_LEFT    = 1 << 3    // left its sphere of influence, having arrived first
} MissionFlag;

// How many distinct flags exist. Used for the "n of m" readouts and for the width of the
// flag string; kept beside the enum so the two cannot drift apart.
#define MISSION_FLAG_COUNT 4

// Every flag ORed together — the perfect score at one body.
#define MISSION_ALL (MISSION_ARRIVED | MISSION_ORBIT | MISSION_LANDED | MISSION_LEFT)

// P8. HOW A CRAFT DIED. Ring-only tags written into MissionEntry.flag by
// `missionLogDeath`, kept numerically ABOVE the achievement bit-space (MISSION_ALL is
// 0x0F) so one range test in the world save parser can tell a death line from an
// achievement line. The values themselves are sim/celestial_rules.h's CelestDeath —
// that file owns both the rules and the words; mission.c only remembers the byte.
//
// A death is deliberately NOT an achievement: achievements are earned once and never
// lost, while deaths are repeatable events — a player can fly into the Sun twice — so
// they go into the RING only and never touch `earned[]`. That is also why they score
// nothing and print no letter in missionFlagString.
typedef enum {
	MISSION_DEATH_NONE  = 0,
	MISSION_DEATH_SOLAR = 0x10,   // celestial_rules.h: inside a star's kill radius
	MISSION_DEATH_CRUSH = 0x11    // celestial_rules.h: below a gas giant's crush depth
} MissionDeath;

// One line of the log: WHEN, WHERE, WHAT. Exactly one flag per entry, because the entry is
// written by `missionEarn`, which takes one flag.
//
// `t` is the simulation clock, not wall time — a mission log timed by how long the player
// had the console switched on would be meaningless the moment time warp is used.
typedef struct {
	double        t;      // sim seconds when it was earned
	unsigned char body;   // BODY_* index
	unsigned char flag;   // a single MissionFlag, or one MissionDeath tag above
} MissionEntry;

// How many log lines are kept. A ring, so a long session cannot grow this struct or push
// the save file past what the SD write budget in 7.4 measured. Sixteen is four bodies'
// worth of a perfect score, which is more than the eight-body table can produce in one
// flight, so in practice nothing is ever dropped — but the ring means an unusual session
// degrades by forgetting its oldest line instead of by corrupting anything.
#define MISSION_LOG_MAX 16

typedef struct {
	// The achievement table: one byte per body, ORed MissionFlags. This is the record;
	// the ring below is only a human-readable view of how it got that way.
	unsigned char earned[BODIES_COUNT];

	MissionEntry entry[MISSION_LOG_MAX];
	int          head;    // where the next entry goes
	int          total;   // entries EVER written, which may exceed MISSION_LOG_MAX
} MissionLog;

// Clears everything. A zeroed MissionLog is a valid empty one, so this is what a new game
// and a failed load both produce.
void missionInit(MissionLog *m);

// Earns `flag` at `body` at sim time `t`. Returns true only if it was NOT already earned —
// that return is the caller's "this is worth telling the player about", and it is why the
// caller may drive this every frame without filtering first.
//
// Out-of-range bodies and non-single flags are rejected and return false, because the two
// call sites that pass a body index get it from an SOI hand-off, which is exactly the kind
// of place a -1 arrives from.
bool missionEarn(MissionLog *m, int body, MissionFlag flag, double t);

// P8. Records a DEATH at `body` at sim time `t`, `how` being one MissionDeath tag. Unlike
// an achievement there is no once-only rule — every death is a line, because two deaths are
// two things that happened — so this returns true whenever the ring accepted the entry,
// and false only for a null log, an out-of-range body, or a value that is not exactly one
// death tag. The same three rejections missionEarn makes, for the same reason: the call
// sites get their indices from the simulation, which is where a -1 comes from.
bool missionLogDeath(MissionLog *m, int body, MissionDeath how, double t);

// Has `body` earned `flag`?
bool missionHas(const MissionLog *m, int body, MissionFlag flag);

// A flyby: arrived and left, without ever orbiting or landing. Derived, see the header
// comment.
bool missionFlyby(const MissionLog *m, int body);

// How many flags `body` has earned, 0..MISSION_FLAG_COUNT.
int missionBodyScore(const MissionLog *m, int body);

// How many flags have been earned across every body — the one number the HUD has room for.
int missionScore(const MissionLog *m);

// How many bodies have earned at least one flag.
int missionBodiesVisited(const MissionLog *m);

// The `back`-th most recent entry, 0 being the newest, or NULL if there is no such entry.
// Reading backwards rather than forwards because the only thing anyone wants from a ring
// is its end.
const MissionEntry *missionRecent(const MissionLog *m, int back);

// One character per flag, for the HUD: 'A', 'O', 'L', 'D'. Returns '?' for anything that
// is not exactly one flag. ('D' for departed — 'L' was already taken by landed, and a
// player reading four letters needs them distinct more than they need them mnemonic.)
char missionFlagChar(MissionFlag flag);

// `body`'s record as MISSION_FLAG_COUNT characters plus a terminator: the flag's letter if
// earned, '-' if not, always in the same order, so the field can be read at a glance
// without a legend. Writes "----" for an out-of-range body rather than refusing, because
// the caller is a printf and has nothing useful to do with a failure.
void missionFlagString(const MissionLog *m, int body, char out[MISSION_FLAG_COUNT + 1]);
