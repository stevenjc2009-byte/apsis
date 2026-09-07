// APSIS host tests — the solar system as data (Phase 8.1).
//
// PLAN.md 8.1: *"Body data: Sun, Mercury, Venus, Earth + Moon, Mars + Phobos + Deimos, at
// 1:20 scale, each with terrain formula, atmosphere, gravity, SOI."*
//
// A table of constants is the kind of thing that looks tested because it compiles. It is
// not: a mistyped exponent in a semi-major axis produces a system that builds cleanly, runs
// at 60 fps, and is wrong in a way nobody notices until a transfer burn misses by a planet.
// So the assertions below are deliberately NOT "the field equals the literal in the table" —
// that tests the compiler. They check things a wrong number would break:
//
//   - the scale rule holds against the world the game has actually been flying since 3.1;
//   - gravity round-trips, so mu and surface_g cannot drift apart;
//   - the ordering the system implies matches the real one (Mercury inside Venus inside
//     Earth, the Moon's SOI inside Earth's, and so on);
//   - periods and velocities come out at 1/sqrt(20) of reality, which is the one prediction
//     the scale rule makes that could be checked against an almanac;
//   - and the atmospheres differ from each other in the direction they should.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "test.h"

#include "sim/aero.h"
#include "sim/atmosphere.h"
#include "sim/bodies.h"
#include "sim/gravity.h"
#include "sim/orbit.h"
#include "sim/soi.h"
#include "sim/terrain.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DAYS(s) ((s) / 86400.0)

// What scene/world.c has used for the home planet since 3.1 / 3.4. Written out rather than
// included so that a change to world.c cannot quietly make this test agree with it.
#define WORLD_PLANET_R   318550.0
#define WORLD_PLANET_G   9.81
#define WORLD_ATMO_H     50000.0
#define WORLD_SCALE_H    10000.0
#define WORLD_SEED       0x5f3759dfU

void test_bodies(void);

void test_bodies(void)
{
	printf("\n-- 8.1 bodies: the inner system at 1:20 --\n");

	// -------------------------------------------------------------------------------
	// 1. The table itself.
	// -------------------------------------------------------------------------------
	{
		// Ten since P5, not the eight PLAN.md:19-20 scoped: steve reversed "no Jupiter at
		// launch" and the table gained BODY_JUPITER and BODY_SATURN. The literal stays a
		// literal on purpose — writing BODIES_COUNT on both sides would make this line
		// agree with any table, and its whole job is to notice that the table changed.
		CHECK_EQ_INT("the table has the ten bodies the game ships", BODIES_COUNT, 10);
		CHECK_TRUE("the system fits in a System", BODIES_COUNT <= SYSTEM_MAX_BODIES);

		CHECK_TRUE("out-of-range indices return NULL",
		           bodiesGet(-1) == NULL && bodiesGet(BODIES_COUNT) == NULL);

		// Every parent must come EARLIER in the table, or bodiesBuild's single pass
		// would reference a body that does not exist yet.
		int order_ok = 1;
		for (int i = 0; i < BODIES_COUNT; i++)
			if (bodiesGet(i)->parent >= i)
				order_ok = 0;
		CHECK_TRUE("every body's parent has a lower index than it does", order_ok);

		// Exactly one root.
		int roots = 0;
		for (int i = 0; i < BODIES_COUNT; i++)
			if (bodiesGet(i)->parent < 0)
				roots++;
		CHECK_EQ_INT("exactly one body is the root", roots, 1);
		CHECK_TRUE("and it is the Sun", bodiesGet(BODY_SUN)->parent < 0);

		// Names are what the mission log and the map will print.
		CHECK_TRUE("the names are the ones the player expects",
		           strcmp(bodiesGet(BODY_MERCURY)->name, "Mercury") == 0 &&
		           strcmp(bodiesGet(BODY_EARTH)->name,   "Earth")   == 0 &&
		           strcmp(bodiesGet(BODY_PHOBOS)->name,  "Phobos")  == 0);

		// Distinct seeds, or two bodies would wear the same face.
		int seeds_distinct = 1;
		for (int i = 0; i < BODIES_COUNT; i++)
			for (int j = i + 1; j < BODIES_COUNT; j++)
				if (bodiesGet(i)->seed == bodiesGet(j)->seed)
					seeds_distinct = 0;
		CHECK_TRUE("no two bodies share a terrain seed", seeds_distinct);
	}

	// -------------------------------------------------------------------------------
	// 1b. bodiesTable() itself — P24, wave 7.
	//
	// Everything above and below reads the system through bodiesGet, which never
	// exercises bodiesTable directly. The two are documented (bodies.h:165, 168) as
	// the SAME array, one raw and one bounds-checked, and that claim is worth checking
	// on its own: a caller that took bodiesTable() once (every real consumer does,
	// since the header calls it "the table") would be silently reading a stale copy
	// the moment bodiesGet's storage diverged from it.
	// -------------------------------------------------------------------------------
	{
		const BodyDef *table = bodiesTable();
		CHECK_TRUE("bodiesTable returns something", table != NULL);

		// A static const array, not a fresh copy assembled per call — two calls must
		// hand back the identical base address.
		CHECK_TRUE("bodiesTable returns the same base pointer on a second call",
		           bodiesTable() == table);

		// bodiesGet is a bounds-checked accessor INTO this table, not a second store —
		// so every in-range index must resolve to the SAME ADDRESS, not merely to a
		// struct with equal field values (which a copy would also produce).
		int same_addr = 1;
		for (int i = 0; i < BODIES_COUNT; i++)
			if (&table[i] != bodiesGet(i))
				same_addr = 0;
		CHECK_TRUE("bodiesGet(i) always points INTO bodiesTable(), never a copy of it",
		           same_addr);

		// And the raw table agrees with what bodiesGet already claimed in section 1:
		// row 0 is the rootless Sun, and Mercury's row names it as parent — checked
		// through the OTHER accessor so a table that silently reordered itself under
		// bodiesGet could not hide from bodiesTable.
		CHECK_TRUE("the raw table's first row is the rootless Sun",
		           table[BODY_SUN].parent < 0);
		CHECK_TRUE("...and Mercury's row names the Sun as its parent",
		           table[BODY_MERCURY].parent == BODY_SUN);
	}

	// -------------------------------------------------------------------------------
	// 2. Earth is the planet the game has already been flying.
	//
	// This is the assertion that anchors the whole scale rule. 318,550 m was chosen in
	// 3.1 and 6,371,000 / 20 is exactly that, so the 1:20 rule was READ OFF the existing
	// world rather than invented for Phase 8. If this ever goes red, the home planet has
	// changed under a player who already knows it.
	// -------------------------------------------------------------------------------
	{
		const BodyDef *e = bodiesGet(BODY_EARTH);

		CHECK_NEAR_D("Earth's radius is world.c's, to the metre",
		             e->radius, WORLD_PLANET_R, 1e-6);
		CHECK_NEAR_D("and that is the real radius over 20",
		             e->radius, 6371000.0 / APSIS_SCALE, 1e-6);
		CHECK_NEAR_D("Earth's surface gravity is world.c's", e->surface_g, WORLD_PLANET_G, 1e-9);
		CHECK_TRUE("Earth's terrain seed is world.c's", e->seed == WORLD_SEED);

		CHECK_NEAR_D("Earth's mu is exactly what world.c asks gravityMu for",
		             bodyMu(e), gravityMu(WORLD_PLANET_G, WORLD_PLANET_R), 1e-3);

		Atmosphere a;
		bodyInitAtmosphere(e, &a);
		CHECK_NEAR_D("Earth's atmosphere is 3.4's, height",      a.height,       WORLD_ATMO_H,  1e-9);
		CHECK_NEAR_D("Earth's atmosphere is 3.4's, scale height", a.scale_height, WORLD_SCALE_H, 1e-9);
		CHECK_TRUE("Earth's sky is 3.4's colour",
		           a.colour[0] == 90 && a.colour[1] == 140 && a.colour[2] == 210);
		CHECK_NEAR_D("and its surface density is still 1.225, so 4.5's drag is unchanged",
		             a.rho0, ATMO_DEFAULT_RHO0, 1e-9);
	}

	// -------------------------------------------------------------------------------
	// 3. Gravity round-trips, on every body.
	//
	// mu is derived from surface_g and radius, so the check that matters is that going
	// back the other way — gravityAccel at the surface — returns the gravity the table
	// claims. A typo in either field shows up here.
	// -------------------------------------------------------------------------------
	{
		int all_round_trip = 1;
		double worst = 0.0;
		const char *worst_name = "";
		for (int i = 0; i < BODIES_COUNT; i++) {
			const BodyDef *b = bodiesGet(i);
			const double g   = gravityAccel(bodyMu(b), b->radius);
			const double err = fabs(g - b->surface_g) / b->surface_g;
			if (err > worst) { worst = err; worst_name = b->name; }
			if (err > 1e-9)
				all_round_trip = 0;
		}
		CHECK_TRUE("surface gravity round-trips through mu on every body", all_round_trip);
		TEST_LOG("      (worst relative error %.3g, on %s)\n", worst, worst_name);

		// And the gravities themselves are the real ones — the scale rule does NOT
		// touch them. Spot-checked at the two extremes so a scaled-by-mistake row is
		// caught whichever end it is at.
		CHECK_NEAR_D("the Sun's surface gravity is real",  bodiesGet(BODY_SUN)->surface_g,  274.0,  1e-9);
		CHECK_NEAR_D("the Moon's surface gravity is real", bodiesGet(BODY_MOON)->surface_g, 1.62,   1e-9);
		CHECK_TRUE("Phobos's gravity is the millimetre-per-second-squared it should be",
		           bodiesGet(BODY_PHOBOS)->surface_g > 0.001 &&
		           bodiesGet(BODY_PHOBOS)->surface_g < 0.010);
	}

	// -------------------------------------------------------------------------------
	// 4. The radii are the real ones over 20, and in the real order.
	// -------------------------------------------------------------------------------
	{
		// The eight rocky rows are VOLUMETRIC MEAN radii, which is the figure a body with
		// a surface is quoted by. The two giants cannot use that convention because they
		// have no surface to mean: their radius is the NASA fact sheets' EQUATORIAL
		// RADIUS AT THE 1-BAR LEVEL, which is the reference every other number about a
		// giant — including its 24.79 / 10.44 m/s^2 surface gravity — is quoted against,
		// and it is what bodies.c sets kill_radius to. Pairing the 1-bar radius with the
		// 1-bar gravity is what makes mu come out at the real 1.26687e17 for Jupiter;
		// pairing it with the volumetric mean would not, and the round-trip check above
		// would catch that. So this is one rule with a stated exception, not two rules.
		const double real_km[BODIES_COUNT] = {
			695700.0, 2439.7, 6051.8, 6371.0, 1737.4, 3389.5, 11.267, 6.2,
			71492.0, 60268.0
		};
		int all_scaled = 1;
		for (int i = 0; i < BODIES_COUNT; i++) {
			const double want = real_km[i] * 1000.0 / APSIS_SCALE;
			if (fabs(bodiesGet(i)->radius - want) > 1e-6)
				all_scaled = 0;
		}
		CHECK_TRUE("every radius is its real value divided by 20", all_scaled);

		CHECK_TRUE("the Sun is the biggest thing in the system",
		           bodiesGet(BODY_SUN)->radius > bodiesGet(BODY_EARTH)->radius * 100.0);
		CHECK_TRUE("Venus is very slightly smaller than Earth",
		           bodiesGet(BODY_VENUS)->radius < bodiesGet(BODY_EARTH)->radius &&
		           bodiesGet(BODY_VENUS)->radius > bodiesGet(BODY_EARTH)->radius * 0.94);
		CHECK_TRUE("Mercury is smaller than Mars, which is smaller than Earth",
		           bodiesGet(BODY_MERCURY)->radius < bodiesGet(BODY_MARS)->radius &&
		           bodiesGet(BODY_MARS)->radius    < bodiesGet(BODY_EARTH)->radius);
		CHECK_TRUE("Phobos is bigger than Deimos and both are tiny",
		           bodiesGet(BODY_PHOBOS)->radius > bodiesGet(BODY_DEIMOS)->radius &&
		           bodiesGet(BODY_PHOBOS)->radius < 1000.0);
	}

	// -------------------------------------------------------------------------------
	// 5. Building the system.
	// -------------------------------------------------------------------------------
	System sys;
	{
		const int n = bodiesBuild(&sys, 0.0);
		CHECK_EQ_INT("bodiesBuild adds every body", n, BODIES_COUNT);
		CHECK_EQ_INT("and the System agrees", sys.count, BODIES_COUNT);
		CHECK_EQ_INT("the root is the Sun", sys.root, BODY_SUN);

		// Table index == System index. Save files and the mission log will use these
		// interchangeably, so it has to be true and not merely happen to be true.
		int indices_match = 1;
		for (int i = 0; i < BODIES_COUNT; i++)
			if (strcmp(sys.bodies[i].name, bodiesGet(i)->name) != 0 ||
			    sys.bodies[i].parent != bodiesGet(i)->parent ||
			    fabs(sys.bodies[i].radius - bodiesGet(i)->radius) > 1e-9)
				indices_match = 0;
		CHECK_TRUE("table index and System index are the same index", indices_match);

		CHECK_TRUE("the root's SOI is unbounded", !isfinite(sys.bodies[BODY_SUN].soi));
	}

	// -------------------------------------------------------------------------------
	// 6. The orbits came out of the elements intact.
	//
	// bodiesBuild goes elements -> state -> elements (systemAddBody derives the conic
	// from the state vector). That round trip is the thing to check: if it lost the
	// semi-major axis or the eccentricity, every orbit in the game would be subtly the
	// wrong one and nothing would fail loudly.
	// -------------------------------------------------------------------------------
	{
		int a_ok = 1, e_ok = 1, dir_ok = 1;
		double worst_a = 0.0;
		for (int i = 0; i < BODIES_COUNT; i++) {
			if (bodiesGet(i)->parent < 0)
				continue;
			const Orbit  *o    = &sys.bodies[i].orbit;
			const double  da   = fabs(o->a - bodiesGet(i)->a) / bodiesGet(i)->a;
			if (da > worst_a) worst_a = da;
			if (da > 1e-9)                              a_ok = 0;
			if (fabs(o->e - bodiesGet(i)->e) > 1e-9)    e_ok = 0;
			if (o->dir != 1)                            dir_ok = 0;
		}
		CHECK_TRUE("semi-major axis survives the elements -> state -> elements trip", a_ok);
		CHECK_TRUE("so does eccentricity", e_ok);
		CHECK_TRUE("every body orbits prograde", dir_ok);
		TEST_LOG("      (worst relative error in a: %.3g)\n", worst_a);

		// Every orbit is closed. An e of 1.0 typed in by accident would make a planet
		// leave the system, which the trajectory code would then try to draw as an open
		// conic on the map.
		int all_closed = 1;
		for (int i = 0; i < BODIES_COUNT; i++)
			if (bodiesGet(i)->parent >= 0 && !orbitIsClosed(&sys.bodies[i].orbit))
				all_closed = 0;
		CHECK_TRUE("no body is on an escape trajectory", all_closed);

		// The planets are in the right order out from the Sun, and they are NOT all
		// sitting at the same angle — the J2000 mean anomalies are the whole reason for
		// carrying m0 rather than starting everything at periapsis.
		CHECK_TRUE("the planets are in order out from the Sun",
		           bodiesGet(BODY_MERCURY)->a < bodiesGet(BODY_VENUS)->a &&
		           bodiesGet(BODY_VENUS)->a   < bodiesGet(BODY_EARTH)->a &&
		           bodiesGet(BODY_EARTH)->a   < bodiesGet(BODY_MARS)->a);

		wvec2 rm, rv, re, rma;
		systemBodyState(&sys, BODY_MERCURY, 0.0, &rm,  NULL);
		systemBodyState(&sys, BODY_VENUS,   0.0, &rv,  NULL);
		systemBodyState(&sys, BODY_EARTH,   0.0, &re,  NULL);
		systemBodyState(&sys, BODY_MARS,    0.0, &rma, NULL);
		const double am = atan2(rm.y, rm.x), av = atan2(rv.y, rv.x);
		const double ae = atan2(re.y, re.x), ama = atan2(rma.y, rma.x);
		CHECK_TRUE("the four planets do not start lined up",
		           fabs(am - av) > 0.2 && fabs(av - ae) > 0.2 && fabs(ae - ama) > 0.2);
		TEST_LOG("      (at t=0, ecliptic longitudes: Mercury %.1f  Venus %.1f  "
		         "Earth %.1f  Mars %.1f degrees)\n",
		         am * 180.0 / M_PI, av * 180.0 / M_PI,
		         ae * 180.0 / M_PI, ama * 180.0 / M_PI);
	}

	// -------------------------------------------------------------------------------
	// 7. The prediction the scale rule makes: everything runs 1/sqrt(20) of real time.
	//
	// This is the one place the whole scheme can be checked against an almanac. Lengths
	// divide by 20 and mu divides by 400, so a period — 2*pi*sqrt(a^3/mu) — divides by
	// sqrt(20) = 4.4721. Earth's year should therefore be 365.25 / 4.4721 = 81.67 days.
	// -------------------------------------------------------------------------------
	{
		const double sqrt20 = sqrt(APSIS_SCALE);

		const double year   = DAYS(orbitPeriod(&sys.bodies[BODY_EARTH].orbit));
		const double month  = DAYS(orbitPeriod(&sys.bodies[BODY_MOON].orbit));
		const double mercyr = DAYS(orbitPeriod(&sys.bodies[BODY_MERCURY].orbit));
		const double marsyr = DAYS(orbitPeriod(&sys.bodies[BODY_MARS].orbit));
		const double phobos = orbitPeriod(&sys.bodies[BODY_PHOBOS].orbit) / 3600.0;

		CHECK_NEAR_D("Earth's year is the real one over sqrt(20)", year,  365.256 / sqrt20, 0.05);

		// The Moon is the one that does NOT land on the almanac figure to four digits, and
		// the 0.55% it is out by is understood rather than tolerated. Two causes, both
		// deliberate:
		//   1. Earth's mu here is gravityMu(9.81, r), because 9.81 is the number world.c
		//      has flown since 3.1 and reproducing it exactly matters more than matching
		//      an ephemeris. The real Earth's mean surface gravity is 9.798, so the game's
		//      Earth is 0.12% heavier than the real one.
		//   2. The real sidereal month of 27.322 days is the period about the Earth-Moon
		//      BARYCENTRE and includes the Moon's own mass in the two-body sum. Patched
		//      conics have no barycentre — a moon orbits a fixed primary — so that 1.2%
		//      mass term is not represented and cannot be.
		// Together those put the game's month at 6.14 days where a pure 1/sqrt(20) scaling
		// of the observed month would give 6.11. The tolerance below is set to admit that
		// and nothing larger; a typo in `a` or `e` would miss by far more.
		CHECK_NEAR_D("the Moon's month is the real one over sqrt(20), to within the "
		             "barycentre term it cannot represent",
		             month, 27.322 / sqrt20, 0.06);
		CHECK_NEAR_D("Mercury's year likewise",                    mercyr, 87.969 / sqrt20, 0.02);
		CHECK_NEAR_D("Mars's year likewise",                       marsyr, 686.98 / sqrt20, 0.10);
		CHECK_NEAR_D("and Phobos still goes round in under 2 hours of game time",
		             phobos, 7.653 / sqrt20, 0.02);

		// P5. The two giants get the same almanac treatment, and they are the rows where
		// it earns its keep: a semi-major axis is the one field here nobody can eyeball,
		// and the fact sheets print TWO numbers that both look like one. Saturn's entry
		// uses 1,426,666,000 km (the J2000 semi-major axis) and NOT the 1,433,530,000 km
		// printed beside it as "mean orbital distance" — the time-averaged radius, which
		// is larger for an eccentric orbit. Putting the mean distance in `a` would give
		// Saturn a 10,833-day year against the real 10,759: 0.7%, invisible by eye and
		// fatal to a transfer window. This check is what tells the two apart, so its
		// tolerance is deliberately tighter than the 0.7% the mistake would cost.
		const double jovyr = DAYS(orbitPeriod(&sys.bodies[BODY_JUPITER].orbit));
		const double satyr = DAYS(orbitPeriod(&sys.bodies[BODY_SATURN].orbit));
		// JUPITER IS THE MOON'S PROBLEM AGAIN, for the other reason. Its observed 4332.589
		// days is a TWO-BODY period: the real Jupiter and the Sun both orbit their common
		// barycentre, so the almanac figure is set by G(M_sun + M_jupiter). Patched conics
		// have no barycentre — a planet orbits a fixed Sun — so the game can only use
		// G*M_sun, and a smaller mu means a longer year. Jupiter is 1/1047 of a solar mass,
		// which lengthens it by half of that, 0.048%, and the observed figure is also not a
		// pure Keplerian period to begin with. Kepler's third law run forward from the same
		// semi-major axis gives 4336.6 days, and 4336.6/sqrt(20) = 969.7 is what this table
		// produces, 1.1 days off the naive target below. That is the mass term, not a typo:
		// the SAME arithmetic on Saturn (1/3498 of a solar mass) lands within 0.6 days,
		// which is the control. Tolerance admits the mass term and nothing larger — the
		// mean-distance-instead-of-semi-major-axis mistake Saturn's row warns about would
		// be 74 days out here, sixty times this.
		CHECK_NEAR_D("Jupiter's year is the real one over sqrt(20), to within the "
		             "barycentre term patched conics cannot represent",
		             jovyr,  4332.589 / sqrt20, 1.5);
		CHECK_NEAR_D("Saturn's year is the real one over sqrt(20)",  satyr, 10759.22  / sqrt20, 2.0);

		TEST_LOG("      (game year %.1f days, month %.2f days, Mercury %.1f days, "
		         "Mars %.1f days, Phobos %.2f hours, Jupiter %.0f days, Saturn %.0f days)\n",
		         year, month, mercyr, marsyr, phobos, jovyr, satyr);

		// And they are outside everything else, in the right order. A giant that landed
		// inside Mars would still pass every period check above — the elements would just
		// be self-consistently wrong — so the ordering is checked separately.
		CHECK_TRUE("both giants orbit outside Mars, Saturn outside Jupiter",
		           bodiesGet(BODY_JUPITER)->a > bodiesGet(BODY_MARS)->a &&
		           bodiesGet(BODY_SATURN)->a > bodiesGet(BODY_JUPITER)->a);

		// Orbital SPEED divides by sqrt(20) too, which is what makes a launch a minute
		// of burning rather than eight. Checked at a 60 km circular orbit — just clear
		// of Earth's 50 km atmosphere — because that is the orbit the player will
		// actually fly first.
		const double mu_e = sys.bodies[BODY_EARTH].mu;
		const double r60  = bodiesGet(BODY_EARTH)->radius + 60000.0;
		const double v60  = sqrt(mu_e / r60);
		CHECK_TRUE("a 60 km circular orbit is between 1.5 and 1.8 km/s",
		           v60 > 1500.0 && v60 < 1800.0);
		TEST_LOG("      (60 km circular orbit: %.0f m/s, period %.1f minutes)\n",
		         v60, 2.0 * M_PI * r60 / v60 / 60.0);
	}

	// -------------------------------------------------------------------------------
	// 8. Spheres of influence.
	//
	// The SOI ratio (mu_body / mu_parent) is scale-free, so every SOI here is exactly
	// the same number of body-radii across as the real one. That is the property worth
	// asserting, because it is what makes the map look like the real system.
	// -------------------------------------------------------------------------------
	{
		// Containment: a moon's SOI has to fit inside its planet's, or the patch would
		// hand a craft to a body it was never inside.
		const double earth_soi  = sys.bodies[BODY_EARTH].soi;
		const double moon_soi   = sys.bodies[BODY_MOON].soi;
		const double moon_a     = bodiesGet(BODY_MOON)->a;
		CHECK_TRUE("the Moon orbits inside Earth's SOI", moon_a + moon_soi < earth_soi);
		CHECK_TRUE("and the Moon's own SOI is much smaller than Earth's",
		           moon_soi < earth_soi * 0.2);

		const double mars_soi = sys.bodies[BODY_MARS].soi;
		CHECK_TRUE("both Martian moons orbit inside Mars's SOI",
		           bodiesGet(BODY_PHOBOS)->a < mars_soi &&
		           bodiesGet(BODY_DEIMOS)->a < mars_soi);

		// Every SOI must be bigger than the body it belongs to, or there would be
		// nowhere to orbit it from — EXCEPT Phobos, where reality says otherwise. See
		// the note below; this is checked rather than fudged.
		int soi_clears_surface = 1;
		for (int i = 0; i < BODIES_COUNT; i++) {
			if (bodiesGet(i)->parent < 0)
				continue;
			if (i == BODY_PHOBOS)
				continue;
			if (sys.bodies[i].soi <= bodiesGet(i)->radius)
				soi_clears_surface = 0;
		}
		CHECK_TRUE("every SOI except Phobos's clears its own surface", soi_clears_surface);

		// PHOBOS. Its real SOI is 7.2 km and its real radius is 11.3 km, so in reality
		// Phobos's sphere of influence is INSIDE Phobos. That is a fact about the solar
		// system, not a mistake in the table, and the scale rule preserves it exactly.
		// The consequence — patched conics can never hand a craft to Phobos, so it
		// cannot be orbited or landed on through the SOI machinery — is real and is on
		// the end-of-phase list for steve, because the fix is a gameplay decision (fudge
		// Phobos's mass upward, or special-case tiny bodies) and not mine to make.
		CHECK_TRUE("Phobos's SOI really is inside Phobos, exactly as in reality",
		           sys.bodies[BODY_PHOBOS].soi < bodiesGet(BODY_PHOBOS)->radius);
		TEST_LOG("      (Phobos: SOI %.0f m, radius %.0f m — real ratio is 7.2 km inside "
		         "11.3 km)\n", sys.bodies[BODY_PHOBOS].soi, bodiesGet(BODY_PHOBOS)->radius);
		TEST_LOG("      (Deimos: SOI %.0f m, radius %.0f m — clears, but only just)\n",
		         sys.bodies[BODY_DEIMOS].soi, bodiesGet(BODY_DEIMOS)->radius);

		// The SOIs in body-radii, which is the scale-free number. Earth's is famously
		// about 145 Earth radii.
		const double earth_radii = earth_soi / bodiesGet(BODY_EARTH)->radius;
		CHECK_NEAR_D("Earth's SOI is about 145 Earth radii, as in reality",
		             earth_radii, 145.0, 3.0);
		TEST_LOG("      (SOI in body radii: Mercury %.0f  Venus %.0f  Earth %.0f  "
		         "Moon %.0f  Mars %.0f)\n",
		         sys.bodies[BODY_MERCURY].soi / bodiesGet(BODY_MERCURY)->radius,
		         sys.bodies[BODY_VENUS].soi   / bodiesGet(BODY_VENUS)->radius,
		         earth_radii,
		         moon_soi / bodiesGet(BODY_MOON)->radius,
		         mars_soi / bodiesGet(BODY_MARS)->radius);
	}

	// -------------------------------------------------------------------------------
	// 9. Atmospheres — and the reason rho0 had to become per-body.
	// -------------------------------------------------------------------------------
	{
		CHECK_TRUE("exactly three bodies have an atmosphere",
		           bodyHasAtmosphere(bodiesGet(BODY_VENUS)) &&
		           bodyHasAtmosphere(bodiesGet(BODY_EARTH)) &&
		           bodyHasAtmosphere(bodiesGet(BODY_MARS)));
		CHECK_TRUE("and the airless five have none",
		           !bodyHasAtmosphere(bodiesGet(BODY_SUN))    &&
		           !bodyHasAtmosphere(bodiesGet(BODY_MERCURY)) &&
		           !bodyHasAtmosphere(bodiesGet(BODY_MOON))    &&
		           !bodyHasAtmosphere(bodiesGet(BODY_PHOBOS))  &&
		           !bodyHasAtmosphere(bodiesGet(BODY_DEIMOS)));

		// An airless body must produce zero drag at any altitude, including at the
		// surface, or a Moon landing would decelerate on nothing.
		Atmosphere moon;
		bodyInitAtmosphere(bodiesGet(BODY_MOON), &moon);
		CHECK_NEAR_F("the Moon has no air at the surface", aeroDensity(&moon, 0.0f), 0.0f, 1e-9f);
		CHECK_NEAR_F("nor 10 km up",                       aeroDensity(&moon, 10000.0f), 0.0f, 1e-9f);

		Atmosphere venus, earth, mars;
		bodyInitAtmosphere(bodiesGet(BODY_VENUS), &venus);
		bodyInitAtmosphere(bodiesGet(BODY_EARTH), &earth);
		bodyInitAtmosphere(bodiesGet(BODY_MARS),  &mars);

		const float rv = aeroDensity(&venus, 0.0f);
		const float re = aeroDensity(&earth, 0.0f);
		const float rm = aeroDensity(&mars,  0.0f);

		// THE POINT OF THE rho0 FIELD. Before 8.1 these three numbers would all have
		// been 1.225 and a Mars entry would have braked like an Earth entry.
		CHECK_TRUE("Venus's surface air is far denser than Earth's", rv > re * 40.0f);
		CHECK_TRUE("Mars's is far thinner",                          rm < re * 0.05f);
		TEST_LOG("      (surface density kg/m^3: Venus %.3f  Earth %.3f  Mars %.4f)\n",
		         (double)rv, (double)re, (double)rm);

		// Scale heights keep their real ratios to Earth's even though the absolute
		// depths are gameplay numbers — see the note in bodies.c.
		CHECK_TRUE("Venus's air falls off more slowly than Earth's",
		           venus.scale_height > earth.scale_height * 1.5);
		CHECK_TRUE("and Mars's more slowly still than Earth's, being low gravity",
		           mars.scale_height > earth.scale_height);
		CHECK_TRUE("Venus's atmosphere is the deepest of the three",
		           venus.height > mars.height && venus.height > earth.height);

		// Density is monotonic and hits exactly zero at the top, on every one of them.
		int monotonic = 1, zero_at_top = 1;
		const int ids[3] = { BODY_VENUS, BODY_EARTH, BODY_MARS };
		for (int k = 0; k < 3; k++) {
			Atmosphere a;
			bodyInitAtmosphere(bodiesGet(ids[k]), &a);
			float prev = aeroDensity(&a, 0.0f);
			for (int step = 1; step <= 40; step++) {
				const float alt = (float)(a.height * step / 40.0);
				const float d   = aeroDensity(&a, alt);
				if (d > prev + 1e-6f)
					monotonic = 0;
				prev = d;
			}
			if (aeroDensity(&a, (float)a.height) != 0.0f)
				zero_at_top = 0;
		}
		CHECK_TRUE("density falls monotonically on every atmosphere", monotonic);
		CHECK_TRUE("and is exactly zero at the top of each", zero_at_top);

		// Each atmosphere sits on its own planet, not on Earth.
		CHECK_NEAR_D("Venus's atmosphere is anchored to Venus's radius",
		             venus.radius, bodiesGet(BODY_VENUS)->radius, 1e-9);
		CHECK_NEAR_D("Mars's to Mars's",
		             mars.radius, bodiesGet(BODY_MARS)->radius, 1e-9);

		// And they do not all look the same. Venus is cream, Mars is butterscotch,
		// Earth is blue — the sky colour is the first thing the player sees on arrival.
		CHECK_TRUE("the three skies are three different colours",
		           memcmp(venus.colour, earth.colour, 3) != 0 &&
		           memcmp(mars.colour,  earth.colour, 3) != 0 &&
		           memcmp(venus.colour, mars.colour,  3) != 0);
		CHECK_TRUE("Earth's sky is the bluest of the three",
		           earth.colour[2] > earth.colour[0] &&
		           venus.colour[2] < venus.colour[0] &&
		           mars.colour[2]  < mars.colour[0]);
	}

	// -------------------------------------------------------------------------------
	// 10. Terrain, which needs no new API — see the note in bodies.h.
	// -------------------------------------------------------------------------------
	{
		// A body's mountains scale with its radius, because terrainInit derives the
		// amplitude from it. So the Moon's are smaller than Earth's, and Phobos's are
		// metres rather than kilometres — which is what makes a 563 m moon feel like a
		// rock rather than a small planet.
		Terrain earth_t, moon_t, phobos_t;
		bodyInitTerrain(bodiesGet(BODY_EARTH),  &earth_t);
		bodyInitTerrain(bodiesGet(BODY_MOON),   &moon_t);
		bodyInitTerrain(bodiesGet(BODY_PHOBOS), &phobos_t);

		const float he = terrainMaxHeight(&earth_t)  - terrainMinHeight(&earth_t);
		const float hm = terrainMaxHeight(&moon_t)   - terrainMinHeight(&moon_t);
		const float hp = terrainMaxHeight(&phobos_t) - terrainMinHeight(&phobos_t);

		CHECK_TRUE("terrain relief scales with the body: Earth > Moon > Phobos",
		           he > hm && hm > hp);
		CHECK_TRUE("and Phobos's relief is metres, not kilometres", hp < 100.0f);
		TEST_LOG("      (relief: Earth %.0f m, Moon %.0f m, Phobos %.1f m)\n",
		         (double)he, (double)hm, (double)hp);

		// Different seeds give different ground. Two bodies of a similar size would
		// otherwise be the same place with a different name.
		int differs = 0;
		for (int i = 0; i < 32; i++) {
			const double ang = i * (2.0 * M_PI / 32.0);
			if (fabs((double)terrainHeight(&earth_t, ang) -
			         (double)terrainHeight(&moon_t, ang)) > 1.0)
				differs++;
		}
		CHECK_TRUE("Earth and the Moon are not the same landscape", differs > 24);

		// Terrain never eats the planet: the lowest point is still above the centre.
		int sane = 1;
		for (int i = 0; i < BODIES_COUNT; i++) {
			Terrain t;
			bodyInitTerrain(bodiesGet(i), &t);
			if ((double)terrainMinHeight(&t) <= -bodiesGet(i)->radius)
				sane = 0;
		}
		CHECK_TRUE("no body's terrain digs through its own centre", sane);
	}

	// ---- P18: THE SYSTEM IS BUILT AT THE TIME IT IS ASKED FOR -------------------------------
	//
	// bodiesBuild takes a time and stamps every body with it, but used to place them all at the
	// epoch regardless — so loading a save rebuilt the solar system back at time zero while
	// telling the rest of the game it was at time t. Every planet, and every SOI the player's
	// saved trajectory was drawn against, moved.
	{
		System s0, s1;
		CHECK_EQ_INT("the system builds at t = 0", bodiesBuild(&s0, 0.0), BODIES_COUNT);

		// A quarter of Earth's year at this scale. Long enough that a body which ignored `t`
		// would be visibly in the wrong place, short enough to stay well inside one orbit.
		const BodyDef *earth_def = NULL;
		int earth_idx = -1;
		for (int i = 0; i < BODIES_COUNT; i++) {
			if (strcmp(bodiesGet(i)->name, "Earth") == 0) {
				earth_def = bodiesGet(i);
				earth_idx = i;
				break;
			}
		}
		CHECK_TRUE("Earth is in the table", earth_def != NULL && earth_idx >= 0);
		if (!earth_def)
			return;

		const Orbit eo = {
			.mu   = bodyMu(bodiesGet(earth_def->parent)),
			.a    = earth_def->a,
			.e    = earth_def->e,
			.argp = earth_def->argp,
			.t0   = 0.0,
			.dir  = 1,
		};
		const double year    = 2.0 * M_PI / orbitMeanMotion(&eo);
		const double quarter = year * 0.25;

		CHECK_EQ_INT("and again a quarter of a year later",
		             bodiesBuild(&s1, quarter), BODIES_COUNT);

		// A Body stores its ORBIT, not a position, so the state is asked for at the time
		// each system claims to be at. That is exactly the comparison the bug broke: both
		// systems answered with the epoch position, one of them while insisting it was a
		// quarter of a year later.
		wvec2 p0, v0, p1, v1;
		systemBodyState(&s0, earth_idx, 0.0,     &p0, &v0);
		systemBodyState(&s1, earth_idx, quarter, &p1, &v1);
		const double moved = wvLen(wvSub(p1, p0));
		const double r0    = wvLen(p0);

		// A quarter turn moves a near-circular orbit by about sqrt(2) radii. Anything under
		// one radius means the body did not advance at all, which is exactly the bug.
		CHECK_TRUE("Earth actually moved", moved > r0);
		TEST_LOG("      (Earth moved %.3f radii over a quarter year)\n", moved / r0);

		// And it moved to the RIGHT place, not just somewhere. Advancing the same elements by
		// hand is the independent answer; the two must agree to floating-point noise.
		const double M  = earth_def->m0 + orbitMeanMotion(&eo) * quarter;
		const double E  = orbitSolveKepler(M, earth_def->e);
		const double nu = orbitTrueFromEccentric(E, earth_def->e);
		wvec2 want_r, want_v;
		orbitStateAtTrue(&eo, nu, &want_r, &want_v);
		CHECK_TRUE("and to the position its own elements predict",
		           wvLen(wvSub(p1, want_r)) < wvLen(want_r) * 1e-6);

		// A moon must advance about its PARENT, not just be carried along with it. Checked in
		// the parent's frame so Earth's own motion cannot make this pass on its own.
		int moon_idx = -1;
		for (int i = 0; i < BODIES_COUNT; i++)
			if (strcmp(bodiesGet(i)->name, "Moon") == 0)
				moon_idx = i;
		CHECK_TRUE("the Moon is in the table", moon_idx >= 0);
		if (moon_idx >= 0) {
			wvec2 m0r, m0v, m1r, m1v;
			systemRelativeState(&s0, moon_idx, earth_idx, 0.0,     &m0r, &m0v);
			systemRelativeState(&s1, moon_idx, earth_idx, quarter, &m1r, &m1v);
			CHECK_TRUE("the Moon advanced around Earth as well",
			           wvLen(wvSub(m1r, m0r)) > wvLen(m0r) * 0.1);
		}

		// THE CONTROL. Building twice at the same time must give the same system, or the
		// check above would pass on nothing better than noise.
		System again;
		bodiesBuild(&again, quarter);
		wvec2 ar, av;
		systemBodyState(&again, earth_idx, quarter, &ar, &av);
		CHECK_TRUE("building at the same time twice gives the same positions",
		           wvLen(wvSub(ar, p1)) == 0.0);
	}
}
