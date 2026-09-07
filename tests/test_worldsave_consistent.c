// APSIS host tests — sim/worldsave.c's consistent() (Phase 8.6, this audit pass).
//
// A companion to test_worldsave.c's testWriteValidatesInput/testWriteRefusesNonFinite, in
// their exact style, for the three cross-field/bounds checks this pass added to consistent():
//
//   - rails.orbit.dir must be +1 or -1 (orbit.h's whole documented domain for the field);
//     nothing checked it before, on either the write side (consistent()) or the read side
//     (the parser's `rails` case is a bare FIELD_I with no range test).
//   - mission.entry[i].body/flag must be exactly what the parser's own KEY_MLOG case demands
//     (body < BODIES_COUNT; flag either an achievement mask or one MISSION_DEATH_* tag) —
//     consistent() previously checked only entry[i].t.
//   - mission.earned[b] must be <= MISSION_ALL, matching the parser's own KEY_MISSION case —
//     consistent() previously did not look at earned[] at all.
//
// Same reasoning as test_worldsave.c's testWriteRefusesNonFinite: `w->mission` reaches
// worldSaveWrite as a raw copy of scene/world.c's live `s_mission`, never through the
// parser's own line-level checks, so consistent() is the only thing standing between a bad
// in-memory value and a save file the NEXT load refuses to open.
//
// A separate file, not an addition to test_worldsave.c, per this session's own file-ownership
// rule — nobody else needed to touch this one.

#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "sim/bodies.h"
#include "sim/craft.h"
#include "sim/craftfile.h"
#include "sim/mission.h"
#include "sim/part.h"
#include "sim/worldsave.h"

static PartTable s_table;

// A small helper, distinct from test_worldsave.c's buildGoodWorld: this suite only needs one
// body with a real (if arbitrary) on-rails orbit, so mutating rails.orbit.dir means something,
// plus one populated mission log entry and one earned[] byte to mutate.
static void buildGood(WorldSave *w, Craft *c)
{
	worldSaveClear(w);

	w->body_count = 1;
	w->active     = 0;

	WorldSaveBody b0 = (WorldSaveBody){0};
	b0.group = 0;
	b0.age   = 1;
	b0.rails.on         = true;
	b0.rails.orbit.mu   = 3.986e14;
	b0.rails.orbit.a    = 6771000.0;
	b0.rails.orbit.e    = 0.1;
	b0.rails.orbit.argp = 0.5;
	b0.rails.orbit.t0   = 0.0;
	b0.rails.orbit.dir  = 1;    // the valid control value this whole file mutates away from
	b0.rails.t_cap      = 0.0;
	w->body[0] = b0;

	missionInit(&w->mission);
	missionEarn(&w->mission, BODY_EARTH, MISSION_ARRIVED, 10.0);

	craftInit(c, &s_table);
	craftSetRoot(c, "tank_small");
}

// ---------------------------------------------------------------------------------------
// 1. rails.orbit.dir has exactly two legal values.
// ---------------------------------------------------------------------------------------

static void testOrbitDirRange(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave good;
	Craft c;
	buildGood(&good, &c);
	CHECK_TRUE("(setup) the baseline world is itself valid to write",
	           worldSaveWrite(&good, &c, buf, sizeof buf) > 0);

	// Positive controls: both documented legal values still write. Without these, a fix that
	// simply refused everything would pass every rejection case below by luck.
	{
		WorldSave w = good;
		w.body[0].rails.orbit.dir = 1;
		CHECK_TRUE("dir == +1 (counter-clockwise) is still accepted",
		           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);
	}
	{
		WorldSave w = good;
		w.body[0].rails.orbit.dir = -1;
		CHECK_TRUE("dir == -1 (clockwise) is still accepted",
		           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);
	}

	// Every other int value is refused. 0 and 2 are the two nearest wrong answers a stray
	// increment/decrement or an uninitialised field would actually produce; 47 and INT_MIN are
	// arbitrary garbage, standing in for a genuinely corrupted field.
	{
		WorldSave w = good;
		w.body[0].rails.orbit.dir = 0;
		CHECK_EQ_INT("dir == 0 is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].rails.orbit.dir = 2;
		CHECK_EQ_INT("dir == 2 is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].rails.orbit.dir = 47;
		CHECK_EQ_INT("dir == 47 (garbage) is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].rails.orbit.dir = -2147483647 - 1; // INT_MIN, spelled out: no <limits.h> here
		CHECK_EQ_INT("dir == INT_MIN is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}

	// OFF rails, dir is NOT checked, and must not be: RailsState documents the orbit as
	// "valid only while `on`", nothing ever reads dir before the next railsCapture
	// overwrites it wholesale, and test_worldsave.c's own buildGoodWorld carries two
	// off-rails bodies with a zeroed (never-captured) dir — exactly the case an
	// unconditional check would break. This is the control that catches a regression
	// back to that first, over-eager version of the fix.
	{
		WorldSave w = good;
		w.body[0].rails.on        = false;
		w.body[0].rails.orbit.dir = 0;
		CHECK_TRUE("dir == 0 is accepted when the body is off rails",
		           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);
	}
	{
		WorldSave w = good;
		w.body[0].rails.on        = false;
		w.body[0].rails.orbit.dir = 47;
		CHECK_TRUE("dir == 47 (garbage) is accepted when the body is off rails",
		           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);
	}
}

// ---------------------------------------------------------------------------------------
// 2. mission.entry[].body and .flag are held to the parser's own KEY_MLOG test.
// ---------------------------------------------------------------------------------------

static void testMissionEntryRange(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave good;
	Craft c;
	buildGood(&good, &c);
	CHECK_TRUE("(setup) the baseline world is itself valid to write",
	           worldSaveWrite(&good, &c, buf, sizeof buf) > 0);

	// Positive control: a death tag, the other half of the flag test's legal range, still
	// writes. missionEarn only ever produces achievement bits, so this is the one legal value
	// a normal call graph cannot already be relied on to exercise.
	{
		WorldSave w = good;
		w.mission.entry[0].body = BODY_EARTH;
		w.mission.entry[0].flag = MISSION_DEATH_SOLAR;
		CHECK_TRUE("a death-tag ring entry is still accepted",
		           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);
	}

	{
		WorldSave w = good;
		w.mission.entry[0].body = BODIES_COUNT; // one past the table, same shape as the
		                                         // existing "primary >= BODIES_COUNT" case
		CHECK_EQ_INT("a mission entry body >= BODIES_COUNT is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		// Between MISSION_ALL (0x0F) and MISSION_DEATH_SOLAR (0x10) there is no gap, so the
		// nearest genuinely illegal value is one past MISSION_DEATH_CRUSH (0x11).
		WorldSave w = good;
		w.mission.entry[0].flag = MISSION_DEATH_CRUSH + 1;
		CHECK_EQ_INT("a mission entry flag past every known tag is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		// Every ring slot is written unconditionally, not just the ones head/total say are
		// live (see worldSaveWrite and the isfinite sweep beside this new check) — slot 15 is
		// not one buildGood touched, which is exactly the slot a "only check the used
		// entries" fix would miss.
		WorldSave w = good;
		w.mission.entry[15].body = BODIES_COUNT;
		CHECK_EQ_INT("an out-of-range body in an UNUSED ring slot is still refused",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
}

// ---------------------------------------------------------------------------------------
// 3. mission.earned[] is held to the parser's own KEY_MISSION test.
// ---------------------------------------------------------------------------------------

static void testMissionEarnedRange(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave good;
	Craft c;
	buildGood(&good, &c);
	CHECK_TRUE("(setup) the baseline world is itself valid to write",
	           worldSaveWrite(&good, &c, buf, sizeof buf) > 0);

	// Positive control: the perfect score at one body, MISSION_ALL itself, still writes.
	{
		WorldSave w = good;
		w.mission.earned[BODY_MARS] = MISSION_ALL;
		CHECK_TRUE("earned[] == MISSION_ALL (every flag) is still accepted",
		           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);
	}
	{
		WorldSave w = good;
		w.mission.earned[BODY_MARS] = MISSION_ALL + 1;
		CHECK_EQ_INT("earned[] one past MISSION_ALL is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.mission.earned[BODY_MOON] = 0xFF;
		CHECK_EQ_INT("earned[] == 0xFF (garbage) is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
}

// ---------------------------------------------------------------------------------------

void test_worldsave_consistent(void);

void test_worldsave_consistent(void)
{
	printf("\n-- world save consistent() cross-field checks (this audit pass) --\n");

	{
		size_t len = 0;
		FILE *f = fopen("data/parts.txt", "rb");
		CHECK_TRUE("data/parts.txt is readable", f != NULL);
		if (!f)
			return;
		fseek(f, 0, SEEK_END);
		const long n = ftell(f);
		fseek(f, 0, SEEK_SET);
		char *text = (n > 0) ? (char *)malloc((size_t)n + 1) : NULL;
		CHECK_TRUE("(setup) parts.txt buffer allocated", text != NULL);
		if (!text) {
			fclose(f);
			return;
		}
		len = fread(text, 1, (size_t)n, f);
		fclose(f);
		text[len] = '\0';

		PartParseError err;
		const bool ok = partTableParse(&s_table, text, len, &err);
		if (!ok)
			printf("      parse error, line %d: %s\n", err.line, err.msg);
		free(text);
		CHECK_TRUE("data/parts.txt parses", ok);
		if (!ok)
			return;
	}

	testOrbitDirRange();
	testMissionEntryRange();
	testMissionEarnedRange();
}
