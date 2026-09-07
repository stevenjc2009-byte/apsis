// APSIS — the world on disk. Phase 8.6.
//
// PLAN.md 8.6 is one line, *"Persistent world save"*, and 7.4 already told us what it is NOT:
// sim/craftfile.h saves what the rocket IS and says so explicitly — *"No fuel state, no
// position, no velocity. A `Craft` is what the rocket IS, not what it is doing. Saving a
// flight in progress is a different feature and is not in Phase 7."* This is that feature.
//
// Same split as 7.4, for the same reason. This file is the FORMAT — a plain struct in, text
// out, text in, the same struct out — and nothing here opens a file. The SD card is
// scene/worldstore.c's, so every way a save can be malformed is tested on the PC, where a
// mangled round trip is a printed diff rather than a craft that loads in the wrong orbit.
//
// WHY A SNAPSHOT STRUCT AND NOT A PILE OF ARGUMENTS
//
// The world state lives in about twenty file-scope statics in scene/world.c, and world.c is
// device-only — `Makefile.host` globs `source/sim/*.c` and nothing else, deliberately, so a
// module that reached into the scene could not be tested at all. `WorldSave` is the seam:
// world.c fills one, hands it here, and reads one back. That is what puts the whole format
// under the host suite while leaving the scene where it is.
//
// It is also the thing that makes "what is world state" a decision somebody wrote down. The
// list below is that decision.
//
// WHAT IS SAVED, AND WHY EACH IS NOT DERIVABLE
//
//   sim_time      Conics are evaluated AT a time. Reload at t=0 and every craft on rails
//                 teleports to where it was at the epoch.
//   primary       Which body the flight frame is about. Every position below is measured
//                 from it, so restoring the wrong one restores a different universe.
//   body[]        The craft bodies: the flown stage and everything shed and still falling.
//   active        Which of them the player is flying. 6.6 lets this move, so it is a
//                 choice the player made, not always index 0.
//   age[]/seq     5.4's debris eviction picks the OLDEST body. Reload with the ages lost
//                 and the budget starts evicting the wrong wreckage.
//   rails[]       On or off, plus the conic. Recomputing it from position and velocity is
//                 NOT the same: railsCapture refuses a radially degenerate state, so a
//                 craft saved on rails could come back off them, stepping in Box2D at
//                 orbital speed.
//   landed[]/fix[] 8.3's third simulation mode. A parked craft's position is authored by
//                 the SurfaceFix, not by Box2D, so losing it drops the craft.
//   heat[]        A craft saved mid-entry is hot. Reloading it cold is a different flight,
//                 and `peak` is a record that never decays.
//   warp_level    Resuming a ten-minute coast at 1x when it was saved at 100,000x is not
//                 restoring the world, it is restoring the position.
//   mission       8.5. The whole point of a persistent world: what the player has done.
//   node          6.5's planned burn. Player input, derivable from nothing.
//   the tallies   Captures, releases, touchdowns, lift-offs, burn-ups, SOI crossings,
//                 despawns, switches, joins lost. Cumulative and never reset — a counter
//                 that resets on load is a counter that lies about the run.
//   the craft     The DESIGN, embedded — see below.
//
// WHY THE CRAFT DESIGN IS EMBEDDED AND NOT REFERENCED
//
// The obvious version writes "the craft is in craft.txt" and stops. It is wrong, and it fails
// silently, which is the worst way for a save to fail: the player flies to the Moon, saves,
// goes back to the editor, moves an engine, and now the world save's part slots index a
// different rocket. Every body's group ids, fuel array and welded hull are stated in terms of
// slots in THAT craft. So the design is written into this file, in exactly the bytes
// craftFileWrite produces, and read back with craftFileParse — one format, not two, and
// 7.4's parser stays the only thing that knows what a part line looks like.
//
// WHAT IS DELIBERATELY NOT SAVED
//
//   The camera. Where the player was looking is not where the craft is. It is rebuilt from
//   the craft on load, exactly as worldInit builds it on a fresh boot.
//
//   `s_arc`, the unwrapped surface distance the star field parallaxes against. Cosmetic: the
//   star tile is wrapped and seeded, so a different offset is a different but equally correct
//   sky. Saving it would be saving a screenful of stars.
//
//   Terrain, atmosphere, the chunk cache, the rails policy, mu. All of them are functions of
//   `primary` alone and all of them are rebuilt by adoptPrimary, which is the single place
//   that knows how — the loader calls it rather than restating it, so the two cannot drift.
//
//   `stage_presses` and the sprite/nozzle slot tables: functions of the craft, recomputed on
//   load from the craft that was just parsed.
//
//   Warp MAX, the trajectory and node conic caches, the LOD tiers, the draw lists. Rebuilt
//   every frame from the state above, without exception.
//
//   No name, no timestamp, no slot list, no autosave. One world, one path — the same call
//   scene/craftstore.h makes for the same reason, and for the same reason: the menu that
//   would make several saves usable is 10.3's.
//
// WHY TEXT, AND WHY %.17g
//
// Text for craftfile.h's reasons, which all still hold. But the numbers here are different in
// kind: a part offset is a centimetre-scale float where `%.6f` is four orders finer than
// anything that depends on it, whereas a world position is a double reaching 7.5e9 m and a
// craft's velocity decides its orbit. `%.6f` on 7.5e9 is 17 characters of which the last six
// are noise, and it would still round-trip a periapsis wrong.
//
// So every double is written `%.17g` and every float `%.9g`. Those are the shortest formats
// that are guaranteed to round-trip IEEE-754 exactly, which turns "the restored world matches
// the saved one" from an approximation into an equality a test can assert with ==. The file
// is uglier to read. It is a save file.

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "sim/craft.h"
#include "sim/craftfile.h"
#include "sim/heating.h"
#include "sim/landing.h"
#include "sim/mission.h"
#include "sim/node.h"
#include "sim/part.h"
#include "sim/rails.h"
#include "sim/wvec2.h"

// The format tag and version, written as the first line and checked on the way back in.
// A version rather than a magic alone, for craftfile.h's reason: the first thing that will
// happen to this format is a field being added to it.
//
// VERSION 2 (P5) — THE FIRST TIME THAT PREDICTION CAME TRUE, and not by a field being added
// here at all. The `mission` line writes one earned[] byte per body, `BODIES_COUNT` of them,
// so appending Jupiter and Saturn to sim/bodies.h widened a line in THIS format without a
// single character of this file changing. A version-1 file carries eight earned values; a
// version-2 build reading one would ask for ten, run off the end of the line and fail with
// "line ended early" — a world on a player's SD card that stops loading because a planet was
// added somewhere else entirely.
//
// So the version is bumped and the parser accepts BOTH. Everything else in a version-1 file
// is already correct under version 2, because sim/bodies.h's enum is append-only: `primary`,
// every `mlog` body index and every earned[] slot in an old save names exactly the body it
// named when it was written, and the two new slots are simply absent and read as zero, which
// is what "no achievement earned at Jupiter" means anyway. The migration is therefore a read
// of a different WIDTH, not a translation — nothing is remapped, and nothing needs to be.
//
// A version-2 file in a version-1 build still fails loudly ("unsupported version 2"), which
// is the direction that must fail: an old build has no Jupiter to put those bytes on.
// VERSION 3 (P24) — a field added HERE at last, which is what version 1's note predicted
// would happen first and what version 2 did not turn out to be. Each body gains a `charge`
// line: stored electrical charge per craft slot, the twin of the `fuel` line beside it.
//
// The parser accepts 1, 2 and 3. A version-1 or version-2 file simply has no `charge` line,
// and a body without one comes back with `charge_count == 0` — which scene/world.c reads as
// "nothing recorded here", leaving craftPowerInit's full batteries in place. That is exactly
// what those builds did, so an old world loads into the behaviour it was saved under rather
// than into an invented number.
//
// A version-3 file in an older build fails loudly ("unsupported version 3"), and a version-2
// build that somehow reached the line itself would fail on "unknown key". Both are the
// direction that must fail.
#define WORLDSAVE_MAGIC   "apsis-world"
#define WORLDSAVE_VERSION 3

// How many earned[] values a version-1 `mission` line carries — BODIES_COUNT as it stood
// before Jupiter and Saturn were appended. Frozen at 8 for ever: it describes a file that
// has already been written, so it must never be re-derived from BODIES_COUNT, which is the
// number that moved.
#define WORLDSAVE_V1_BODIES 8

// The most craft bodies a save can hold.
//
// This is scene/world.c's WORLD_BODY_MAX (the C16 debris budget, 8) stated where a host test
// can see it �?" sim/ cannot include scene/. It is therefore a number in two places, which is
// exactly the shape of bug craftfile.h's CRAFTFILE_MAX_BYTES note is about, so world.c carries
// a _Static_assert that its own cap is not larger than this one. A save format that silently
// cannot hold the bodies the scene can create would only ever fail on the run where the player
// blew their rocket into the most pieces.
#define WORLDSAVE_BODY_MAX 8

// P7. The most docked-port links a save can hold. One link per docked PAIR of ports; the
// figure is DOCK_LINK_MAX's twin for the same reason WORLDSAVE_BODY_MAX is WORLD_BODY_MAX's
// — sim/ cannot see scene/, so the cap is restated where the format lives and world.c
// static-asserts the two agree.
#define WORLDSAVE_LINK_MAX 8

// P7. One docked pair, by craft slot. Slots rather than bodies because a link outlives the
// body layout: after a weld both ports sit in ONE body, and what must survive the save is
// "these two ports are docked to each other", which is a fact about parts. Written with the
// lower slot first (docking.c canonicalises) so the text form has one spelling.
typedef struct {
	int a_slot;
	int b_slot;
} WorldSaveLink;

// One craft body: where it is, what it is doing, and which of the three simulation modes it is
// in (Box2D, 6.1 rails, or 8.3 parked).
//
// Everything here is plain data. The live CraftBody it comes from is not — it holds Box2D
// handles and borrowed pointers to the terrain, the atmosphere and the craft, none of which
// mean anything in the next process. That is why this is a separate struct and not a memcpy.
typedef struct {
	int      group;      // the welded group id this body flies; slots in the craft carry it
	unsigned age;        // 5.4's spawn sequence number — lower is older, and evicted first

	// The centre-of-mass state, which is the pair craftBodyComState reads and
	// craftBodySetState writes. NOT the draw origin: the origin is derived from the COM and
	// the rotation, and saving the derived one would need the craft to recover the other.
	wvec2 com;
	wvec2 vel;
	float rot;           // draw rotation, radians
	float spin;          // angular rate, rad/s
	float throttle;      // 0..1 as the player left it

	RailsState   rails;  // `on` plus the conic it is being evaluated from
	LandingState landed; // parked, and how far into the dwell
	SurfaceFix   fix;    // the polar anchor a parked craft's position comes FROM
	HeatState    heat;   // 8.4: live temperature, peak, and the two latches

	// Propellant, per craft slot, exactly as sim/fuel.h stores it: `count` entries, indexed by
	// slot and authoritative only for this body's group. Written per slot and not as one
	// fraction even though today's drain is proportional within a group — fuel.h names
	// crossfeed and per-tank feed as still to come, and a save that assumed proportional drain
	// would start lying the day that lands, without failing.
	int   fuel_count;
	float fuel[CRAFT_PART_MAX];

	// P24. Stored charge, per craft slot, exactly as sim/electric.h stores it — that header
	// says its charge[] is "shaped exactly like sim/fuel.h, on purpose", and this is that
	// sentence carried into the save format.
	//
	// It was MISSING, and missing it failed silently in the player's favour, which is the
	// worst way for it to fail. craftBodyInit calls craftPowerInit, which fills every slot to
	// charge_max, and applyWorld then restored fuel over the top and nothing else — so a
	// probe the player had deliberately let run flat came back at 100% from any save and
	// reload. Free energy, and it quietly undid a failure state the player had built.
	//
	// A count of its own rather than reusing fuel_count: the two tables are the same SHAPE,
	// not the same thing, and a body can hold tanks and no batteries or batteries and no
	// tanks. A count of zero means this body genuinely records no charge, which is different
	// from the field being absent (a version-2 file) — see WORLDSAVE_VERSION.
	int   charge_count;
	float charge[CRAFT_PART_MAX];
} WorldSaveBody;

// The whole world, minus the craft design, which travels beside it (see the header).
typedef struct {
	double   sim_time;
	int      primary;      // an index into sim/bodies.h's append-only enum
	int      active;       // index into body[]; -1 for none
	int      body_count;
	unsigned body_seq;     // the next age to hand out; always > every age in body[]
	int      warp_level;   // index into sim/warp.h's ladder

	MissionLog    mission;
	ManoeuvreNode node;

	// The cumulative tallies. All of them count events since the world began, not since the
	// last load, which is the only reading under which a saved-and-resumed run is one run.
	int captures, releases;
	int touchdowns, liftoffs;
	int burnups;
	int soi_enters, soi_exits;
	int despawns, switches, breaks_gone;

	// P7. The docked-port pairs. Optional section: a save from before docking existed has
	// no `link` lines and parses with link_count 0, which is the islands precedent for an
	// additive key — old files load unchanged, and a NEW file in an OLD build fails loudly
	// at "unknown key" rather than loading with its docks silently missing.
	int           link_count;
	WorldSaveLink link[WORLDSAVE_LINK_MAX];

	WorldSaveBody body[WORLDSAVE_BODY_MAX];
} WorldSave;

// The biggest a serialised world can be, derived rather than typed, for CRAFTFILE_MAX_BYTES'
// reason: a literal would be the number that stops being true the day WORLD_BODY_MAX or
// CRAFT_PART_MAX moves, and it would stop being true silently.
//
// Per body: five lines of at most ~512 bytes (a `%.17g` double is 24 characters and the widest
// line carries ten of them), plus TWO per-slot lines — fuel and, from version 3, charge — of
// CRAFT_PART_MAX numbers at 16 bytes each, which is the `* 32` below. It was `* 16` when there
// was one such line, and P24 adding the second without moving this number would have left the
// bound short by 2,560 bytes per body: a worst-case craft, 160 tanks and 160 batteries, would
// have had its save refused by `put` rather than overflowing — the safe failure, but a save
// that silently stops working at the biggest rocket the player can build. Plus
// the whole craft file, plus 2 KB for the header, the mission ring and the node — and the
// P7 link lines, at ~24 bytes each against a 32-byte budget so the arithmetic stays honest.
//
// �s� At the current caps this is about 46 KB. It does NOT belong on the stack �?" the 3DS main
// thread gets 32 KB. Callers on the device must hold it in .bss, and scene/worldstore.c does.
#define WORLDSAVE_MAX_BYTES \
	(WORLDSAVE_BODY_MAX * (512 + CRAFT_PART_MAX * 32) + CRAFTFILE_MAX_BYTES + \
	 WORLDSAVE_LINK_MAX * 32 + 2048)

// Where a parse gave up and why. The same shape as CraftFileError and sim/part.h's
// PartParseError, so a caller that already knows how to report one does not have to learn a
// third convention.
typedef struct {
	int  line;        // 1-based; 0 if the failure has no line (e.g. a null argument)
	char msg[96];
} WorldSaveError;

// Serialise `w` and `c` into `out`. Returns the bytes written, NOT counting the terminating
// NUL, or -1 if it did not fit or an argument was null or `w` is internally inconsistent
// (a body count past the cap, an active index that names no body, a primary that is not a
// body index, a fuel count past the part cap).
//
// -1 rather than a short write, for craftFileWrite's reason: a save file that is 90% of a
// world is worse than no save file, because it loads.
//
// The craft is written LAST, as its own `apsis-craft` block, so the world header can be read
// without parsing a hundred and sixty part lines first.
int worldSaveWrite(const WorldSave *w, const Craft *c, char *out, size_t cap);

// Parse `text` into `w` and `c`. `table` is the part table the part ids are looked up in and is
// borrowed exactly as craftFileParse borrows it — it must outlive the craft.
//
// Returns false and fills `err` on a missing or wrong header, an unknown key, a malformed
// number, a body count that does not match the number of body records, an index out of range,
// or a craft block that does not parse.
//
// ON FAILURE `w` IS ZEROED AND `c` IS LEFT EMPTY, never half-filled. A half-loaded world would
// be a world the player never flew, and — unlike a half-loaded craft, which at least looks
// wrong — it would pass every subsequent validity check and simply be in the wrong place.
bool worldSaveParse(WorldSave *w, Craft *c, const PartTable *table,
                    const char *text, size_t len, WorldSaveError *err);

// Zero a snapshot to the state a fresh world starts in: no bodies, at the Sun's index 0, sim
// time 0, every tally at zero. Callers use it to build a save from nothing and the parser uses
// it to guarantee the failure invariant above, so both agree on what "empty" means.
void worldSaveClear(WorldSave *w);
