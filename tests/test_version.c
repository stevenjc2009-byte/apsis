// APSIS host tests — version parsing and comparison (Phase 13.1, the self-updater).
//
// The cases that matter here are the ones a string comparison gets wrong and the ones
// a malformed tag could turn into a spurious download. Both are silent failures on a
// console: the first means a release nobody is ever offered, the second means the app
// fetching something because GitHub answered with rubbish.
//
// So every case below is either "the digit-count trap" (1.0.10 vs 1.0.9), "the shape
// of a real tag" (a leading v, a two-component version, a bare major), or "garbage in,
// oldest-possible out".

#include "sim/version.h"

#include "test.h"

#include <string.h>

static void check_parse(const char *name, const char *text, int a, int b, int c)
{
	int v[3];
	versionParse(text, v);

	char label[128];
	snprintf(label, sizeof(label), "%s major", name);
	CHECK_EQ_INT(label, v[0], a);
	snprintf(label, sizeof(label), "%s minor", name);
	CHECK_EQ_INT(label, v[1], b);
	snprintf(label, sizeof(label), "%s patch", name);
	CHECK_EQ_INT(label, v[2], c);
}

void test_version(void)
{
	// --- parsing the shapes a real tag actually takes ---------------------------
	check_parse("parse plain 1.2.3",       "1.2.3",    1, 2, 3);
	check_parse("parse tag v1.2.3",        "v1.2.3",   1, 2, 3);
	check_parse("parse tag V1.2.3",        "V1.2.3",   1, 2, 3);
	check_parse("parse leading space",     " v1.2.3",  1, 2, 3);
	check_parse("parse two components",    "1.2",      1, 2, 0);
	check_parse("parse bare major",        "7",        7, 0, 0);
	// The shipped constant must PARSE — but its numbers are deliberately NOT pinned
	// here. An assertion spelling out 1.0.1 turns every release into a failing build
	// and a line that has to be edited to make it pass again, which tests nothing
	// except whether someone remembered to edit it. (It did exactly that on the
	// 1.0.1 -> 1.0.2 bump.) What has to be true is that the constant reads as a real
	// version rather than as 0.0.0.
	{
		int self[3];
		versionParse(APSIS_VERSION, self);
		CHECK_TRUE("this build parses to a real version",
		           self[0] != 0 || self[1] != 0 || self[2] != 0);
		CHECK_TRUE("this build is newer than 0.0.0",
		           versionIsNewer(APSIS_VERSION, "0.0.0"));
	}

	// Double digits must survive as numbers, not characters. This is the one the
	// whole file exists for.
	check_parse("parse 1.0.10",            "1.0.10",   1, 0, 10);
	check_parse("parse 10.20.30",          "10.20.30", 10, 20, 30);

	// --- garbage parses as the oldest possible version --------------------------
	check_parse("parse NULL",              NULL,       0, 0, 0);
	check_parse("parse empty",             "",         0, 0, 0);
	check_parse("parse letters only",      "banana",   0, 0, 0);
	check_parse("parse bare v",            "v",        0, 0, 0);
	// Stops at the unreadable component rather than skipping to the next digit —
	// reading "1.x.3" as 1.0.3 would invent a version nobody published.
	check_parse("parse 1.x.3 stops early", "1.x.3",    1, 0, 0);
	// A fourth component is not read. Anything past patch is not part of the
	// comparison, so it must not leak into it either.
	check_parse("parse 1.2.3.4 ignores 4", "1.2.3.4",  1, 2, 3);

	// --- comparison: the digit-count trap ---------------------------------------
	// strcmp says "1.0.10" < "1.0.9". It is not, and this is the assertion that
	// goes red if anyone ever replaces the parse with one.
	CHECK_TRUE("1.0.10 is newer than 1.0.9",     versionIsNewer("1.0.10", "1.0.9"));
	CHECK_TRUE("1.0.9 is NOT newer than 1.0.10", !versionIsNewer("1.0.9", "1.0.10"));
	CHECK_TRUE("1.10.0 is newer than 1.9.0",     versionIsNewer("1.10.0", "1.9.0"));
	CHECK_TRUE("10.0.0 is newer than 9.0.0",     versionIsNewer("10.0.0", "9.0.0"));

	// --- comparison: ordinary ordering ------------------------------------------
	CHECK_TRUE("1.0.2 is newer than 1.0.1",      versionIsNewer("1.0.2", "1.0.1"));
	CHECK_TRUE("1.1.0 is newer than 1.0.9",      versionIsNewer("1.1.0", "1.0.9"));
	CHECK_TRUE("2.0.0 is newer than 1.9.9",      versionIsNewer("2.0.0", "1.9.9"));
	CHECK_TRUE("equal is not newer",             !versionIsNewer("1.0.1", "1.0.1"));
	CHECK_TRUE("older is not newer",             !versionIsNewer("1.0.0", "1.0.1"));

	// The v prefix must not change the answer on either side — GitHub's tag has one
	// and APSIS_VERSION does not, so every real comparison is mixed.
	CHECK_TRUE("v1.0.2 newer than 1.0.1",        versionIsNewer("v1.0.2", "1.0.1"));
	CHECK_TRUE("v1.0.1 not newer than 1.0.1",    !versionIsNewer("v1.0.1", "1.0.1"));
	CHECK_TRUE("1.0.2 newer than v1.0.1",        versionIsNewer("1.0.2", "v1.0.1"));

	// A short tag compares against a long one by the components it has: "1.1" is
	// 1.1.0, which IS newer than 1.0.9 and is NOT newer than 1.1.1.
	CHECK_TRUE("1.1 newer than 1.0.9",           versionIsNewer("1.1", "1.0.9"));
	CHECK_TRUE("1.1 not newer than 1.1.1",       !versionIsNewer("1.1", "1.1.1"));

	// --- garbage can never trigger a download -----------------------------------
	CHECK_TRUE("garbage tag is not newer",       !versionIsNewer("banana", APSIS_VERSION));
	CHECK_TRUE("empty tag is not newer",         !versionIsNewer("", APSIS_VERSION));
	CHECK_TRUE("NULL tag is not newer",          !versionIsNewer(NULL, APSIS_VERSION));

	// --- the shipped constant ---------------------------------------------------
	// A blank APSIS_VERSION disables the check on purpose; this asserts the build
	// being tested is NOT in that state, because a release cut with it blank would
	// ship an updater that reports "this build has no version" to every player.
	CHECK_TRUE("APSIS_VERSION is set",           APSIS_VERSION_SET);
	CHECK_TRUE("APSIS_VERSION is not blank",     strlen(APSIS_VERSION) > 0);
	// The build must not consider itself newer than itself — the one comparison the
	// updater makes on every check that has to come out false.
	CHECK_TRUE("this build is up to date with itself",
	           !versionIsNewer(APSIS_VERSION, APSIS_VERSION));
}
