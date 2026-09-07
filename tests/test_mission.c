// APSIS host tests — sim/mission (Phase 8.5): per-body achievements and the log ring.
//
// Three things here cannot be checked by eye and are therefore tested hardest.
//
// The first is EARN-ONCE. `missionEarn`'s return value is the caller's "tell the player",
// and world.c drives it every frame from inside the flight loop — so if it ever returned
// true twice, a craft parked on the Moon would announce the landing sixty times a second
// and fill the sixteen-line ring with one event. The test therefore hammers it, not just
// calls it twice.
//
// The second is that the TABLE and the LOG cannot disagree. Every earn is checked from
// both sides in the same breath: the flag is set AND a matching entry appeared.
//
// The third is the ring's read-back, because it is the one piece of arithmetic in the
// file. A ring that is not yet full and a ring that has wrapped index differently, and
// getting it wrong does not crash — it silently hands out zeroed entries, which read as
// real events at the Sun at t = 0. So the empty case, the partial case, the exactly-full
// case and the wrapped case are all pinned.

#include <string.h>

#include "test.h"

#include "sim/mission.h"

void test_mission(void);

// ---------------------------------------------------------------------------------------

static void test_empty(void)
{
	MissionLog m;
	memset(&m, 0xAB, sizeof(m));   // deliberate garbage: init must not merely "mostly" clear
	missionInit(&m);

	CHECK_EQ_INT("empty log scores zero", missionScore(&m), 0);
	CHECK_EQ_INT("empty log has visited no bodies", missionBodiesVisited(&m), 0);
	CHECK_EQ_INT("empty log has no entries", m.total, 0);
	CHECK_TRUE("empty log has no most-recent entry", missionRecent(&m, 0) == NULL);
	CHECK_TRUE("empty log has no arrival at Earth", !missionHas(&m, BODY_EARTH, MISSION_ARRIVED));
	CHECK_TRUE("empty log is not a flyby of Earth", !missionFlyby(&m, BODY_EARTH));

	char s[MISSION_FLAG_COUNT + 1];
	missionFlagString(&m, BODY_EARTH, s);
	CHECK_TRUE("empty log's flag string is all dashes", strcmp(s, "----") == 0);
}

static void test_earn_once(void)
{
	MissionLog m;
	missionInit(&m);

	CHECK_TRUE("first arrival at the Moon is earned",
	           missionEarn(&m, BODY_MOON, MISSION_ARRIVED, 100.0));
	CHECK_TRUE("the flag is now set", missionHas(&m, BODY_MOON, MISSION_ARRIVED));
	CHECK_EQ_INT("and it wrote exactly one log entry", m.total, 1);

	// world.c drives this from the flight loop, so it really is called every frame. One
	// assertion for the whole hammer, because 240 PASS lines would bury the suite.
	bool everEarnedAgain = false;
	for (int i = 0; i < 240; i++)
		if (missionEarn(&m, BODY_MOON, MISSION_ARRIVED, 101.0 + i))
			everEarnedAgain = true;
	CHECK_TRUE("240 further frames of the same arrival earn nothing", !everEarnedAgain);
	CHECK_EQ_INT("and the log still holds one entry", m.total, 1);

	const MissionEntry *e = missionRecent(&m, 0);
	CHECK_TRUE("the entry exists", e != NULL);
	if (e) {
		CHECK_EQ_INT("the entry names the Moon", e->body, BODY_MOON);
		CHECK_EQ_INT("the entry names the arrival flag", e->flag, MISSION_ARRIVED);
		CHECK_NEAR_D("the entry keeps the FIRST time, not the last", e->t, 100.0, 1e-9);
	}

	// A different flag at the same body is a different achievement.
	CHECK_TRUE("orbiting the Moon is a separate earn",
	           missionEarn(&m, BODY_MOON, MISSION_ORBIT, 200.0));
	CHECK_EQ_INT("two entries now", m.total, 2);
	CHECK_EQ_INT("the Moon scores two", missionBodyScore(&m, BODY_MOON), 2);

	// The same flag at a different body likewise.
	CHECK_TRUE("arriving at Mars is a separate earn",
	           missionEarn(&m, BODY_MARS, MISSION_ARRIVED, 300.0));
	CHECK_EQ_INT("Mars scores one", missionBodyScore(&m, BODY_MARS), 1);
	CHECK_EQ_INT("total score is three", missionScore(&m), 3);
	CHECK_EQ_INT("two bodies visited", missionBodiesVisited(&m), 2);
	CHECK_TRUE("arriving at Mars did not touch the Moon's record",
	           missionHas(&m, BODY_MOON, MISSION_ARRIVED) &&
	           missionHas(&m, BODY_MOON, MISSION_ORBIT));
}

// The two call sites in world.c pass a body index that came out of an SOI hand-off, which
// is exactly the kind of place a -1 arrives from.
static void test_rejects_bad_input(void)
{
	MissionLog m;
	missionInit(&m);

	CHECK_TRUE("a negative body is refused", !missionEarn(&m, -1, MISSION_ARRIVED, 1.0));
	CHECK_TRUE("a body past the table is refused",
	           !missionEarn(&m, BODIES_COUNT, MISSION_ARRIVED, 1.0));
	CHECK_TRUE("a body far past the table is refused",
	           !missionEarn(&m, 9999, MISSION_ARRIVED, 1.0));
	CHECK_EQ_INT("no bad body wrote a log entry", m.total, 0);

	CHECK_TRUE("a zero flag is refused",
	           !missionEarn(&m, BODY_EARTH, (MissionFlag)0, 1.0));
	CHECK_TRUE("two flags at once are refused",
	           !missionEarn(&m, BODY_EARTH, (MissionFlag)(MISSION_ARRIVED | MISSION_ORBIT), 1.0));
	CHECK_TRUE("every flag at once is refused",
	           !missionEarn(&m, BODY_EARTH, (MissionFlag)MISSION_ALL, 1.0));
	CHECK_TRUE("an unknown bit is refused",
	           !missionEarn(&m, BODY_EARTH, (MissionFlag)(1 << 6), 1.0));
	CHECK_EQ_INT("no bad flag wrote a log entry", m.total, 0);
	CHECK_EQ_INT("and nothing was scored", missionScore(&m), 0);

	// A NULL log is what a caller holds before the world is built.
	CHECK_TRUE("a NULL log earns nothing", !missionEarn(NULL, BODY_EARTH, MISSION_ARRIVED, 1.0));
	CHECK_TRUE("a NULL log has nothing", !missionHas(NULL, BODY_EARTH, MISSION_ARRIVED));
	CHECK_EQ_INT("a NULL log scores zero", missionScore(NULL), 0);
	CHECK_TRUE("a NULL log has no recent entry", missionRecent(NULL, 0) == NULL);
	// SMOKE TEST, not a falsifiable check: missionInit(MissionLog *m) takes exactly one
	// pointer, it is what is NULL here, and the function's whole body is `if (!m)
	// return; memset(m, 0, sizeof(*m));` (source/sim/mission.c). There is no other
	// pointer, return value, or static/global state left behind for a later CHECK to
	// read — the call either returns having touched nothing, or it crashes, and a
	// literal argument cannot turn a crash into a red CHECK line (the process would be
	// gone before the next line ran). This line exists to exercise the call site and to
	// record why a smarter literal was deliberately not written here.
	missionInit(NULL);   // must not fault
	CHECK_TRUE("missionInit(NULL) is survivable (smoke test — see comment above)", true);
}

// Reading backwards is the whole point of the ring, and it is the only arithmetic here.
static void test_ring_read_back(void)
{
	static const MissionFlag order[MISSION_FLAG_COUNT] = {
		MISSION_ARRIVED, MISSION_ORBIT, MISSION_LANDED, MISSION_LEFT
	};

	// --- partial: three entries in a sixteen-slot ring ---------------------------------
	{
		MissionLog m;
		missionInit(&m);
		missionEarn(&m, BODY_EARTH,  MISSION_ARRIVED, 10.0);
		missionEarn(&m, BODY_EARTH,  MISSION_ORBIT,   20.0);
		missionEarn(&m, BODY_EARTH,  MISSION_LEFT,    30.0);

		const MissionEntry *e0 = missionRecent(&m, 0);
		const MissionEntry *e2 = missionRecent(&m, 2);
		CHECK_TRUE("newest of three is the third", e0 && e0->t == 30.0);
		CHECK_TRUE("oldest of three is the first", e2 && e2->t == 10.0);

		// The one that matters: without the `have` clamp this returns a zeroed entry that
		// reads as a real event at the Sun at t = 0.
		CHECK_TRUE("a fourth read past three entries is NULL", missionRecent(&m, 3) == NULL);
		CHECK_TRUE("a read at the ring's capacity is NULL",
		           missionRecent(&m, MISSION_LOG_MAX - 1) == NULL);
		CHECK_TRUE("a read past the ring's capacity is NULL",
		           missionRecent(&m, MISSION_LOG_MAX) == NULL);
		CHECK_TRUE("a negative read is NULL", missionRecent(&m, -1) == NULL);
	}

	// --- exactly full: sixteen entries, nothing dropped --------------------------------
	{
		MissionLog m;
		missionInit(&m);
		int n = 0;
		for (int b = 0; b < 4; b++)
			for (int f = 0; f < MISSION_FLAG_COUNT; f++)
				missionEarn(&m, b, order[f], (double)(n++));
		CHECK_EQ_INT("sixteen earns fill the ring exactly", m.total, MISSION_LOG_MAX);

		const MissionEntry *newest = missionRecent(&m, 0);
		const MissionEntry *oldest = missionRecent(&m, MISSION_LOG_MAX - 1);
		CHECK_TRUE("newest of a full ring is entry 15", newest && newest->t == 15.0);
		CHECK_TRUE("oldest of a full ring is entry 0", oldest && oldest->t == 0.0);
		CHECK_TRUE("one past a full ring is NULL", missionRecent(&m, MISSION_LOG_MAX) == NULL);
	}

	// --- wrapped: twenty earns through a sixteen-slot ring -----------------------------
	{
		MissionLog m;
		missionInit(&m);
		int n = 0;
		for (int b = 0; b < 5; b++)
			for (int f = 0; f < MISSION_FLAG_COUNT; f++)
				missionEarn(&m, b, order[f], (double)(n++));

		CHECK_EQ_INT("total counts every earn ever, not the ring's size", m.total, 20);
		CHECK_EQ_INT("head wrapped to four", m.head, 4);

		// Reading back must be contiguous and in order across the wrap seam, which sits
		// between back=3 (t=16, slot 0) and back=4 (t=15, slot 15).
		bool ordered = true;
		for (int back = 0; back < MISSION_LOG_MAX; back++) {
			const MissionEntry *e = missionRecent(&m, back);
			if (!e || e->t != (double)(19 - back))
				ordered = false;
		}
		CHECK_TRUE("all sixteen surviving entries read back in order across the wrap", ordered);

		CHECK_TRUE("the four oldest earns were dropped, not returned",
		           missionRecent(&m, MISSION_LOG_MAX) == NULL);

		// The TABLE is not a ring: dropping log lines must not drop achievements.
		CHECK_EQ_INT("every one of the twenty achievements survives in the table",
		             missionScore(&m), 20);
		CHECK_EQ_INT("five bodies visited", missionBodiesVisited(&m), 5);
		CHECK_TRUE("the very first achievement, whose log line was dropped, is still earned",
		           missionHas(&m, 0, MISSION_ARRIVED));
	}
}

// A flyby is derived, so the derivation is what needs pinning — in particular that it goes
// false again the moment the craft does something better than fly past.
static void test_flyby_is_derived(void)
{
	MissionLog m;
	missionInit(&m);

	missionEarn(&m, BODY_VENUS, MISSION_ARRIVED, 1.0);
	CHECK_TRUE("arriving alone is not a flyby", !missionFlyby(&m, BODY_VENUS));

	missionEarn(&m, BODY_VENUS, MISSION_LEFT, 2.0);
	CHECK_TRUE("arrived and left with nothing between IS a flyby",
	           missionFlyby(&m, BODY_VENUS));

	missionEarn(&m, BODY_VENUS, MISSION_ORBIT, 3.0);
	CHECK_TRUE("having orbited, it is no longer a flyby", !missionFlyby(&m, BODY_VENUS));

	// Landing without orbiting — a direct descent — must also cancel it.
	MissionLog d;
	missionInit(&d);
	missionEarn(&d, BODY_MOON, MISSION_ARRIVED, 1.0);
	missionEarn(&d, BODY_MOON, MISSION_LEFT,    2.0);
	CHECK_TRUE("the direct-descent case starts as a flyby", missionFlyby(&d, BODY_MOON));
	missionEarn(&d, BODY_MOON, MISSION_LANDED, 3.0);
	CHECK_TRUE("having landed, it is no longer a flyby", !missionFlyby(&d, BODY_MOON));

	CHECK_TRUE("a body never visited is not a flyby", !missionFlyby(&m, BODY_PHOBOS));
	CHECK_TRUE("an out-of-range body is not a flyby", !missionFlyby(&m, BODIES_COUNT));
}

static void test_flag_strings(void)
{
	CHECK_EQ_INT("arrived reads A", missionFlagChar(MISSION_ARRIVED), 'A');
	CHECK_EQ_INT("orbit reads O",   missionFlagChar(MISSION_ORBIT),   'O');
	CHECK_EQ_INT("landed reads L",  missionFlagChar(MISSION_LANDED),  'L');
	CHECK_EQ_INT("left reads D",    missionFlagChar(MISSION_LEFT),    'D');
	CHECK_EQ_INT("two flags at once read ?",
	             missionFlagChar((MissionFlag)(MISSION_ARRIVED | MISSION_ORBIT)), '?');
	CHECK_EQ_INT("a zero flag reads ?", missionFlagChar((MissionFlag)0), '?');

	MissionLog m;
	missionInit(&m);
	char s[MISSION_FLAG_COUNT + 1];

	missionFlagString(&m, BODY_EARTH, s);
	CHECK_TRUE("nothing earned reads ----", strcmp(s, "----") == 0);

	missionEarn(&m, BODY_EARTH, MISSION_ORBIT, 1.0);
	missionFlagString(&m, BODY_EARTH, s);
	CHECK_TRUE("orbit alone holds its column", strcmp(s, "-O--") == 0);

	missionEarn(&m, BODY_EARTH, MISSION_ARRIVED, 2.0);
	missionEarn(&m, BODY_EARTH, MISSION_LANDED,  3.0);
	missionEarn(&m, BODY_EARTH, MISSION_LEFT,    4.0);
	missionFlagString(&m, BODY_EARTH, s);
	CHECK_TRUE("a perfect body reads AOLD", strcmp(s, "AOLD") == 0);
	CHECK_EQ_INT("a perfect body scores every flag",
	             missionBodyScore(&m, BODY_EARTH), MISSION_FLAG_COUNT);

	// The caller is a printf and has nothing useful to do with a failure.
	missionFlagString(&m, BODIES_COUNT, s);
	CHECK_TRUE("an out-of-range body reads ---- rather than refusing",
	           strcmp(s, "----") == 0);
	missionFlagString(NULL, BODY_EARTH, s);
	CHECK_TRUE("a NULL log reads ----", strcmp(s, "----") == 0);
}

// The HUD prints missionScore() against a fixed ceiling, so the ceiling has to be right.
static void test_perfect_game(void)
{
	static const MissionFlag order[MISSION_FLAG_COUNT] = {
		MISSION_ARRIVED, MISSION_ORBIT, MISSION_LANDED, MISSION_LEFT
	};
	MissionLog m;
	missionInit(&m);
	for (int b = 0; b < BODIES_COUNT; b++)
		for (int f = 0; f < MISSION_FLAG_COUNT; f++)
			missionEarn(&m, b, order[f], 1.0);

	CHECK_EQ_INT("a perfect game scores bodies times flags",
	             missionScore(&m), BODIES_COUNT * MISSION_FLAG_COUNT);
	// 40 since P5 added Jupiter and Saturn — ten bodies times four flags. The literal is
	// deliberate and has to be hand-edited whenever the table grows: worldMissionMax()
	// derives the HUD's ceiling from BODIES_COUNT so nothing can DRIFT, but a body added
	// without anyone noticing the perfect score moved is exactly what this line catches.
	CHECK_EQ_INT("which is the ceiling the HUD prints", missionScore(&m), 40);
	CHECK_EQ_INT("every body visited", missionBodiesVisited(&m), BODIES_COUNT);
	CHECK_TRUE("a perfect game is not a flyby of anything",
	           !missionFlyby(&m, BODY_SUN) && !missionFlyby(&m, BODY_DEIMOS));
}

void test_mission(void)
{
	TEST_LOG("\n-- sim/mission (8.5) --\n");
	test_empty();
	test_earn_once();
	test_rejects_bad_input();
	test_ring_read_back();
	test_flyby_is_derived();
	test_flag_strings();
	test_perfect_game();
}
