// APSIS — the solar system, as data. Phase 8.1.
//
// PLAN.md 8.1: *"Body data: Sun, Mercury, Venus, Earth + Moon, Mars + Phobos + Deimos, at
// 1:20 scale, each with terrain formula, atmosphere, gravity, SOI."* PLAN.md:19-20 settled
// the scope: *"1:20 scale, inner system + moons. No Jupiter at launch. No 1:1 scale at
// launch."*
//
// P5 REVERSES THE FIRST HALF OF THAT. steve asked for Jupiter AND Saturn, so the launch
// scope of "inner system + moons" no longer holds and the table below runs to ten rows.
// Nothing else in the decision moves: the scale is still 1:20, there is still no 1:1
// option, and the outer moons — Io, Europa, Titan — are still absent, because a giant is
// a destination and a moon system is a phase of its own. The two new rows are the first
// gas-classed bodies in the game; sim/celestial_rules.h has owned the rules they turn on
// since P8 and does not change. Saturn has no rings, deliberately: rings are art, not
// data, and a ring-less Saturn is a correct Saturn as far as this file is concerned.
//
// A TABLE IN C, NOT A FILE ON THE SD CARD
// ---------------------------------------
// `data/parts.txt` is parsed at runtime because parts are content the editor manipulates and
// a player may one day add to. Bodies are not that. There is no body editor, nothing places
// a planet, and a malformed line in a bodies file would be a boot failure on a console with
// nowhere to print the error. So the system is a `static const` table, which costs no parser,
// no error path, and no .bss — it lives in .rodata and is checked by the compiler.
//
// **Rejected alternative: `data/bodies.txt` plus a parser**, mirroring parts.txt for
// consistency. Rejected because the consistency is superficial — the two have opposite
// lifetimes. Parts are edited; bodies are the game. The parser would also have to be
// host-tested, device-tested, and given a failure mode, all to load ten rows that never
// change. If modding ever becomes a goal, `bodiesBuild` is the seam to replace, and the
// `BodyDef` struct is already the shape a parser would fill.
//
// THE SCALE RULE, AND WHERE IT STOPS
// ----------------------------------
// **Lengths divide by 20. Surface gravity does NOT.** Every radius and every orbital
// distance below is written as its real value in kilometres and divided by `APSIS_SCALE` at
// compile time, so the source shows the physics and the game gets the scale. Surface gravity
// is kept real, because it is what the player feels: a 1:20 Earth you can leave with a
// 0.5 m/s^2 rocket would not be Earth.
//
// The consequence, stated plainly because everything downstream inherits it:
//
//   mu = g * r^2, so mu divides by 400.
//   Orbital period goes as sqrt(a^3 / mu), so it divides by sqrt(20^3 / 400) = sqrt(20).
//   Everything in the sky therefore runs 4.47x faster than reality. Earth's year is
//   81.7 days, and the Moon's month is 6.1 days.
//   Orbital velocity is sqrt(mu/a) and divides by sqrt(20) as well. A circular orbit 60 km
//   up — just clear of Earth's 50 km atmosphere — is 1.62 km/s and comes round every
//   24 minutes, where the real equivalent is 7.8 km/s and 90 minutes.
//   SOI radii, being a * (mu/mu_p)^0.4 and the mu ratio being scale-free, divide by 20 like
//   any other length — so every SOI is the same number of body-radii across as in reality.
//
// That last point is why this scaling was chosen over the alternatives: it preserves every
// ratio the player can see. The system looks like the real one, it is just smaller and
// quicker, which is exactly what Spaceflight Simulator does and why its Earth is flyable in
// a sitting.
//
// **Earth is not a new body.** `scene/world.c` has flown a 318,550 m planet at 9.81 m/s^2
// since 3.1, and 318,550 is 6,371,000 / 20 exactly. The scale rule was read OFF the existing
// world rather than invented for Phase 8, and Earth's row below reproduces its radius, its
// gravity, its terrain seed and its atmosphere bit for bit. Nothing about the home planet
// changes when the other nine arrive.
//
// TERRAIN NEEDS NO NEW API
// -----------------------
// `terrainInit(t, radius, seed)` already derives amplitude from the radius (`radius * 0.006`)
// and every other feature — plains, crater count, crater widths, octaves — from the seed. So
// "each with terrain formula" is satisfied by one seed per body: a smaller world gets
// proportionally smaller mountains for free, and a different seed gets a different face.
// Adding a per-body roughness knob would be inventing a requirement PLAN.md does not state.
//
// WHAT IS NOT HERE
// ---------------
// Axial tilt, rotation, inclination, and the third dimension. The sim is 2D and on rails;
// every orbit below is coplanar, which is the same approximation Spaceflight Simulator makes.
// The inclinations being thrown away are all under 7 degrees in the inner system, and the
// two giants P5 adds are flatter still — Jupiter 1.30 degrees, Saturn 2.49 — so the
// projection is close as well as convenient.

#pragma once

#include <stdbool.h>

#include "sim/atmosphere.h"
#include "sim/soi.h"
#include "sim/terrain.h"

// The one scale constant. Divides LENGTHS only — see the header note.
#define APSIS_SCALE 20.0

// Real kilometres in, scaled game metres out. Written this way so a reader can check the
// table against an almanac without doing arithmetic.
#define APSIS_KM(km) ((km) * 1000.0 / APSIS_SCALE)

// Table indices. Fixed, and used by save files and the mission log, so they are append-only:
// a new body goes on the END even if it belongs in the middle of the system.
enum {
	BODY_SUN = 0,
	BODY_MERCURY,
	BODY_VENUS,
	BODY_EARTH,
	BODY_MOON,
	BODY_MARS,
	BODY_PHOBOS,
	BODY_DEIMOS,
	// P5. The two giants, appended rather than slotted in after Mars, which is what the
	// append-only rule above is for: BODY_JUPITER is 8 and BODY_SATURN is 9 forever, so a
	// save file written before they existed still names the same eight worlds it named
	// then. The table is no longer in order out from the Sun and that is the correct
	// trade — an index is a name, and renaming Phobos to Jupiter to keep the table tidy
	// would move every player's mission log one body sideways.
	BODY_JUPITER,
	BODY_SATURN,
	BODIES_COUNT
};

// One row of the system. Everything a body is, before it becomes a `Body` in a `System`.
typedef struct {
	const char *name;
	int         parent;      // index into this table; -1 for the root

	double radius;           // metres, already scaled
	double surface_g;        // m/s^2 at the surface, REAL — not scaled
	unsigned seed;           // terrain seed; see terrainInit

	// Orbit about `parent`. All zero for the root.
	double a;                // semi-major axis, metres, already scaled
	double e;                // eccentricity
	double argp;             // argument of periapsis, radians from +x
	double m0;               // mean anomaly at t = 0, radians

	// Atmosphere. `atmo_height` of 0 means the body has none, and `bodyHasAtmosphere`
	// is the way to ask.
	double atmo_height;        // top of atmosphere, metres above the surface
	double atmo_scale_height;  // density e-folding height, metres
	double atmo_rho0;          // density AT the surface, kg/m^3 — real, not scaled
	unsigned char atmo_colour[3];

	// P8 CELESTIAL CLASS. The two ways a world kills that are not its surface, from
	// sim/celestial_rules.h, which owns the WHY and the verdicts; this is only where
	// the numbers live. Both class flags default to false — zero-initialised rows are
	// solid, harmless worlds, exactly what every row before P8 was.
	//
	//   `star` — a star. Kills by radiation inside `kill_radius`, shields regardless;
	//   the heat model does not apply because near a star there is no air to drag
	//   against and its power balance is not the thing doing the killing.
	//
	//   `gas` — no solid surface. A craft descending through `cloud_top` (an ALTITUDE
	//   above the reference surface, atmo_height's convention) is inside an atmosphere
	//   that never ends; below `kill_radius` (a RADIUS from the centre, like the
	//   star's) it is destroyed by pressure. A gas row must declare an atmosphere
	//   reaching at least to cloud_top so the heavy drag of the pass-through comes
	//   from craftbody.c's existing drag path rather than a second force rule.
	//
	// `kill_radius` is measured FROM THE CENTRE for both classes on purpose: "altitude"
	// needs a surface, and these are the two classes whose surface is the wrong
	// reference — a star's is lethal long before you reach it and a giant's is a
	// fiction anyway. One field, one meaning, stated once.
	bool   star;
	bool   gas;
	double cloud_top;      // gas only: metres above the surface where the clouds begin
	double kill_radius;    // star & gas: metres from the CENTRE inside which the body kills
} BodyDef;

// The table. `BODIES_COUNT` rows, indexed by the enum above.
const BodyDef *bodiesTable(void);

// One row, or NULL if `index` is out of range.
const BodyDef *bodiesGet(int index);

// mu = g * r^2. Derived rather than stored so it can never disagree with the two numbers
// it comes from.
double bodyMu(const BodyDef *b);

// True when the body has air worth simulating.
bool bodyHasAtmosphere(const BodyDef *b);

// Fills an `Atmosphere` from the row. Safe to call on an airless body — it produces a
// zero-height atmosphere, whose density is 0 everywhere.
void bodyInitAtmosphere(const BodyDef *b, Atmosphere *out);

// Fills a `Terrain` from the row: radius and seed, which is all terrainInit takes.
void bodyInitTerrain(const BodyDef *b, Terrain *out);

// Builds the whole system into `s`, in table order, with every body placed at its mean
// anomaly for time `t`. Returns the number of bodies added, or -1 if `s` cannot hold them.
//
// Table order is also a valid construction order — every body's parent has a lower index
// than it does — so this is one pass with no sorting and no second fixup.
int bodiesBuild(System *s, double t);
