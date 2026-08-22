// APSIS — the part definition format (Phase 4.1).
//
// A part is DATA, not code. Every tank, engine, nose cone and decoupler in the game is
// a record in one text file, parsed once at load into a fixed table. Nothing about a
// part is compiled in — adding one is an edit to `data/parts.txt`, not to a source file.
//
// WHY A TEXT FORMAT AND NOT A C TABLE
// -----------------------------------
// A `static const Part parts[] = {...}` would be smaller, faster to load and impossible
// to get wrong at runtime. It was rejected for one reason: Phase 7 is a build editor,
// and Phase 11 ships the game to other people. A part list that only a recompile can
// change makes both of those a different project. Doing it now, while there are two
// parts, costs an afternoon; doing it at Phase 7, with forty, costs a rewrite.
//
// The format is deliberately dull — line-based, `key value...`, `#` to end of line,
// blank lines ignored, no nesting beyond `part`/`end`, no quoting rules, no escapes.
// It exists to be read by a human and parsed by 300 lines of C, not to be general.
//
// WHERE THE BYTES COME FROM
// -------------------------
// `partTableParse` takes a BUFFER, never a path or a FILE. On the 3DS the shipping file
// is `data/parts.txt`, which devkitARM's bin2s embeds into the binary as `parts_txt` /
// `parts_txt_size` (the console Makefile already sets `DATA := data`), so there is no
// romfs mount and no file I/O on the load path. On the host, `tests/test_part.c` reads
// the same file off disk with fread and feeds it to the same function.
//
// That is the whole point of the buffer interface: the shipping data is parsed by the
// shipping parser in the host suite. A format whose only validation happens on a
// handheld is a format that gets its errors discovered on a handheld.
//
// UNITS ARE SI, EVERYWHERE, WITH NO CONVERSION ANYWHERE
// ------------------------------------------------------
// Kilograms, newtons, metres, seconds. Tonnes and kilonewtons read better in a data
// file and were rejected anyway: a conversion factor is a place for a factor to be
// wrong, and Box2D is SI already. `thrust 120000` is uglier than `thrust 120` and it
// is the number that reaches the solver untouched.
//
// The one exception is specific impulse, which is in SECONDS because that is what every
// engine is quoted in and converting it in the data file would make the numbers
// unrecognisable. It is converted at the point of use: mdot = thrust / (isp * G0).
//
// THE SPRITE IS NAMED, NOT MEASURED
// ---------------------------------
// A part says `sprite tank_small`, never an atlas rectangle in texels. 4.2 generates
// the atlas and its UV manifest from one script specifically so that the two cannot
// disagree; putting texel coordinates in this file would put a second, hand-maintained
// copy of the same truth right next to it. The name is resolved against the generated
// manifest at load — a name that does not exist is a load error, which is exactly the
// error a stale hand-typed rectangle would NOT have produced.
//
// WHAT IS NOT IN HERE, ON PURPOSE
// -------------------------------
// No `kind` field. Whether a part is an engine or a tank is a consequence of what it
// has: thrust above zero makes it an engine, fuel above zero makes it a tank, and a
// part can be both. A `kind` enum would be a second source of truth for something the
// numbers already say, and the first time it disagreed with them would be a bug.

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "sim/vec2.h"

// Identifier and label lengths. Short on purpose: these live in a fixed table that
// sits in .bss for the whole run, and the bottom screen is 40 columns wide.
#define PART_ID_MAX    24
#define PART_LABEL_MAX 24

// EIGHT hull vertices, because that is Box2D 2.4.1's `b2_maxPolygonVertices`. Not a
// number picked for RAM: a hull with nine vertices is not a tight part, it is a part
// that will be silently truncated by b2PolygonShape::Set the moment 4.3 hands it over.
// Rejecting it here, at load, with a line number, is the difference between a data
// error and a mystery collision bug.
#define PART_HULL_MAX 8

// Attach nodes. Four covers top/bottom/left/right on everything Phase 4 and 5 need;
// eight leaves room for a multi-mount structural plate without another format change.
#define PART_NODE_MAX 8

// 5.5. How many nozzles one RCS block has. Fixed, not data — see `rcs_force` below for
// why. Four, along the part's local +X, -X, +Y and -Y in that order.
#define PART_RCS_NOZZLES 4

// The table itself. 32 parts is far more than Phases 4-6 will define and the whole
// table is ~14 KB of .bss, which is nothing against 64 MB.
#define PART_TABLE_MAX 32

typedef struct {
	char name[PART_ID_MAX];
	vec2 pos;                 // part-local metres, origin at the part's centre
} PartNode;

typedef struct {
	char id[PART_ID_MAX];       // unique key, referenced by saves and by the editor
	char label[PART_LABEL_MAX]; // what a player sees
	char sprite[PART_ID_MAX];   // name in the 4.2 atlas manifest, NOT a texel rect
	char category[PART_ID_MAX]; // which browser rail entry the editor files it under:
	                            // "tanks", "engines", "utility", ... Default "utility".

	float width, height;   // metres. Drawing size, and the drag cross-section (4.5).
	float dry_mass;        // kg, empty
	float fuel_mass;       // kg of propellant when full; 0 for a part that holds none
	float thrust_vac;      // N in vacuum; 0 for a part that is not an engine
	float isp_sl, isp_vac; // s, at sea level and in vacuum
	float cd;              // drag coefficient, dimensionless

	// 5.2. Newton-seconds of separation impulse, and 0 for a part that does not
	// separate. This IS the decoupler flag — see partIsDecoupler below and the note on
	// `kind` at the top of this file. A decoupler with no impulse would be a join that
	// cuts and then leaves two stages sitting inside each other, so the number a
	// decoupler cannot do without is the number that identifies it.
	float sep_impulse;

	// 5.3. STRUCTURAL FAILURE — the AXIAL FORCE IN NEWTONS the join at this part's `parent`
	// node carries before it lets go.
	//
	// It belongs to the part that HANGS from the join, not to the one it hangs off, because
	// there is exactly one such join per part and none for a root. A strength stored on the
	// host part would need one figure per attach node and would then have to be looked up
	// through the node name at break time.
	//
	// ONE LIMIT AND NOT TWO. There is no separate "impact tolerance": a collision IS what
	// produces the joint stress, because sim/damage.h measures the stress from the body's
	// ACTUAL acceleration over the last physics step, and nothing accelerates a rocket like
	// hitting the ground. A second number for impacts would be a second source of truth for
	// the same event, and the first time the two disagreed would be a craft that survived a
	// crash its joins should not have.
	//
	// ZERO MEANS INDESTRUCTIBLE, and it is the default, so a part that says nothing behaves
	// exactly as it did before 5.3 existed — a built-in finite default would silently change
	// every craft already flying the moment this field appeared.
	float joint_strength;

	// 5.5. How far this engine's nozzle can swing, in RADIANS, either side of its mounting.
	// Zero — the default — is a fixed engine, which is what every engine written before 5.5
	// was. The data file states it in DEGREES because that is how an engine's gimbal range is
	// quoted everywhere in the world; the conversion happens once, at parse time, so nothing
	// downstream ever has to remember which unit it is holding.
	//
	// Meaningless without thrust, and rejected as such: a gimbal range on a fuel tank is a
	// typo, not a feature.
	float gimbal_range;

	// 5.5. NEWTONS PER NOZZLE for an RCS block, and 0 for a part that is not one. This IS
	// the RCS flag — same rule as `separate` and `thrust`; see the note on `kind` above.
	//
	// THE NOZZLE LAYOUT IS A CONVENTION, NOT DATA. An RCS block has exactly
	// PART_RCS_NOZZLES nozzles, at the part's own centre, firing along its local +X, -X, +Y
	// and -Y. Every RCS block ever made for a game like this is a four-way block, so the
	// alternative — four `nozzle` lines per part — would be four chances to typo a layout
	// that is the same every time. A part that needs a different arrangement is a different
	// feature and can add the keyword then.
	//
	// The nozzles sit at the part's CENTRE rather than spread across its face. At 8 texels a
	// metre the difference is under a texel, and putting them at the centre means the moment
	// arm is the part's own offset from the centre of mass — one number, already known,
	// already correct after a stage separates and the centre of mass moves.
	float rcs_force;

	// 6. FULL CANOPY AREA in m^2 for a parachute, and 0 for a part that is not one. This IS
	// the chute flag — same rule as `separate`, `rcs` and everything else here; see the note
	// on `kind` at the top of this file. One number, not two: the DEPLOYED phase flies at
	// MECH_CHUTE_DROGUE_FRACTION of it and FULL at all of it, so the drogue/canopy ladder is
	// fixed physics (sim/mechanics.h) rather than per-part data that could disagree.
	float chute_area;

	// 6. Metres of strut BELOW this part's own hull bottom when deployed, and 0 for a part
	// that is not a leg. Also its flag, same rule. The reach is measured from the LEG part,
	// wherever the builder mounts it, because that is the only geometry the part itself can
	// promise; sim/mechanics.h holds the spring-damper that turns the reach into force.
	float leg_reach;

	// P7. METRES of magnetic capture reach around each face of a docking port, and 0 for
	// a part that is not one. This IS the docking-port flag - same rule as `separate`,
	// `rcs` and every other number here. The closing-speed limit and the weld timing are
	// NOT per-part data: they live in sim/docking.h as named constants, because they are
	// rules about how any two bodies join and not about this port's hardware, and the
	// first place two copies of "1.0 m/s" could disagree would be a capture that one
	// module allows and the other refuses.
	float dock_range;

	// Collision polygon, part-local metres, COUNTER-CLOCKWISE and CONVEX. Both are
	// checked at parse time rather than trusted — see the note on PART_HULL_MAX.
	vec2 hull[PART_HULL_MAX];
	int  hull_count;

	PartNode node[PART_NODE_MAX];
	int      node_count;

	// Index into node[] where thrust is applied and where 4.6 hangs the plume, or -1.
	// Thrust points along the part's local -Y, i.e. out of the bottom of the sprite.
	int engine_node;
} Part;

typedef struct {
	Part part[PART_TABLE_MAX];
	int  count;
} PartTable;

// Where a parse gave up, and why. A line number and a sentence, because the alternative
// is `return false` and a player-facing "could not load parts".
typedef struct {
	int  line;        // 1-based; 0 if the failure has no line (e.g. a null buffer)
	char msg[96];
} PartParseError;

// Parses `text` (need not be NUL-terminated; `len` is authoritative) into `table`.
// Returns false and fills `err` on the FIRST problem, leaving the table's contents
// undefined — this is a load-time format, so there is no partial success worth having.
// `err` may be NULL.
bool partTableParse(PartTable *table, const char *text, size_t len, PartParseError *err);

// NULL if there is no part with that id. Linear scan: the table is at most 32 entries
// and this is called at assembly time, not per frame.
const Part *partFind(const PartTable *table, const char *id);

// -1 if the part has no node by that name.
int partNodeIndex(const Part *p, const char *name);

// Convenience predicates, derived rather than stored — see the header note.
static inline bool partIsEngine(const Part *p) { return p->thrust_vac > 0.0f; }
static inline bool partIsTank(const Part *p)   { return p->fuel_mass  > 0.0f; }

// 5.2. A part that can cut the join above it. Derived from the impulse for the same
// reason engine and tank are derived from thrust and fuel: one source of truth. A part
// can be a decoupler AND a tank AND an engine as far as this file is concerned, and
// sim/staging.h does not care which it also is.
static inline bool partIsDecoupler(const Part *p) { return p->sep_impulse > 0.0f; }

// 5.3. Whether this part's join can fail at all. Same rule as everything else in this file:
// derived from the number, never stored beside it. Zero is indestructible, so this is false
// for every part written before 5.3 existed.
static inline bool partCanBreak(const Part *p) { return p->joint_strength > 0.0f; }

// 5.5. Whether this engine can steer, and whether this part is an RCS block. Both derived
// from their number, like everything else here. `partCanGimbal` is false for every engine
// written before 5.5, so an old craft flies exactly as it did.
static inline bool partCanGimbal(const Part *p) { return p->gimbal_range > 0.0f; }
static inline bool partIsRcs(const Part *p)     { return p->rcs_force    > 0.0f; }

// 6. Whether this part is a parachute or a landing leg, derived from their numbers like
// every other predicate in this file. A part can be both, as far as this file is concerned;
// nothing today would want to be, but staging did not care either and that aged well.
static inline bool partIsChute(const Part *p) { return p->chute_area > 0.0f; }
static inline bool partIsLeg(const Part *p)   { return p->leg_reach  > 0.0f; }

// P7. Whether this part can capture another craft, derived from the range like every other
// flag here. Deliberately NOT also a decoupler — a port in the staging queue would fire
// ahead of the real separator beneath it and eject itself first (see data/parts.txt);
// undock belongs to the decoupler chain the pair was built with.
static inline bool partIsDockingPort(const Part *p) { return p->dock_range > 0.0f; }

// Fully-fuelled mass, kg. The number the solver wants; kept here so no caller has to
// remember that `mass` in the data file is the DRY mass.
static inline float partWetMass(const Part *p) { return p->dry_mass + p->fuel_mass; }
