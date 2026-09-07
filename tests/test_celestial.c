// APSIS host tests — the celestial rules (P8): the Sun kill, gas-giant pass-through,
// and the Ap/Pe/SOI markers on the predicted conic.
//
// Everything under test here is pure arithmetic over a BodyDef row or an Orbit, which
// is exactly why the rules live in sim/celestial_rules.{c,h} and sim/trajectory.c
// rather than in scene/world.c: the same verdicts the device executes are pinned here
// as numbers a reader can check by hand.
//
// Three properties matter more than the rest:
//
//   1. THE SUN KILL IS NOT THE HEAT MODEL. Near a star there is no air, so heating.h's
//      drag-power source has nothing to say — proven below by running the heat update
//      on a vacuum craft until it is obviously never going to fail, while the rule at
//      the same spot answers death. Shields tune an atmospheric entry; they do not
//      answer flying into the photosphere.
//
//   2. SOLID BODIES KEEP EVERY BEHAVIOUR THEY HAD. The sweep over the real table used
//      to assert that no row but the Sun answered anything but NONE at its own
//      surface AND that no row was gas-classed at all, and it said outright that it
//      would go red the day a giant landed. P5 landed two — Jupiter and Saturn — so
//      the sweep has been re-pinned: it now names exactly which row carries which
//      class and counts them, and the solid rows are still asserted inert. A giant is
//      also now exercised through the real table rather than only through this file's
//      synthetic row, so a typo in bodies.c fails here instead of in a playtest.
//
//   3. MARKER GEOMETRY IS CONIC ARITHMETIC, NOT SAMPLING. The apses are asserted
//      against their closed forms a(1-e) / a(1+e) at argp and argp+PI, and against
//      orbitStateAtTrue at nu = 0 and nu = PI directly, so "the marker sits where the
//      body's radius vector points at that anomaly" is an equality and not a picture.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test.h"

#include "sim/bodies.h"
#include "sim/celestial_rules.h"
#include "sim/craft.h"
#include "sim/heating.h"
#include "sim/mission.h"
#include "sim/orbit.h"
#include "sim/part.h"
#include "sim/soi.h"
#include "sim/trajectory.h"
#include "sim/worldsave.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void test_celestial(void);

#define DT (1.0f / 60.0f)

static PartTable s_table;

// A synthetic gas giant for the pass-through branch. No shipping row is gas-classed
// yet (bodies.c explains why), so the zone boundaries are tested against numbers this
// file owns outright: surface at r=1000, cloud tops reaching r=1500 from the centre,
// crush depth at r=1200 — i.e. a drag band 300 m deep above a kill sphere 200 m below
// the tops, every boundary of which gets its own case below.
static BodyDef gasRow(void)
{
	BodyDef b        = (BodyDef){ 0 };
	b.name           = "Giant (test)";
	b.radius         = 1000.0;
	b.gas            = true;
	b.cloud_top      = 500.0;
	b.kill_radius    = 1200.0;
	return b;
}

// The solid counterpart: what EVERY current table row is. Nothing here may ever fire,
// because crashing into a solid body is terrain collision's business and always was.
static BodyDef solidRow(void)
{
	BodyDef b        = (BodyDef){ 0 };
	b.name           = "Rock (test)";
	b.radius         = 1000.0;
	return b;
}

// Identical to test_worldsave.c's copy, and not shared with it: two static functions
// with the same name in two translation units do not collide, and a shared header for
// one ten-line helper would be more ceremony than the helper itself.
static char *readWholeFile(const char *path, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;

	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) {
		fclose(f);
		return NULL;
	}

	char *buf = (char *)malloc((size_t)n + 1);
	const size_t got = fread(buf, 1, (size_t)n, f);
	fclose(f);
	buf[got] = '\0';
	if (out_len)
		*out_len = got;
	return buf;
}

void test_celestial(void)
{
	printf("\n-- celestial (P8): the table's own classes --\n");

	// The world-save section below needs a real part table for its craft block, loaded
	// once here exactly as test_worldsave.c loads its own — same file, own copy, so
	// this suite stands alone.
	{
		size_t len = 0;
		char *text = readWholeFile("data/parts.txt", &len);
		CHECK_TRUE("data/parts.txt is readable", text != NULL);
		if (text) {
			PartParseError err;
			const bool ok = partTableParse(&s_table, text, len, &err);
			if (!ok)
				printf("      parse error, line %d: %s\n", err.line, err.msg);
			CHECK_TRUE("data/parts.txt parses", ok);
			free(text);
		}
	}

	const BodyDef *sun = bodiesGet(BODY_SUN);
	CHECK_TRUE("the Sun is star-classed", sun && sun->star);
	CHECK_TRUE("the Sun is not gas-classed", sun && !sun->gas);
	CHECK_NEAR_D("its kill radius is twice the photospheric radius, as bodies.c writes it",
	             sun->kill_radius, sun->radius * 2.0, 1e-9);

	{
		// THE SWEEP THAT KEEPS THIS FEATURE HONEST. It used to assert that no row was
		// gas-classed and said, in as many words, that it would go red the day a giant
		// landed and that whoever added one had to come here and re-pin the class. P5
		// added two, so this is that re-pinning: the sweep now names EXACTLY which rows
		// carry which class, so a row that quietly acquires or loses one is caught the
		// same way the absence used to be.
		//
		// Every solid row must still be inert at its own surface — including one metre
		// INSIDE it, where only terrain collision has jurisdiction — and must still
		// answer false to the gas-zone question everywhere.
		bool solids_inert  = true;
		bool classes_right = true;
		int  star_rows = 0, gas_rows = 0;
		for (int i = 0; i < BODIES_COUNT; i++) {
			const BodyDef *b = bodiesGet(i);
			if (!b)
				continue;

			const bool want_star = (i == BODY_SUN);
			const bool want_gas  = (i == BODY_JUPITER || i == BODY_SATURN);
			if (b->star != want_star || b->gas != want_gas)
				classes_right = false;
			if (b->star) star_rows++;
			if (b->gas)  gas_rows++;

			if (want_star || want_gas)
				continue;

			if (celestialRule(b, b->radius - 1.0) != CELEST_DEATH_NONE)
				solids_inert = false;
			if (celestialInGasCloud(b, b->radius + 1.0))
				solids_inert = false;
		}
		CHECK_TRUE("no solid row kills at its own surface, or has clouds", solids_inert);
		CHECK_TRUE("every row carries exactly the class P5 assigns it", classes_right);
		CHECK_EQ_INT("exactly one row is a star", star_rows, 1);
		CHECK_EQ_INT("exactly two rows are gas giants", gas_rows, 2);
	}

	printf("\n-- celestial (P5): the shipping giants --\n");

	{
		// The two real rows, checked through the same functions the device executes —
		// the point being that these are the TABLE's numbers, not a synthetic row this
		// file made up, so a typo in bodies.c shows up here and not in a playtest.
		const int giants[2] = { BODY_JUPITER, BODY_SATURN };

		for (int k = 0; k < 2; k++) {
			const BodyDef *g = bodiesGet(giants[k]);
			CHECK_TRUE("the giant row exists", g != NULL);
			if (!g)
				continue;

			// celestial_rules.h's contract for a gas row, item by item.
			CHECK_TRUE("it is gas-classed and not a star", g->gas && !g->star);
			CHECK_TRUE("its crush depth is a real radius", g->kill_radius > 0.0);
			CHECK_TRUE("its cloud tops are an altitude above the surface", g->cloud_top > 0.0);
			CHECK_TRUE("it declares an atmosphere", bodyHasAtmosphere(g));
			CHECK_TRUE("whose height reaches at least the cloud tops, so the "
			           "pass-through drag is craftbody.c's existing drag",
			           g->atmo_height >= g->cloud_top);
			CHECK_TRUE("and whose surface air is heavy enough to be felt",
			           g->atmo_rho0 > 10.0);

			// The three bands, on the row's own numbers rather than on constants
			// duplicated from bodies.c: above the tops is space, the tops down to the
			// crush depth is drag, below it is death.
			const double tops  = g->radius + g->cloud_top;
			const double crush = g->kill_radius;

			CHECK_EQ_INT("well above the cloud tops nothing happens",
			             (int)celestialRule(g, tops * 2.0), (int)CELEST_DEATH_NONE);
			CHECK_TRUE("and that is not the cloud band either",
			           !celestialInGasCloud(g, tops * 2.0));

			CHECK_EQ_INT("just inside the tops is drag, not death",
			             (int)celestialRule(g, tops - 1.0), (int)CELEST_DEATH_NONE);
			CHECK_TRUE("and it IS the cloud band", celestialInGasCloud(g, tops - 1.0));

			CHECK_EQ_INT("exactly ON the crush depth survives — strictly inside",
			             (int)celestialRule(g, crush), (int)CELEST_DEATH_NONE);
			CHECK_EQ_INT("one metre below it is CRUSH",
			             (int)celestialRule(g, crush - 1.0), (int)CELEST_DEATH_CRUSH);
			CHECK_TRUE("and the drag zone does not reach there — death outranks drag",
			           !celestialInGasCloud(g, crush - 1.0));
			CHECK_EQ_INT("at the very centre it is still CRUSH, not a landing",
			             (int)celestialRule(g, 0.0), (int)CELEST_DEATH_CRUSH);

			// A giant has no surface, so "crash into it" must be unreachable: the
			// crush sphere is the reference radius itself, which is what makes every
			// radius a lander could ever reach lethal before it is solid.
			CHECK_NEAR_D("the crush sphere IS the reference radius, as bodies.c writes it",
			             g->kill_radius, g->radius, 1e-9);

			// The words the mission log will print.
			CHECK_TRUE("and the reason reads as the spec words",
			           strcmp(celestialDeathText(celestialRule(g, crush - 1.0)),
			                  "CRUSHED IN THE ATMOSPHERE") == 0);
		}

		// Jupiter is the bigger of the two and Saturn the thinner-aired per metre, which
		// is the pair of facts that makes them feel like two places and not one.
		const BodyDef *j = bodiesGet(BODY_JUPITER);
		const BodyDef *s = bodiesGet(BODY_SATURN);
		CHECK_TRUE("Jupiter is the larger giant", j->radius > s->radius);
		CHECK_TRUE("Saturn's air is the more stretched out",
		           s->atmo_scale_height > j->atmo_scale_height);
		CHECK_TRUE("both giants dwarf Earth", j->radius > bodiesGet(BODY_EARTH)->radius * 10.0 &&
		                                      s->radius > bodiesGet(BODY_EARTH)->radius * 9.0);
		TEST_LOG("      (Jupiter: radius %.0f m, crush %.0f m, tops +%.0f m, rho0 %.1f)\n",
		         j->radius, j->kill_radius, j->cloud_top, j->atmo_rho0);
		TEST_LOG("      (Saturn:  radius %.0f m, crush %.0f m, tops +%.0f m, rho0 %.1f)\n",
		         s->radius, s->kill_radius, s->cloud_top, s->atmo_rho0);

		// The prediction the 1:20 scale rule makes, applied to the two new rows: lengths
		// divide by 20 and mu by 400, so a period divides by sqrt(20) = 4.4721. This is
		// the only check that can catch a mistyped semi-major axis — a wrong `a` still
		// builds, still orbits, and is simply the wrong planet in the wrong place. It
		// caught one while P5 was being written: 1,433,530,000 km is Saturn's MEAN
		// ORBITAL DISTANCE, not its semi-major axis, and it gave a year 0.7% long.
		//
		// The residual against the almanac is the same pair of causes test_bodies.c
		// documents for the Moon: the game's mu comes from a surface gravity rather than
		// from an ephemeris GM, and a patched conic has no barycentre, so the planet's
		// own mass is not in the two-body sum. Both are sub-0.2% here.
		System sys;
		CHECK_EQ_INT("the system builds with the giants in it",
		             bodiesBuild(&sys, 0.0), BODIES_COUNT);

		const double sqrt20 = sqrt(APSIS_SCALE);
		const double jyear  = orbitPeriod(&sys.bodies[BODY_JUPITER].orbit) / 86400.0;
		const double syear  = orbitPeriod(&sys.bodies[BODY_SATURN].orbit)  / 86400.0;

		CHECK_NEAR_D("Jupiter's year is the real 4332.59 days over sqrt(20)",
		             jyear, 4332.59 / sqrt20, 2.0);
		// Tolerances set from the MEASURED values (Jupiter 969.9 against 968.8, Saturn
		// 2406.2 against 2406.0) with roughly a factor of two of headroom, not chosen to
		// be comfortable: the mean-distance error above missed Saturn by 16 days, which
		// is sixteen times this band, so the check that caught it still would.
		CHECK_NEAR_D("Saturn's year is the real 10759.22 days over sqrt(20)",
		             syear, 10759.22 / sqrt20, 1.0);
		TEST_LOG("      (game years: Jupiter %.1f days, Saturn %.1f days)\n", jyear, syear);

		CHECK_TRUE("the giants orbit outside Mars, in order",
		           bodiesGet(BODY_MARS)->a    < bodiesGet(BODY_JUPITER)->a &&
		           bodiesGet(BODY_JUPITER)->a < bodiesGet(BODY_SATURN)->a);
		CHECK_TRUE("both orbits are closed",
		           orbitIsClosed(&sys.bodies[BODY_JUPITER].orbit) &&
		           orbitIsClosed(&sys.bodies[BODY_SATURN].orbit));

		// A giant's SOI has to clear its own crush sphere by a wide margin, or the patch
		// could never hand a craft to it and the row would be unreachable — the trap
		// Phobos falls into for real (test_bodies.c pins that as a fact, not a bug).
		CHECK_TRUE("Jupiter's SOI dwarfs its crush sphere",
		           sys.bodies[BODY_JUPITER].soi > j->kill_radius * 100.0);
		CHECK_TRUE("and Saturn's likewise",
		           sys.bodies[BODY_SATURN].soi > s->kill_radius * 100.0);
		TEST_LOG("      (SOI in body radii: Jupiter %.0f  Saturn %.0f)\n",
		         sys.bodies[BODY_JUPITER].soi / j->radius,
		         sys.bodies[BODY_SATURN].soi  / s->radius);
	}

	printf("\n-- celestial (P8): the Sun kill boundary --\n");

	{
		const double kr = sun->kill_radius;
		CHECK_EQ_INT("just inside the thermal radius is death",
		             (int)celestialRule(sun, kr - 1.0), (int)CELEST_DEATH_SOLAR);
		CHECK_EQ_INT("exactly ON the radius survives — the zone is strictly inside",
		             (int)celestialRule(sun, kr), (int)CELEST_DEATH_NONE);
		CHECK_EQ_INT("outside it, nothing happens",
		             (int)celestialRule(sun, kr * 2.0), (int)CELEST_DEATH_NONE);

		// The absent-convention case: a star row whose kill radius was never filled in
		// behaves like any inert body, the same way atmo_height == 0 means "no air".
		BodyDef cold_star    = solidRow();
		cold_star.star       = true;
		cold_star.kill_radius = 0.0;
		CHECK_EQ_INT("a star with no kill radius declared kills nothing",
		             (int)celestialRule(&cold_star, 0.0), (int)CELEST_DEATH_NONE);
	}

	{
		// THE RATE MATHS, argued from the constant the header publishes. Destruction is
		// the break cascade — one join per frame, sixty joins a second — so a craft of N
		// parts dies in N/60 s and the "~2 s regardless of shields" budget holds for
		// anything within 120 joins of gone. The format cap is CRAFT_PART_MAX = 160, so
		// the true worst case is 160 frames = 2.67 s: the "~" is doing honest work there,
		// and tightening it would mean raising 5.3's one-break-per-frame cap, which is
		// that phase's decision and not this rule's.
		CHECK_NEAR_F("the published budget is two seconds", CELEST_KILL_MAX_S, 2.0f, 0.0f);
		CHECK_TRUE("one join per frame clears the budget for 120 joins",
		           60.0 * (double)CELEST_KILL_MAX_S >= 120.0);
	}

	{
		// SHIELDS DO NOT APPLY, and the proof is cross-module: ten seconds of flight
		// through vacuum at reentry speed feeds the heat model zero drag power — there
		// is no air near a star to drag against, atmo_height is 0 — so it never fails,
		// while the celestial rule at the very same position answers death anyway.
		HeatState    hs  = { 0 };
		HeatPolicy   pol = heatingDefaultPolicy();
		HeatEvent    last = HEAT_NONE;
		for (int i = 0; i < 600; i++)
			last = heatingUpdate(&pol, &hs, 0.0f, 30000.0f, 8500.0f, DT);
		CHECK_EQ_INT("vacuum flight never trips the heat model", (int)last, (int)HEAT_NONE);
		CHECK_EQ_INT("while the rule at the same spot is unconditional",
		             (int)celestialRule(sun, sun->kill_radius * 0.5),
		             (int)CELEST_DEATH_SOLAR);
	}

	printf("\n-- celestial (P8): gas pass-through vs solid crash --\n");

	{
		const BodyDef gas = gasRow();

		CHECK_EQ_INT("below the crush depth is death by pressure",
		             (int)celestialRule(&gas, 1199.0), (int)CELEST_DEATH_CRUSH);
		CHECK_EQ_INT("ON the crush depth survives — strictly inside, like the star",
		             (int)celestialRule(&gas, 1200.0), (int)CELEST_DEATH_NONE);
		CHECK_EQ_INT("in the cloud band is drag, not death",
		             (int)celestialRule(&gas, 1300.0), (int)CELEST_DEATH_NONE);
		CHECK_EQ_INT("above the tops is clean space",
		             (int)celestialRule(&gas, 1600.0), (int)CELEST_DEATH_NONE);

		CHECK_TRUE("the cloud zone runs from the crush depth up to the tops",
		           celestialInGasCloud(&gas, 1300.0));
		CHECK_TRUE("it does not reach below the kill rule — death outranks drag",
		           !celestialInGasCloud(&gas, 1100.0));
		CHECK_TRUE("and stops at the tops",
		           !celestialInGasCloud(&gas, 1500.0));

		// Solid behaviour, unchanged: even AT the centre the rule defers to terrain
		// collision, which owned the question before this module existed.
		const BodyDef rock = solidRow();
		CHECK_EQ_INT("inside a solid body is still nobody's kill zone here",
		             (int)celestialRule(&rock, 0.0), (int)CELEST_DEATH_NONE);
		CHECK_TRUE("and a solid body never has clouds",
		           !celestialInGasCloud(&rock, 1000.0));

		// The documented tie-break: a row that were somehow both classes burns before
		// it crushes, burning being the more specific answer.
		BodyDef both     = gasRow();
		both.star        = true;
		CHECK_EQ_INT("star outranks gas where both apply",
		             (int)celestialRule(&both, 500.0), (int)CELEST_DEATH_SOLAR);
	}

	printf("\n-- celestial (P8): the mission-log death reasons --\n");

	{
		CHECK_TRUE("solar heat reads as the spec words",
		           strcmp(celestialDeathText(CELEST_DEATH_SOLAR), "SOLAR HEAT") == 0);
		CHECK_TRUE("crush reads as the spec words",
		           strcmp(celestialDeathText(CELEST_DEATH_CRUSH),
		                  "CRUSHED IN THE ATMOSPHERE") == 0);
		CHECK_TRUE("non-deaths read as unknown",
		           strcmp(celestialDeathText(CELEST_DEATH_NONE), "?") == 0);

		MissionLog m;
		missionInit(&m);

		// Deaths are events, not achievements: the SAME death can be logged twice and
		// both lines survive, while earned[] — the once-only table the score reads —
		// stays untouched.
		CHECK_TRUE("a solar death logs", missionLogDeath(&m, BODY_SUN,
		                                                 MISSION_DEATH_SOLAR, 10.0));
		CHECK_TRUE("and logging the same death again logs AGAIN",
		           missionLogDeath(&m, BODY_SUN, MISSION_DEATH_SOLAR, 20.0));
		CHECK_EQ_INT("both lines exist", m.total, 2);
		CHECK_EQ_INT("and nothing was scored", missionScore(&m), 0);
		CHECK_TRUE("nor earned", m.earned[BODY_SUN] == 0);

		const MissionEntry *e = missionRecent(&m, 0);
		CHECK_TRUE("the newest line carries the tag", e && e->flag == MISSION_DEATH_SOLAR);
		CHECK_TRUE("at the right place", e && e->body == BODY_SUN);
		CHECK_TRUE("at the right time", e && e->t == 20.0);

		// Rejections mirror missionEarn's: bad index, non-tag values, none of them
		// leave a line behind.
		const int total_was = m.total;
		CHECK_TRUE("body -1 is refused",
		           !missionLogDeath(&m, -1, MISSION_DEATH_SOLAR, 30.0));
		CHECK_TRUE("body past the table is refused",
		           !missionLogDeath(&m, BODIES_COUNT, MISSION_DEATH_SOLAR, 30.0));
		CHECK_TRUE("MISSION_DEATH_NONE is not a death",
		           !missionLogDeath(&m, BODY_SUN, MISSION_DEATH_NONE, 30.0));
		CHECK_TRUE("achievement bit patterns are not death tags",
		           !missionLogDeath(&m, BODY_SUN, (MissionDeath)0x04, 30.0));
		CHECK_TRUE("values past the tag range are refused too",
		           !missionLogDeath(&m, BODY_SUN, (MissionDeath)(MISSION_DEATH_CRUSH + 1),
		                        30.0));
		CHECK_EQ_INT("and the ring did not move", m.total, total_was);

		// The HUD flag string still shows four achievements and no letter for deaths:
		// a player reading "A-O-L-D" should never have to learn a fifth glyph for
		// something that scored nothing.
		char flags[MISSION_FLAG_COUNT + 1];
		missionFlagString(&m, BODY_SUN, flags);
		CHECK_TRUE("deaths print no achievement letter",
		           strcmp(flags, "----") == 0);
	}

	printf("\n-- celestial (P8): marker maths on a constructed ellipse --\n");

	{
		// Hand-built elements, so the known apses are closed-form numbers rather than
		// whatever the solver produced: a = 2e7 m, e = 0.4, argp = 1.1 rad.
		//   pe_r = a(1-e) = 12,000 km, pointing along argp;
		//   ap_r = a(1+e) = 28,000 km, pointing along argp + PI.
		const Orbit ell = {
			.mu = 9.95460945525e12, .a = 2.0e7, .e = 0.4,
			.argp = 1.1, .t0 = 0.0, .dir = 1
		};
		const double pe_r = 2.0e7 * (1.0 - 0.4);
		const double ap_r = 2.0e7 * (1.0 + 0.4);

		TrajMarkers m;
		trajMarkers(&ell, 0.7, 0.0, &m);   // soi_r = 0 disables the SOI half

		CHECK_TRUE("an ellipse has both apses", m.has_ap && m.has_pe);
		CHECK_NEAR_D("periapsis radius equals the known periapsis",
		             m.pe_r, orbitPeriapsis(&ell), 1e-6);
		CHECK_NEAR_D("apoapsis radius equals the known apoapsis",
		             m.ap_r, orbitApoapsis(&ell), 1e-6);
		CHECK_NEAR_D("and the periapsis is a(1-e)", m.pe_r, pe_r, 1e-6);
		CHECK_NEAR_D("with the apoapsis a(1+e)", m.ap_r, ap_r, 1e-6);

		wvec2 pe, ap;
		orbitStateAtTrue(&ell, 0.0, &pe, NULL);   // nu = 0
		orbitStateAtTrue(&ell, M_PI, &ap, NULL);  // nu = PI
		CHECK_NEAR_D("the Pe marker IS the state at nu = 0", m.pe.x, pe.x, 1e-6);
		CHECK_NEAR_D("(y)", m.pe.y, pe.y, 1e-6);
		CHECK_NEAR_D("the Ap marker IS the state at nu = PI", m.ap.x, ap.x, 1e-6);
		CHECK_NEAR_D("(y)", m.ap.y, ap.y, 1e-6);

		// Direction, not just magnitude: nu = 0 lies along argp, nu = PI opposite it.
		CHECK_NEAR_D("Pe points along argp (x)", m.pe.x,
		             pe_r * cos(ell.argp), 1e-6);
		CHECK_NEAR_D("(y)", m.pe.y, pe_r * sin(ell.argp), 1e-6);
		CHECK_NEAR_D("Ap points along argp + PI (x)", m.ap.x,
		             -ap_r * cos(ell.argp), 1e-6);
		CHECK_NEAR_D("(y)", m.ap.y, -ap_r * sin(ell.argp), 1e-6);
	}

	printf("\n-- celestial (P8): an escape has no apoapsis --\n");

	{
		// Hyperbola: a negative, e > 1, p = a(1-e^2) still positive. There is a
		// periapsis — every conic passes closest approach once — and there is no
		// apoapsis to mark, which is exactly what SFS shows.
		const Orbit hyp = {
			.mu = 9.95460945525e12, .a = -5.0e6, .e = 1.3,
			.argp = 0.4, .t0 = 0.0, .dir = 1
		};

		TrajMarkers m;
		trajMarkers(&hyp, 0.0, 0.0, &m);
		CHECK_TRUE("no apoapsis on an open conic", !m.has_ap);
		CHECK_TRUE("but still a periapsis", m.has_pe);
		CHECK_NEAR_D("at a(1-e), positive despite negative a",
		             m.pe_r, 1.5e6, 1e-6);
	}

	printf("\n-- celestial (P8): the SOI hand-off crossing --\n");

	{
		// Same ellipse: p = a(1-e^2) = 16.8e6, so against a sphere of r = 20e6,
		// cos(nu*) = (p/r - 1)/e = -0.4 and the crossings sit at nu* = ±acos(-0.4).
		const Orbit ell = {
			.mu = 9.95460945525e12, .a = 2.0e7, .e = 0.4,
			.argp = 1.1, .t0 = 0.0, .dir = 1
		};
		const double soi  = 2.0e7;
		const double nu_x = acos((orbitSemiLatus(&ell) / soi - 1.0) / ell.e);

		TrajMarkers out;

		// Outbound from periapsis (nu_now = 0): the first boundary ahead is at +nu_x,
		// where dr/dnu > 0 — leaving through the sphere, so the patch hands the craft
		// to the PARENT's frame there.
		trajMarkers(&ell, 0.0, soi, &out);
		CHECK_EQ_INT("outbound crosses outward", (int)out.soi, (int)TRAJ_SOI_EXIT);
		CHECK_NEAR_D("at the boundary itself", wvLen(out.soi_pt), soi, 1e-3);
		CHECK_NEAR_D("along argp + nu* (x)", out.soi_pt.x,
		             soi * cos(ell.argp + nu_x), 1e-3);
		CHECK_NEAR_D("(y)", out.soi_pt.y, soi * sin(ell.argp + nu_x), 1e-3);

		// Inbound from just past apoapsis (nu_now = PI): the next crossing is the
		// mirrored solution, dr/dnu < 0 — falling back INTO the sphere from outside,
		// the one-frame warp overshoot case the header describes.
		trajMarkers(&ell, M_PI, soi, &out);
		CHECK_EQ_INT("inbound crosses inward", (int)out.soi, (int)TRAJ_SOI_ENTER);
		CHECK_NEAR_D("again exactly at the boundary", wvLen(out.soi_pt), soi, 1e-3);

		// An orbit entirely inside the sphere never marks: most flying in the game.
		trajMarkers(&ell, 0.0, 5.0e7, &out);
		CHECK_EQ_INT("a wholly interior conic has no hand-off",
		             (int)out.soi, (int)TRAJ_SOI_NONE);

		// The root's own unbounded sphere (soi.h gives it HUGE_VAL) cannot be crossed.
		trajMarkers(&ell, 0.0, HUGE_VAL, &out);
		CHECK_EQ_INT("an infinite sphere has no boundary to mark",
		             (int)out.soi, (int)TRAJ_SOI_NONE);

		// And a near-circular orbit takes the e ~ 0 guard rather than dividing by it.
		const Orbit circ = { .mu = 1.0e12, .a = 1.0e7, .e = 1e-12,
			                 .argp = 0.0, .t0 = 0.0, .dir = 1 };
		trajMarkers(&circ, 0.0, 2.0e7, &out);
		CHECK_EQ_INT("a circular conic inside the sphere marks nothing",
		             (int)out.soi, (int)TRAJ_SOI_NONE);
	}

	printf("\n-- celestial (P8): death lines survive the world save --\n");

	{
		static char buf[WORLDSAVE_MAX_BYTES];

		WorldSave w;
		Craft     c;
		worldSaveClear(&w);              // empty world: no bodies, active -1
		craftInit(&c, &s_table);         // no parts either

		missionInit(&w.mission);
		CHECK_TRUE("(setup) an achievement earns first",
		           missionEarn(&w.mission, BODY_EARTH, MISSION_ARRIVED, 100.0));
		CHECK_TRUE("(setup) a solar death logs",
		           missionLogDeath(&w.mission, BODY_SUN, MISSION_DEATH_SOLAR, 500.25));
		// A crush line at the body that can actually produce one. It is also the first
		// mission-log index past the eight the format shipped with, so this doubles as
		// the check that an index the OLD save format could not express survives the
		// round trip through the new one.
		CHECK_TRUE("(setup) a crush death logs",
		           missionLogDeath(&w.mission, BODY_JUPITER, MISSION_DEATH_CRUSH, 750.125));

		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("the world serialises", n > 0);

		WorldSave w2;
		Craft     c2;
		memset(&w2, 0xAB, sizeof w2);
		memset(&c2, 0xAB, sizeof c2);
		WorldSaveError err;
		const bool ok = worldSaveParse(&w2, &c2, &s_table, buf, (size_t)n, &err);
		if (!ok)
			printf("      parse error, line %d: %s\n", err.line, err.msg);
		CHECK_TRUE("and parses back", ok);
		if (!ok)
			return;

		CHECK_EQ_INT("all three ring entries came back", w2.mission.total, 3);

		const MissionEntry *d0 = missionRecent(&w2.mission, 0);
		CHECK_TRUE("newest is the crush death", d0 && d0->flag == MISSION_DEATH_CRUSH);
		CHECK_TRUE("at Jupiter", d0 && d0->body == BODY_JUPITER);
		CHECK_TRUE("to the exact time written", d0 && d0->t == 750.125);

		const MissionEntry *d1 = missionRecent(&w2.mission, 1);
		CHECK_TRUE("then the solar death", d1 && d1->flag == MISSION_DEATH_SOLAR);
		CHECK_TRUE("at the Sun", d1 && d1->body == BODY_SUN);
		CHECK_TRUE("to the exact time written", d1 && d1->t == 500.25);

		const MissionEntry *d2 = missionRecent(&w2.mission, 2);
		CHECK_TRUE("then the achievement", d2 && d2->flag == MISSION_ARRIVED);

		CHECK_TRUE("earned[] carried across untouched",
		           (w2.mission.earned[BODY_EARTH] & MISSION_ARRIVED) != 0);
		CHECK_EQ_INT("and deaths still score nothing", missionScore(&w2.mission), 1);
	}
}
