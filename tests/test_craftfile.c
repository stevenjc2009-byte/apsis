// Phase 7.4a — a craft survives being written out and read back, and a broken file is
// refused rather than half-loaded.
//
// The property that matters is the ROUND TRIP, and it is asserted field by field rather than
// by comparing the two texts: two files that differ only in whitespace describe the same
// rocket, and a test that says otherwise would fail for the wrong reason. Everything else
// here is a way for the file to be wrong, and the rule for all of them is the same — a
// rejected file leaves the craft EMPTY, because a partly-loaded rocket is one the player
// never designed and one that passes every later validity check.
//
// The part table is read from the REAL data/parts.txt, exactly as tests/test_stagelist.c
// does it. A hand-built table would let this file agree with itself about a part that does
// not ship, and the ids in a save file are only worth anything if they are the shipped ones.

#include "test.h"

#include <stdlib.h>
#include <string.h>

#include "sim/craftfile.h"
#include "sim/placement.h"
#include "sim/stagelist.h"

static PartTable s_table;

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
	if (!buf) {
		fclose(f);
		return NULL;
	}

	const size_t got = fread(buf, 1, (size_t)n, f);
	fclose(f);
	buf[got] = '\0';
	if (out_len)
		*out_len = got;
	return buf;
}

// Two decouplers, and an engine placed at an ANGLE — the rotation is the field a naive
// writer drops, because everything in the editor is upright until somebody presses X.
static void buildStack(Craft *c)
{
	craftInit(c, &s_table);
	craftSetRoot(c, "tank_small");                                // slot 0
	craftAttach(c, "decoupler_small", 0, "bottom", "top");        // slot 1
	craftAttach(c, "tank_small",      1, "bottom", "top");        // slot 2
	craftAttach(c, "decoupler_small", 2, "bottom", "top");        // slot 3
	craftAttachAt(c, "engine_small",  3, "bottom", "top", 0.5f);  // slot 4, turned
}

void test_craftfile(void);

void test_craftfile(void)
{
	printf("\n-- craft file format (7.4a) --\n");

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

	static char buf[CRAFTFILE_MAX_BYTES];
	CraftFileError err;

	// ---- the round trip ------------------------------------------------------------------
	{
		Craft a, b;
		buildStack(&a);
		a.part[3].stage_link = 1;          // 7.3's flag must survive; it is why this is here

		const int n = craftFileWrite(&a, buf, sizeof buf);
		CHECK_TRUE("a craft serialises", n > 0);
		CHECK_TRUE("the writer terminates what it wrote", n > 0 && buf[n] == '\0');
		CHECK_TRUE("the returned length is the string length",
		           n > 0 && (size_t)n == strlen(buf));

		CHECK_TRUE("and parses back",
		           craftFileParse(&b, &s_table, buf, (size_t)n, &err));
		CHECK_EQ_INT("with the same number of parts", b.count, a.count);

		bool same = (b.count == a.count);
		for (int i = 0; i < a.count && same; i++) {
			same = (b.part[i].part       == a.part[i].part) &&
			       (b.part[i].parent     == a.part[i].parent) &&
			       (b.part[i].group      == a.part[i].group) &&
			       (b.part[i].stage_link == a.part[i].stage_link) &&
			       (fabsf(b.part[i].offset.x - a.part[i].offset.x) < 1.0e-5f) &&
			       (fabsf(b.part[i].offset.y - a.part[i].offset.y) < 1.0e-5f) &&
			       (fabsf(b.part[i].rot      - a.part[i].rot)      < 1.0e-5f);
		}
		CHECK_TRUE("every field of every part survived the round trip", same);

		// Checked on their own so a failure names itself instead of pointing at the loop.
		CHECK_NEAR_F("a rotated part comes back rotated", b.part[4].rot, 0.5f, 1.0e-5f);
		CHECK_EQ_INT("a stage link comes back linked", b.part[3].stage_link, 1);
		CHECK_EQ_INT("an unlinked decoupler stays unlinked", b.part[1].stage_link, 0);
	}

	// ---- the round trip means the same THING, not just the same numbers -------------------
	//
	// The point of saving a craft is that it flies the same way afterwards. Deriving the
	// stage sequence from the reloaded craft and comparing it to the original's is what says
	// so — a file that preserved every float but lost a parent link would pass the field
	// comparison above and fail this one.
	{
		Craft a, b;
		buildStack(&a);
		a.part[3].stage_link = 1;

		const int n = craftFileWrite(&a, buf, sizeof buf);
		CHECK_TRUE("the stack serialised", n > 0);
		CHECK_TRUE("the stack parsed back",
		           craftFileParse(&b, &s_table, buf, (size_t)n, &err));

		StageList sa, sb;
		stageListBuild(&a, &sa);
		stageListBuild(&b, &sb);

		CHECK_EQ_INT("the reloaded craft has the same stage count", sb.count, sa.count);
		CHECK_EQ_INT("and takes the same number of presses",
		             stageListActivationCount(&sb), stageListActivationCount(&sa));

		bool rows = (sa.count == sb.count);
		for (int k = 0; k < sa.count && rows; k++)
			rows = (sa.fire_slot[k]  == sb.fire_slot[k]) &&
			       (sa.part_count[k] == sb.part_count[k]) &&
			       (sa.linked[k]     == sb.linked[k]);
		CHECK_TRUE("and fires exactly the same stages in the same order", rows);
	}

	// ---- an empty craft ------------------------------------------------------------------
	{
		Craft a, b;
		craftInit(&a, &s_table);

		const int n = craftFileWrite(&a, buf, sizeof buf);
		CHECK_TRUE("an empty craft still writes a header", n > 0);
		CHECK_TRUE("and parses back",
		           craftFileParse(&b, &s_table, buf, (size_t)n, &err));
		CHECK_EQ_INT("as an empty craft", b.count, 0);
	}

	// ---- comments and blank lines --------------------------------------------------------
	{
		static const char *TXT =
			"# a rocket\n"
			"\n"
			"apsis-craft 1\n"
			"\n"
			"part tank_small -1 0 0 0 0 0   # the root\n"
			"part engine_small 0 0.0 -2.750000 0 0 0\n";

		Craft b;
		CHECK_TRUE("comments and blank lines are skipped",
		           craftFileParse(&b, &s_table, TXT, strlen(TXT), &err));
		CHECK_EQ_INT("and the two real lines both loaded", b.count, 2);
		CHECK_NEAR_F("with the offset intact", b.part[1].offset.y, -2.75f, 1.0e-5f);
	}

	// ---- every way the file can be wrong -------------------------------------------------
	//
	// Each of these asserts THREE things: that it is refused, that the craft is left empty,
	// and that the failure said why. The second is the one that would rot silently — a parser
	// that returns false but leaves three parts behind is worse than one that crashes.
	{
		Craft b;
		struct { const char *txt; const char *why; } bad[] = {
			{ "",
			  "an empty buffer is refused" },
			{ "part tank_small -1 0 0 0 0 0\n",
			  "a file with no header is refused" },
			{ "apsis-craft\npart tank_small -1 0 0 0 0 0\n",
			  "a header with no version is refused" },
			{ "apsis-craft 3\npart tank_small -1 0 0 0 0 0 0\n",
			  "a version this build does not know is refused" },
			{ "apsis-craft 0\npart tank_small -1 0 0 0 0 0\n",
			  "a version below the first one is refused too" },
			// P18. The flip field is required BY THE HEADER, not by whether a token happens
			// to be on the line, so a truncated version 2 row is an error rather than being
			// read as an unflipped part.
			{ "apsis-craft 2\npart tank_small -1 0 0 0 0 0\n",
			  "a version 2 part line missing the flip field is refused" },
			{ "apsis-craft 2\npart tank_small -1 0 0 0 0 0 7\n",
			  "a flip that is neither 0 nor 1 is refused" },
			{ "apsis-craft 2\npart tank_small -1 0 0 0 0 0 0 extra\n",
			  "a version 2 part line with a field too many is refused" },
			{ "apsis-craft 1\npart no_such_part -1 0 0 0 0 0\n",
			  "an unknown part id is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 0\n",
			  "a part line missing a field is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 0 0 extra\n",
			  "a part line with a field too many is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 zero 0 0 0\n",
			  "a number that is not a number is refused" },
			{ "apsis-craft 1\npart tank_small 0 0 0 0 0 0\n",
			  "a first part that is not the root is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 0 0\npart tank_small -1 0 4 0 0 0\n",
			  "a second root inside group 0 is refused — detach it as its own island" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 0 0\npart tank_small 1 0 4 0 0 0\n",
			  "a part that is its own parent is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 0 0\npart tank_small 5 0 4 0 0 0\n",
			  "a parent that does not exist yet is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 -1 0\n",
			  "a negative group is refused" },
			// P24. The other end of the same range, which was NOT checked. sim/craft.h:243
			// has flight finding every island by scanning 0..CRAFT_GROUP_MAX-1, so a part
			// filed under group 8 is loaded, drawn in the editor, and then simply never
			// given a body at launch — present on screen, absent from the simulation, with
			// nothing reported. Every in-game path that assigns a group already refuses
			// past the ceiling (placement.c, docking.c); the file loader is the one path
			// that takes a number from outside, so it is the one that has to say no.
			{ "apsis-craft 1\npart tank_small -1 0 0 0 8 0\n",
			  "a group at the island ceiling is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 200 0\n",
			  "a group far past the island ceiling is refused" },
			{ "apsis-craft 1\npart tank_small -1 0 0 0 0 7\n",
			  "a link that is neither 0 nor 1 is refused" },
			{ "apsis-craft 1\nrocket tank_small -1 0 0 0 0 0\n",
			  "a line that is not a part is refused" },
		};

		for (size_t i = 0; i < sizeof bad / sizeof bad[0]; i++) {
			err.line   = -1;
			err.msg[0] = '\0';
			const bool ok = craftFileParse(&b, &s_table, bad[i].txt,
			                               strlen(bad[i].txt), &err);
			CHECK_TRUE(bad[i].why, !ok);
			CHECK_TRUE("and the craft was left empty", b.count == 0);
			CHECK_TRUE("and the failure said why", err.msg[0] != '\0');
		}
	}

	// ---- an island: a detached part round-trips --------------------------------------------
	//
	// FREE PLACEMENT. A part the editor left attached to nothing is written with parent -1
	// and its own group id, and the file has to give both back — that pair is the whole
	// representation of "this piece launches as its own body".
	{
		static const char *TXT =
			"apsis-craft 1\n"
			"part tank_small -1 0 0 0 0 0\n"
			"part engine_small -1 6.5 -3.25 0.25 3 0\n";

		Craft b;
		CHECK_TRUE("an island parses",
		           craftFileParse(&b, &s_table, TXT, strlen(TXT), &err));
		CHECK_EQ_INT("both parts loaded", b.count, 2);
		if (b.count == 2) {
			CHECK_EQ_INT("the island's parent is nobody", b.part[1].parent, -1);
			CHECK_EQ_INT("the island carries its own group", b.part[1].group, 3);
			CHECK_NEAR_F("at the position it was dropped", b.part[1].offset.x, 6.5f, 1e-5f);
			CHECK_NEAR_F("at the angle it was dropped", b.part[1].rot, 0.25f, 1e-5f);
			CHECK_TRUE("and it is one connected group",
			           craftGroupConnected(&b, 3));
		}

		// And the writer emits the same shape, so a saved island reloads as one.
		Craft a;
		craftInit(&a, &s_table);
		craftSetRoot(&a, "tank_small");
		const int isl = editorPlaceFree(&a, "engine_small", v2(6.5f, -3.25f), 0.25f);
		CHECK_TRUE("setup: the island placed", isl >= 0);
		a.part[isl].group = 3;   // pin the same id the hand-written file above used

		const int n = craftFileWrite(&a, buf, sizeof buf);
		CHECK_TRUE("the island serialises", n > 0);
		CHECK_TRUE("and parses back into the same island",
		           craftFileParse(&b, &s_table, buf, (size_t)n, &err));
		CHECK_EQ_INT("parent survived", b.part[1].parent, -1);
		CHECK_EQ_INT("group survived", b.part[1].group, 3);
	}

	// ---- the writer refuses to truncate --------------------------------------------------
	//
	// A save file that is 90% of a rocket is worse than no save file, because it loads.
	{
		Craft a;
		buildStack(&a);

		char tiny[24];
		CHECK_EQ_INT("a craft that does not fit is refused, not truncated",
		             craftFileWrite(&a, tiny, sizeof tiny), -1);
		CHECK_EQ_INT("a zero-size buffer is refused",
		             craftFileWrite(&a, buf, 0), -1);
		CHECK_EQ_INT("a null craft is refused",
		             craftFileWrite(NULL, buf, sizeof buf), -1);
	}

	// ---- a full craft fits in CRAFTFILE_MAX_BYTES ----------------------------------------
	//
	// The constant is a claim about the worst case, and a claim about the worst case that is
	// never tested at the worst case is a guess. This builds the biggest craft the game can
	// hold, out of the LONGEST part id that ships, with numbers as wide as %.6f produces.
	{
		Craft a;
		craftInit(&a, &s_table);
		craftSetRoot(&a, "tank_small");
		while (a.count < CRAFT_PART_MAX) {
			const int   at = a.count - 1;
			const char *id = (a.count % 2) ? "decoupler_small" : "tank_small";
			if (craftAttachAt(&a, id, at, "bottom", "top", -1.234567f) < 0)
				break;
		}
		CHECK_EQ_INT("a full craft was built", a.count, CRAFT_PART_MAX);

		const int n = craftFileWrite(&a, buf, sizeof buf);
		CHECK_TRUE("and the biggest possible craft fits in CRAFTFILE_MAX_BYTES", n > 0);
		printf("      full craft is %d bytes of %d\n", n, CRAFTFILE_MAX_BYTES);

		Craft b;
		CHECK_TRUE("and reads back",
		           craftFileParse(&b, &s_table, buf, (size_t)n, &err));
		CHECK_EQ_INT("with every part present", b.count, CRAFT_PART_MAX);
	}

	// ---- P18: THE FLIP BIT SURVIVES A ROUND TRIP --------------------------------------------
	//
	// The reason CRAFTFILE_VERSION went to 2. A flipped fin that reads back unflipped is a
	// rocket that loads with its fins pointing the wrong way and no error to say so.
	{
		Craft a;
		craftInit(&a, &s_table);
		craftSetRoot(&a, "tank_small");
		const int fin = craftAttach(&a, "fin_small", 0, "right", "root");
		CHECK_TRUE("a fin is on the craft", fin > 0);
		CHECK_EQ_INT("and starts unflipped", a.part[fin].flip, 0);
		editorFlip(&a, fin);
		CHECK_EQ_INT("now it is flipped", a.part[fin].flip, 1);

		const int n = craftFileWrite(&a, buf, sizeof buf);
		CHECK_TRUE("the flipped craft writes", n > 0);
		CHECK_TRUE("and the file says version 2",
		           strncmp(buf, CRAFTFILE_MAGIC " 2\n", strlen(CRAFTFILE_MAGIC) + 3) == 0);

		Craft b;
		CHECK_TRUE("and reads back", craftFileParse(&b, &s_table, buf, (size_t)n, &err));
		CHECK_EQ_INT("with the same parts", b.count, a.count);
		CHECK_EQ_INT("the tank is still unflipped", b.part[0].flip, 0);
		CHECK_EQ_INT("and the fin is still flipped", b.part[fin].flip, 1);
		CHECK_NEAR_F("at the position the flip left it in",
		             b.part[fin].offset.x, a.part[fin].offset.x, 1e-4f);
	}

	// ---- P18: A VERSION 1 FILE STILL LOADS ---------------------------------------------------
	//
	// Every craft on the SD card before this build is a version 1 file. Refusing them would
	// silently empty the player's world slots, so the reader takes the six-field row and calls
	// every part unflipped — which is what every part in every version 1 craft was.
	{
		static const char v1[] =
			"apsis-craft 1\n"
			"part tank_small -1 0.000000 0.000000 0.000000 0 0\n"
			"part fin_small 0 1.500000 0.000000 0.000000 0 1\n";

		Craft b;
		CHECK_TRUE("a version 1 craft still parses",
		           craftFileParse(&b, &s_table, v1, strlen(v1), &err));
		CHECK_EQ_INT("with both parts", b.count, 2);
		CHECK_EQ_INT("the root is unflipped", b.part[0].flip, 0);
		CHECK_EQ_INT("and so is the fin", b.part[1].flip, 0);
		CHECK_EQ_INT("its staging link came through", b.part[1].stage_link, 1);

		// And saving it again upgrades the file: the next load reads the flip field.
		const int n = craftFileWrite(&b, buf, sizeof buf);
		CHECK_TRUE("it rewrites", n > 0);
		CHECK_TRUE("as version 2",
		           strncmp(buf, CRAFTFILE_MAGIC " 2\n", strlen(CRAFTFILE_MAGIC) + 3) == 0);
	}
}
