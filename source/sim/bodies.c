#include "sim/bodies.h"

#include <math.h>
#include <stddef.h>

#include "sim/gravity.h"
#include "sim/orbit.h"

// Degrees in the table, radians everywhere else. Angles are the one quantity an almanac
// gives in degrees and the code wants in radians, and writing 1.3518 where a source says
// 77.46 makes the row uncheckable.
#define DEG(d) ((d) * (3.14159265358979323846 / 180.0))

// ---------------------------------------------------------------------------------------
// THE TABLE
//
// Sources for every number: radii and surface gravity from the NASA planetary fact sheets;
// orbital elements (a, e, longitude of perihelion, mean longitude) at J2000 from the JPL
// approximate-positions tables. `argp` is the longitude of perihelion and `m0` is the mean
// longitude minus it, which is the mean anomaly at J2000 — the standard reduction, and the
// reason the planets start the game where they actually were on 1 January 2000 rather than
// in a line.
//
// The angles are ecliptic longitudes flattened into this game's 2D plane. Inclination is
// discarded (see the header), so "longitude" and "angle from +x" are the same thing here.
//
// ATMOSPHERE HEIGHTS ARE GAMEPLAY NUMBERS, NOT SCALED ONES — and this is the one place the
// 1:20 rule is deliberately not applied. Earth's real scale height is 8.5 km; divided by 20
// that is 425 metres, and a planet whose air ends before a rocket has cleared the launch
// tower is not an atmosphere, it is a rounding error. `scene/world.c` settled Earth at 50 km
// deep with a 10 km scale height back in 3.4 and that is the anchor. Venus and Mars are
// derived from it by their REAL ratios to Earth — Venus's scale height is 1.87x Earth's and
// its atmosphere reaches about 2.5x as high; Mars's scale height is 1.31x Earth's (thin air,
// but low gravity holds it up) and it reaches about 0.8x as high. So the relationships
// between the three are real even though the absolute depths are not.
//
// SURFACE DENSITY, on the other hand, is exactly real: 1.225 for Earth, 65 for Venus, 0.020
// for Mars. That is the number that decides whether an atmosphere kills you or is barely
// there, and it is the only honest way to make Mars feel like Mars — see the note on
// `atmo_rho0` in aero.c.
//
// GAS GIANTS (P5) — the rows now exist, and they are the ones P8 said they would be. `star`,
// `gas`, `cloud_top` and `kill_radius` have been live in sim/celestial_rules.h since P8 with
// nothing in this table to apply to; steve reversed PLAN.md:19-20's "no Jupiter at launch"
// and the two rows below fill them in at exactly the values P8's note had already settled:
//
//   cloud_top   = APSIS_KM(300) of haze above the reference radius. Jupiter's real cloud
//                 decks sit within a few hundred kilometres of the 1-bar level, so 300 real
//                 km is the honest depth and it scales like every other length.
//   kill_radius = the reference radius itself. Reach the "surface" and pressure has you;
//                 there is no surface to land on, which is the whole point of the class.
//   the air     = an atmosphere whose height reaches exactly the cloud tops, so the drag
//                 band and celestialInGasCloud's zone are the same band, with a rho0 in the
//                 tens so the pass-through is heavy without any new force code.
//
// THE ONE PLACE THIS IS NOT REAL DATA is that rho0. Jupiter's density AT the 1-bar level is
// 0.16 kg/m^3 and Saturn's is 0.19 — thinner than Earth's air, which would make a fall into
// a giant a fall through nothing. The band being modelled is not the 1-bar level though: it
// is the whole crushing descent below it, compressed into APSIS_KM(300), and Jupiter's real
// atmosphere passes tens of kg/m^3 a few hundred kilometres down. So the number written is
// the deep-atmosphere density the band stands for, not the 1-bar one, and the RATIO between
// the two rows is kept exactly real — 0.19 / 0.16 = 1.1875, so Saturn's 38 is Jupiter's 32
// times that. Saturn really is the less dense giant at depth and the denser one at 1 bar.
//
// The consequence, stated because it is a gameplay fact and not a bug: a 300-scaled-km band
// on a body whose orbital speed is 9.4 km/s is about a second and a half of drag before the
// crush rule fires. The giant kills by pressure, not by aerobraking, which is what
// celestial_rules.h says it does.
//
// NO RINGS. Saturn's row carries no ring data because a ring is a thing to DRAW and this
// file is a thing to fly; when rings arrive they are a scene/ asset keyed off BODY_SATURN,
// not a column here.
// ---------------------------------------------------------------------------------------

static const BodyDef s_bodies[BODIES_COUNT] = {
	// ---- the root ----------------------------------------------------------------
	[BODY_SUN] = {
		.name = "Sun", .parent = -1,
		// The Sun gets a terrain seed like everything else. Nothing lands on it, but a
		// body with no height field would need a special case in every caller, and a
		// special case that exists to serve one row is more expensive than the row.
		.radius = APSIS_KM(695700.0), .surface_g = 274.0, .seed = 0xa5a5f00du,
		// P8. THE SUN KILL. Everything inside twice the photospheric radius is destroyed
		// within about two seconds, shields regardless — see celestial_rules.h for why
		// this is not the heat model's business. The radius is a GAMEPLAY number and is
		// written as a multiple of the row above it rather than dressed up as data: real
		// coronal temperatures reach lethal-for-matter well inside a few solar radii, but
		// no almanac prints "the radius at which a rocket dies", so the honest form is
		// the multiple and the reason it was chosen.
		.star = true,
		.kill_radius = APSIS_KM(695700.0) * 2.0,
	},

	// ---- planets, in order out from the Sun ---------------------------------------
	[BODY_MERCURY] = {
		.name = "Mercury", .parent = BODY_SUN,
		.radius = APSIS_KM(2439.7), .surface_g = 3.70, .seed = 0x9e3779b9u,
		.a = APSIS_KM(57909050.0), .e = 0.20563,
		.argp = DEG(77.46), .m0 = DEG(174.79),
	},
	[BODY_VENUS] = {
		.name = "Venus", .parent = BODY_SUN,
		.radius = APSIS_KM(6051.8), .surface_g = 8.87, .seed = 0x85ebca6bu,
		.a = APSIS_KM(108208000.0), .e = 0.00677,
		.argp = DEG(131.53), .m0 = DEG(50.45),
		.atmo_height = 125000.0, .atmo_scale_height = 18700.0, .atmo_rho0 = 65.0,
		.atmo_colour = { 226, 188, 124 },
	},
	[BODY_EARTH] = {
		// Radius, gravity, seed and atmosphere are scene/world.c's since 3.1 and 3.4,
		// reproduced exactly. If any of these four change, the home planet the player
		// already knows changes with them.
		.name = "Earth", .parent = BODY_SUN,
		.radius = APSIS_KM(6371.0), .surface_g = 9.81, .seed = 0x5f3759dfu,
		.a = APSIS_KM(149598023.0), .e = 0.01671,
		.argp = DEG(102.95), .m0 = DEG(357.51),
		.atmo_height = 50000.0, .atmo_scale_height = 10000.0, .atmo_rho0 = 1.225,
		.atmo_colour = { 90, 140, 210 },
	},
	[BODY_MOON] = {
		.name = "Moon", .parent = BODY_EARTH,
		.radius = APSIS_KM(1737.4), .surface_g = 1.62, .seed = 0xc2b2ae35u,
		.a = APSIS_KM(384399.0), .e = 0.0549,
		.argp = DEG(83.35), .m0 = DEG(134.96),
	},
	[BODY_MARS] = {
		.name = "Mars", .parent = BODY_SUN,
		.radius = APSIS_KM(3389.5), .surface_g = 3.721, .seed = 0x27d4eb2fu,
		.a = APSIS_KM(227939366.0), .e = 0.09339,
		.argp = DEG(336.06), .m0 = DEG(19.39),
		.atmo_height = 40000.0, .atmo_scale_height = 13060.0, .atmo_rho0 = 0.020,
		.atmo_colour = { 198, 142, 105 },
	},

	// ---- the Martian moons ---------------------------------------------------------
	//
	// Their epoch angles are NOT from an almanac. Phobos and Deimos have orbital periods
	// of 7.7 and 30 hours and their published elements are given against a different
	// epoch convention to the planets'; carrying that through faithfully would be four
	// decimal places of precision on a body the player reaches once. They are placed a
	// quarter turn apart so they are never on top of each other, and that is stated here
	// rather than dressed up as data.
	[BODY_PHOBOS] = {
		.name = "Phobos", .parent = BODY_MARS,
		.radius = APSIS_KM(11.267), .surface_g = 0.0057, .seed = 0x165667b1u,
		.a = APSIS_KM(9376.0), .e = 0.0151,
		.argp = DEG(0.0), .m0 = DEG(0.0),
	},
	[BODY_DEIMOS] = {
		.name = "Deimos", .parent = BODY_MARS,
		.radius = APSIS_KM(6.2), .surface_g = 0.003, .seed = 0xd3a2646cu,
		.a = APSIS_KM(23463.2), .e = 0.00033,
		.argp = DEG(0.0), .m0 = DEG(90.0),
	},

	// ---- the gas giants (P5) --------------------------------------------------------
	//
	// Appended after the Martian moons rather than inserted after Mars, because the enum
	// is an append-only index — see bodies.h. Read the system by `a`, not by row order.
	//
	// The radius of a giant is a CONVENTION, not a surface: both figures below are the
	// NASA fact sheets' equatorial radius at the 1-bar level, which is the reference every
	// other number about the body is quoted against, and it is what `kill_radius` is set
	// to. Surface gravity is likewise the 1-bar equatorial figure, and like every other
	// row it is left REAL — a 1:20 Jupiter you could leave with a Moon lander would not be
	// Jupiter.
	[BODY_JUPITER] = {
		.name = "Jupiter", .parent = BODY_SUN,
		// 71,492 km at 1 bar, 24.79 m/s^2. Scaled radius 3,574,600 m — eleven times
		// Earth's, exactly as in reality, because both divide by the same 20.
		.radius = APSIS_KM(71492.0), .surface_g = 24.79, .seed = 0xff51afd7u,
		// 778,479,000 km, e = 0.0489. Longitude of perihelion 14.75 degrees; mean
		// longitude at J2000 is 34.40, so m0 = 34.40 - 14.75 = 19.64 — the same
		// reduction every planet above uses.
		.a = APSIS_KM(778479000.0), .e = 0.0489,
		.argp = DEG(14.75), .m0 = DEG(19.64),
		// Height = cloud_top exactly: the drag band IS the pass-through zone. Scale
		// height keeps its real ratio to Earth's, as Venus's and Mars's do — Jupiter's
		// real 27 km against Earth's 8.5 km is 3.176x, so 3.176 * 10,000 = 31,760. It is
		// twice the depth of the band, which is the point: the air does not thin out on
		// the way down, it only gets worse.
		.atmo_height = 15000.0, .atmo_scale_height = 31760.0, .atmo_rho0 = 32.0,
		.atmo_colour = { 216, 176, 140 },
		.gas = true,
		.cloud_top   = APSIS_KM(300.0),
		.kill_radius = APSIS_KM(71492.0),
	},
	[BODY_SATURN] = {
		.name = "Saturn", .parent = BODY_SUN,
		// 60,268 km at 1 bar, 10.44 m/s^2 — the giant a player can fall towards for a
		// long time before anything happens, which is the character worth preserving.
		.radius = APSIS_KM(60268.0), .surface_g = 10.44, .seed = 0xc4ceb9feu,
		// 1,426,666,000 km — 9.53668 au, the J2000 semi-major axis, and NOT the
		// 1,433,530,000 km the fact sheets print under "mean orbital distance" beside
		// it. Those are different quantities: the mean distance is the time-averaged
		// radius, which for an eccentric orbit is larger than a, and it is 0.48% larger
		// here. Every other row in this table is a true semi-major axis — Mars's
		// 227,939,366 km reproduces its 686.98-day year to 0.01 days — and putting the
		// mean distance in this slot would give Saturn a 10,833-day year against the
		// real 10,759, which is a visible 0.7% and would show up as a transfer window
		// that drifts. Checked both ways before this line was written.
		// e = 0.0565. Longitude of perihelion 92.43 degrees; mean longitude at J2000 is
		// 49.95, so m0 = 49.95 - 92.43 = -42.48, taken into 0..360 as 317.52.
		.a = APSIS_KM(1426666000.0), .e = 0.0565,
		.argp = DEG(92.43), .m0 = DEG(317.52),
		// Saturn's real scale height is 59.5 km, exactly 7x Earth's 8.5, so 70,000. Its
		// air is the most stretched-out of any body in the table, which is real and is
		// why a Saturn pass-through decelerates less per metre than a Jovian one even
		// though its rho0 is the higher of the two.
		.atmo_height = 15000.0, .atmo_scale_height = 70000.0, .atmo_rho0 = 38.0,
		.atmo_colour = { 228, 205, 150 },
		.gas = true,
		.cloud_top   = APSIS_KM(300.0),
		.kill_radius = APSIS_KM(60268.0),
	},
};

const BodyDef *bodiesTable(void)
{
	return s_bodies;
}

const BodyDef *bodiesGet(int index)
{
	if (index < 0 || index >= BODIES_COUNT)
		return NULL;
	return &s_bodies[index];
}

double bodyMu(const BodyDef *b)
{
	return b ? gravityMu(b->surface_g, b->radius) : 0.0;
}

bool bodyHasAtmosphere(const BodyDef *b)
{
	return b && b->atmo_height > 0.0;
}

void bodyInitAtmosphere(const BodyDef *b, Atmosphere *out)
{
	atmosphereInit(out, b->radius, b->atmo_height, b->atmo_scale_height,
	               b->atmo_colour[0], b->atmo_colour[1], b->atmo_colour[2]);
	// Airless bodies leave atmosphereInit's 1.225 default in place, which is harmless
	// because atmosphereDensity returns 0 everywhere when height is 0 — but setting it
	// anyway means the field always means what it says.
	out->rho0 = bodyHasAtmosphere(b) ? b->atmo_rho0 : 0.0;
}

void bodyInitTerrain(const BodyDef *b, Terrain *out)
{
	terrainInit(out, b->radius, b->seed);
}

int bodiesBuild(System *s, double t)
{
	if (BODIES_COUNT > SYSTEM_MAX_BODIES)
		return -1;

	systemInit(s);

	for (int i = 0; i < BODIES_COUNT; i++) {
		const BodyDef *b  = &s_bodies[i];
		const double   mu = bodyMu(b);

		if (b->parent < 0) {
			if (systemAddRoot(s, b->name, mu, b->radius) != i)
				return -1;
			continue;
		}

		// Elements -> state vector, because systemAddBody takes a state and derives the
		// conic back from it. That round trip is deliberate: it means a body placed here
		// and a craft placed by flying are described by the same code, so there is no
		// second path that could disagree about what an orbit is.
		//
		// Every body is PROGRADE (dir +1). The inner planets and both Martian moons all
		// orbit their primary in the same sense in reality, so there is nothing to
		// represent here — Triton and the retrograde outer moons are not in this game.
		const Orbit o = {
			.mu   = s->bodies[b->parent].mu,
			.a    = b->a,
			.e    = b->e,
			.argp = b->argp,
			.t0   = 0.0,
			.dir  = 1,
		};

		// `m0` is the mean anomaly at the EPOCH, which for this table is time zero. `t` is
		// the time the caller wants the system built at, and it was being ignored: every
		// body was placed at its epoch position and then handed to systemAddBody stamped
		// as being at `t`. On a fresh game that is invisible, because t is 0. On a LOADED
		// SAVE it is a solar system that snaps back to its epoch positions the moment the
		// world is rebuilt — silently moving every planet, and with it every SOI the
		// player's saved trajectory was drawn against.
		//
		// M(t) = m0 + n t. orbitSolveKepler wraps M itself, so a t of several thousand
		// years still solves in the same handful of Newton steps.
		const double M  = b->m0 + orbitMeanMotion(&o) * t;
		const double E  = orbitSolveKepler(M, b->e);
		const double nu = orbitTrueFromEccentric(E, b->e);

		wvec2 r, v;
		orbitStateAtTrue(&o, nu, &r, &v);

		if (systemAddBody(s, b->name, b->parent, mu, b->radius, r, v, t) != i)
			return -1;
	}

	return BODIES_COUNT;
}
