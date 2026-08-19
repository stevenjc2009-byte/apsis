// APSIS — the stage sequence and its merge links (Phase 7.3). See source/sim/stagelist.h
// for what each function promises; this file checks the promise.
//
// Every craft is built from the four real parts in data/parts.txt through craftAttach, so
// a decoupler that stopped being a decoupler in the data file would fail here exactly as
// it would in the game.
//
// THE ONE CHECK THAT MATTERS MOST is `stageListBuild agrees with stagingNext`: the panel
// on screen and the stage button in flight must never disagree about what fires next, and
// they are two different pieces of code reading the same graph. That test fires the craft
// for real, one stage at a time, and compares the sequence against the one derived without
// firing anything.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/staging.h"
#include "sim/stagelist.h"
#include "test.h"

static char *readWholeFile(const char *path, size_t *out_len)
{
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	const long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = (char *)malloc((size_t)n + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	const size_t got = fread(buf, 1, (size_t)n, f);
	fclose(f);
	buf[got] = '\0';
	*out_len = got;
	return buf;
}

static PartTable s_table;

// A two-separation stack, bottom to top as it flies:
//
//   slot 4  engine_small     (0, -5.25)   \  stage 0 — the bottom stage
//   slot 3  decoupler_small  (0, -4.25)   /
//   slot 2  tank_small       (0, -2.0)    \  stage 1
//   slot 1  decoupler_small  (0,  0.25)   /   (the decoupler leaves WITH what it drops)
//   slot 0  tank_small       (0,  0)          stage 2 — what is left
//
// Built downward from a tank root, so `parent` always points at the part above and depth
// along the parent chain IS distance down the stack, which is the thing the fire order is
// read out of.
static void buildTwoStage(Craft *c)
{
	craftInit(c, &s_table);
	craftSetRoot(c, "tank_small");                            // slot 0
	craftAttach(c, "decoupler_small", 0, "bottom", "top");    // slot 1
	craftAttach(c, "tank_small",      1, "bottom", "top");    // slot 2
	craftAttach(c, "decoupler_small", 2, "bottom", "top");    // slot 3
	craftAttach(c, "engine_small",    3, "bottom", "top");    // slot 4
}

void test_stagelist(void);

void test_stagelist(void)
{
	printf("\n-- staging configuration model (7.3) --\n");

	{
		size_t len = 0;
		char *text = readWholeFile("data/parts.txt", &len);
		CHECK_TRUE("data/parts.txt is readable", text != NULL);
		if (!text)
			return;
		PartParseError err;
		const bool ok = partTableParse(&s_table, text, len, &err);
		if (!ok)
			printf("      parse error, line %d: %s\n", err.line, err.msg);
		free(text);
		CHECK_TRUE("data/parts.txt parses", ok);
		if (!ok)
			return;
	}

	// ---- an empty craft ----------------------------------------------------------------
	{
		Craft c;
		craftInit(&c, &s_table);

		StageList sl;
		stageListBuild(&c, &sl);
		CHECK_EQ_INT("an empty craft has no stages", sl.count, 0);
		CHECK_EQ_INT("and therefore no presses", stageListActivationCount(&sl), 0);
	}

	// ---- a craft with no decouplers is exactly one stage ---------------------------------
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		craftAttach(&c, "engine_small", 0, "bottom", "top");

		StageList sl;
		stageListBuild(&c, &sl);
		CHECK_EQ_INT("no decouplers gives one row", sl.count, 1);
		CHECK_EQ_INT("that row fires nothing", sl.fire_slot[0], -1);
		CHECK_EQ_INT("and holds the whole craft", sl.part_count[0], 2);
		CHECK_EQ_INT("the final row is never a press", sl.activation[0], -1);
		CHECK_EQ_INT("so the craft takes no presses", stageListActivationCount(&sl), 0);
		CHECK_EQ_INT("slot 0 is in the only stage", sl.stage_of[0], 0);
		CHECK_EQ_INT("slot 1 is in the only stage", sl.stage_of[1], 0);
	}

	// ---- the two-separation stack ---------------------------------------------------------
	{
		Craft c;
		buildTwoStage(&c);

		StageList sl;
		stageListBuild(&c, &sl);

		CHECK_EQ_INT("two decouplers give three rows", sl.count, 3);

		// The DEEPEST decoupler is slot 3 — four parts down the chain — so it goes first.
		CHECK_EQ_INT("the deepest decoupler fires first", sl.fire_slot[0], 3);
		CHECK_EQ_INT("it takes itself and the engine", sl.part_count[0], 2);
		CHECK_EQ_INT("the shallower decoupler fires second", sl.fire_slot[1], 1);
		CHECK_EQ_INT("it takes itself and the tank below it", sl.part_count[1], 2);
		CHECK_EQ_INT("the last row fires nothing", sl.fire_slot[2], -1);
		CHECK_EQ_INT("and holds the root tank alone", sl.part_count[2], 1);

		// Every part accounted for exactly once, which is the invariant a wrong subtree
		// walk breaks silently — a part in two stages or in none looks fine on screen.
		CHECK_EQ_INT("engine leaves with stage 0", sl.stage_of[4], 0);
		CHECK_EQ_INT("its decoupler leaves with it", sl.stage_of[3], 0);
		CHECK_EQ_INT("the middle tank leaves with stage 1", sl.stage_of[2], 1);
		CHECK_EQ_INT("its decoupler leaves with it", sl.stage_of[1], 1);
		CHECK_EQ_INT("the root tank is what is left", sl.stage_of[0], 2);

		// Unlinked by default: two separations, two presses.
		CHECK_TRUE("row 0 is never linked", !sl.linked[0]);
		CHECK_TRUE("row 1 starts unlinked", !sl.linked[1]);
		CHECK_EQ_INT("row 0 is the first press", sl.activation[0], 0);
		CHECK_EQ_INT("row 1 is the second press", sl.activation[1], 1);
		CHECK_EQ_INT("the final row is not a press", sl.activation[2], -1);
		CHECK_EQ_INT("so the craft takes two presses", stageListActivationCount(&sl), 2);
	}

	// ---- linking row 1 collapses two presses into one ------------------------------------
	{
		Craft c;
		buildTwoStage(&c);

		StageList sl;
		stageListBuild(&c, &sl);

		CHECK_TRUE("row 1 can be linked", stageListSetLink(&c, &sl, 1, true));
		CHECK_EQ_INT("the flag lands on the firing decoupler", c.part[1].stage_link, 1);
		CHECK_EQ_INT("and on nothing else", c.part[3].stage_link, 0);

		stageListBuild(&c, &sl);
		CHECK_TRUE("the rebuild sees the link", sl.linked[1]);
		CHECK_EQ_INT("both rows now fire on press 0", sl.activation[1], 0);
		CHECK_EQ_INT("the craft takes one press", stageListActivationCount(&sl), 1);
		CHECK_EQ_INT("the rows themselves are unchanged", sl.count, 3);
		CHECK_EQ_INT("and still fire in the same order", sl.fire_slot[0], 3);

		// ...and unlinking puts it back, because a toggle that only goes one way is a
		// setting the player cannot undo.
		CHECK_TRUE("row 1 can be unlinked", stageListSetLink(&c, &sl, 1, false));
		stageListBuild(&c, &sl);
		CHECK_TRUE("the link is gone", !sl.linked[1]);
		CHECK_EQ_INT("and the second press is back", stageListActivationCount(&sl), 2);
	}

	// ---- the rows that refuse to be linked -------------------------------------------------
	{
		Craft c;
		buildTwoStage(&c);

		StageList sl;
		stageListBuild(&c, &sl);

		CHECK_TRUE("row 0 refuses a link (nothing fires before it)",
		           !stageListSetLink(&c, &sl, 0, true));
		CHECK_TRUE("the final row refuses a link (it never fires)",
		           !stageListSetLink(&c, &sl, sl.count - 1, true));
		CHECK_TRUE("a row past the end refuses a link",
		           !stageListSetLink(&c, &sl, 99, true));
		CHECK_TRUE("a negative row refuses a link",
		           !stageListSetLink(&c, &sl, -1, true));

		// A refusal must change nothing at all, not merely return false.
		CHECK_EQ_INT("slot 1 untouched by the refusals", c.part[1].stage_link, 0);
		CHECK_EQ_INT("slot 3 untouched by the refusals", c.part[3].stage_link, 0);
		CHECK_EQ_INT("presses unchanged", stageListActivationCount(&sl), 2);
	}

	// ---- THE AGREEMENT TEST: the derived order is the order that actually fires -----------
	//
	// stageListBuild reads the graph once without touching it. stagingNext/stagingFire walk
	// the same graph one firing at a time and DO touch it. If those two ever disagree, the
	// staging panel shows the player one rocket and the stage button flies a different one,
	// so this is checked by doing both and comparing, rather than by reading the code.
	{
		Craft derived;
		buildTwoStage(&derived);

		StageList sl;
		stageListBuild(&derived, &sl);

		Craft fired;
		buildTwoStage(&fired);

		int group = CRAFT_GROUP_ROOT;
		for (int k = 0; k < sl.count - 1; k++) {
			const int next = stagingNext(&fired, group);
			char msg[64];
			snprintf(msg, sizeof msg, "stage %d: stagingNext agrees with the panel", k);
			CHECK_EQ_INT(msg, next, sl.fire_slot[k]);
			if (next < 0)
				break;

			// How many parts leave, counted from the group they land in, against what the
			// panel promised would go with this stage.
			const int gone = stagingFire(&fired, next);
			int n = 0;
			for (int i = 0; i < fired.count; i++)
				if (fired.part[i].group == gone)
					n++;
			snprintf(msg, sizeof msg, "stage %d: the same parts leave", k);
			CHECK_EQ_INT(msg, n, sl.part_count[k]);
		}

		CHECK_EQ_INT("nothing is left to fire afterwards", stagingNext(&fired, group), -1);

		int still_flying = 0;
		for (int i = 0; i < fired.count; i++)
			if (fired.part[i].group == group)
				still_flying++;
		CHECK_EQ_INT("and what is left matches the final row",
		             still_flying, sl.part_count[sl.count - 1]);
	}

	// ---- a decoupler AS THE ROOT fires nothing ---------------------------------------------
	//
	// Nothing stops a player making a decoupler the first part they place. Separating the
	// root would move the whole craft and leave nothing behind, which stagingSplitAt already
	// refuses, so the panel must not offer it as a stage either.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "decoupler_small");
		craftAttach(&c, "tank_small", 0, "bottom", "top");

		StageList sl;
		stageListBuild(&c, &sl);
		CHECK_EQ_INT("a root decoupler produces one row", sl.count, 1);
		CHECK_EQ_INT("which fires nothing", sl.fire_slot[0], -1);
		CHECK_EQ_INT("and holds both parts", sl.part_count[0], 2);
		CHECK_EQ_INT("stagingNext refuses it too", stagingNext(&c, CRAFT_GROUP_ROOT), -1);
	}

	// ---- more decouplers than there are rows ------------------------------------------------
	//
	// STAGE_MAX is 16, so 15 separations fit and the rest have to go somewhere. They go into
	// the final row — which is what a player sees when the list runs off the bottom of the
	// panel — rather than being dropped, which would leave parts belonging to no stage.
	{
		Craft c;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");

		const int decouplers = STAGE_MAX + 4;
		int at = 0;
		for (int i = 0; i < decouplers; i++)
			at = craftAttach(&c, "decoupler_small", at, "bottom", "top");
		CHECK_EQ_INT("the tall stack built", c.count, decouplers + 1);

		StageList sl;
		stageListBuild(&c, &sl);
		CHECK_EQ_INT("the row count is capped", sl.count, STAGE_MAX);
		CHECK_EQ_INT("the deepest decoupler still fires first",
		             sl.fire_slot[0], decouplers);

		// Every part still belongs to exactly one row.
		int total = 0;
		for (int k = 0; k < sl.count; k++)
			total += sl.part_count[k];
		CHECK_EQ_INT("every part is in exactly one row", total, c.count);

		int unassigned = 0;
		for (int i = 0; i < c.count; i++)
			if (sl.stage_of[i] < 0 || sl.stage_of[i] >= sl.count)
				unassigned++;
		CHECK_EQ_INT("no part is left without a row", unassigned, 0);
	}
}
