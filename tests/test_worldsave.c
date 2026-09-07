// APSIS host tests — sim/worldsave (Phase 8.6): the world on disk.
//
// worldsave.h's own header comment states the property this file exists to pin down: the
// struct is the seam between world.c (device-only, untestable here) and the text format
// (host-testable), and the numbers in it are written `%.17g` / `%.9g` specifically so that
// "the restored world matches the saved one" is an equality a test can assert with `==`,
// not an approximation. So wherever this file compares a double or a float that came out of
// a WorldSave round trip, it uses `==`, deliberately, matching test_craftfile.c's use of a
// tolerance ONLY for the craft's own offset/rotation fields, which craftfile.h documents as
// `%.6f` — a different, lossier format for a different reason (a part offset is centimetre
// scale; a world position reaches 7.5e9 m). Using a tolerance on the WorldSave fields would
// hide exactly the bug this format's precision choice exists to prevent.
//
// A NOTE ON THE MALFORMED-FILE CASES BELOW
// ------------------------------------------
// source/sim/worldsave.c does not exist yet — this suite is written against worldsave.h
// alone, ahead of the implementation, and is not expected to build until that file lands.
// worldsave.h documents the STRUCT and the CONTRACT (what is refused, and why) but, unlike
// craftfile.h, it does not spell out the text grammar anywhere test_craftfile.c-style literal
// strings could be lifted from. Every malformed-file case below is therefore built by
// generating a REAL, valid file with `worldSaveWrite` and then corrupting it at the byte
// level, using only facts the header actually commits to:
//
//   - the first line is `WORLDSAVE_MAGIC` followed by `WORLDSAVE_VERSION` (inferred by direct
//     analogy to craftfile.h, which worldsave.h's own comment says this format copies "for
//     craftfile.h's reason" in the identical words — moderate-to-high confidence, not certain);
//   - the embedded craft block starts with the literal substring "apsis-craft", because that
//     IS `CRAFTFILE_MAGIC` and craftFileWrite is what produces it (certain);
//   - every double is rendered `%.17g` and every float `%.9g` (certain, stated outright), so a
//     chosen value's exact printed text can be located and mangled without knowing what KEY
//     precedes it;
//   - `worldSaveParse`'s own doc uses the word "key" for the unknown-key failure, confirming
//     the format is line/key based (certain), which is enough to know that an unrecognised
//     line will be refused without knowing what a RECOGNISED one looks like.
//
// Where a case needs a specific int field's value mangled (an out-of-range `active`, `primary`,
// `body_count` or `fuel_count`), the source WorldSave is built minimal and every other numeric
// field is deliberately chosen so the target value cannot collide with anything else in the
// file, and the corruption locates a whole NUMBER TOKEN (bounded by non-numeric characters) —
// never a byte offset — so it does not depend on which key precedes the number either. See
// findWholeToken below.

#include "test.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "sim/bodies.h"
#include "sim/craft.h"
#include "sim/craftfile.h"
#include "sim/mission.h"
#include "sim/part.h"
#include "sim/stagelist.h"
#include "sim/worldsave.h"

static PartTable s_table;

// ---------------------------------------------------------------------------------------
// Small helpers shared by every test below.
// ---------------------------------------------------------------------------------------

// Identical to test_craftfile.c's copy, and not shared with it: two static functions with
// the same name in two different translation units do not collide, and a shared header for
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

// Same stack test_craftfile.c builds, with a stage link on the same slot — reused here so a
// craft embedded in a world save is exercised exactly as hard as one saved on its own.
static void buildStack(Craft *c, const PartTable *table)
{
	craftInit(c, table);
	craftSetRoot(c, "tank_small");                                // slot 0
	craftAttach(c, "decoupler_small", 0, "bottom", "top");        // slot 1
	craftAttach(c, "tank_small",      1, "bottom", "top");        // slot 2
	craftAttach(c, "decoupler_small", 2, "bottom", "top");        // slot 3
	craftAttachAt(c, "engine_small",  3, "bottom", "top", 0.5f);  // slot 4, turned
}

// A world with awkward-but-legal values in every field: a fractional sim time, a primary
// that is not Earth, three bodies in three different simulation modes with different groups
// and ages, an active index that is not 0, a placed node, a mission log with several flags
// earned across several bodies, and every tally at a different non-zero value. If a field
// exists in WorldSave, this function is where it gets a value nothing else in the struct
// shares, which is what lets the round-trip test tell a copy-paste bug (tally A landing in
// tally B's slot) apart from a genuine pass.
static void buildGoodWorld(WorldSave *w, Craft *c, const PartTable *table)
{
	worldSaveClear(w);

	w->sim_time   = 54500.123456789;
	w->primary    = BODY_MARS;     // not Earth, on purpose — see the header's own warning
	w->active     = 2;             // not 0 — the third body, the hot one
	w->body_count = 3;
	w->body_seq   = 100;           // > every age below, as body_seq must be
	w->warp_level = 7;

	w->captures    = 1;
	w->releases    = 2;
	w->touchdowns  = 3;
	w->liftoffs    = 4;
	w->burnups     = 5;
	w->soi_enters  = 6;
	w->soi_exits   = 7;
	w->despawns    = 8;
	w->switches    = 9;
	w->breaks_gone = 10;

	missionInit(&w->mission);
	missionEarn(&w->mission, BODY_EARTH, MISSION_ARRIVED, 100.0);
	missionEarn(&w->mission, BODY_EARTH, MISSION_ORBIT,   200.5);
	missionEarn(&w->mission, BODY_MARS,  MISSION_ARRIVED, 300.25);
	missionEarn(&w->mission, BODY_MOON,  MISSION_LANDED,  400.125);
	missionEarn(&w->mission, BODY_EARTH, MISSION_LEFT,    500.0625);

	w->node.active  = true;
	w->node.t       = 60000.987654321;
	w->node.dv_pro  = 245.6789012345;
	w->node.dv_norm = -12.3456789012;

	// Body 0: on rails, about a real (if arbitrary) conic.
	WorldSaveBody b0 = (WorldSaveBody){0};
	b0.group  = 0;
	b0.age    = 10;
	b0.com    = wv(1234567.891011, -9876543.210123);
	b0.vel    = wv(123.456789012, -987.654321098);
	b0.rot    = 0.123456f;
	b0.spin   = -0.0654321f;
	b0.throttle = 0.75f;
	b0.rails.on = true;
	b0.rails.orbit.mu   = 9965000000000.0;
	b0.rails.orbit.a    = 6771000.5;
	b0.rails.orbit.e    = 0.15;
	b0.rails.orbit.argp = 1.2345;
	b0.rails.orbit.t0   = 54000.0;
	b0.rails.orbit.dir  = -1;
	b0.rails.rot    = 0.111f;
	b0.rails.spin   = 0.0022f;
	b0.rails.t_cap  = 54100.5;
	b0.fuel_count = 2;
	b0.fuel[0] = 3456.789f;
	b0.fuel[1] = 12.5f;
	// P24. Stored charge, per slot, exactly as the propellant above is. Deliberately a
	// DIFFERENT count from fuel_count, so a fix that writes the charge line off the fuel
	// count — the easiest way to get this wrong, since the two tables are the same shape —
	// comes back with the wrong number of values rather than the right ones by luck.
	b0.charge_count = 3;
	b0.charge[0] = 1234.5f;
	b0.charge[1] = 0.25f;
	b0.charge[2] = 60.0f;
	w->body[0] = b0;

	// Body 1: parked, position authored by the SurfaceFix.
	WorldSaveBody b1 = (WorldSaveBody){0};
	b1.group  = 1;
	b1.age    = 25;
	b1.com    = wv(318550.0, 0.0);
	b1.rot    = 1.5708f;
	b1.landed.landed = true;
	b1.landed.dwell  = 3.25f;
	b1.fix.angle = 0.7853981634;
	b1.fix.radius = 318550.123456;
	b1.fix.rot   = 1.5707963f;
	b1.fuel_count = 1;
	b1.fuel[0] = 8888.5f;
	b1.charge_count = 1;
	b1.charge[0] = 99.75f;
	w->body[1] = b1;

	// Body 2: hot, and the active one.
	WorldSaveBody b2 = (WorldSaveBody){0};
	b2.group  = 2;
	b2.age    = 99;
	b2.com    = wv(-500000.25, 250000.125);
	b2.vel    = wv(1500.5, -300.25);
	b2.rot    = 2.5f;
	b2.spin   = 0.05f;
	b2.throttle = 1.0f;
	b2.heat.temp    = 850.75f;
	b2.heat.peak    = 900.5f;
	b2.heat.glowing = true;
	b2.fuel_count = 3;
	b2.fuel[0] = 1.5f;
	b2.fuel[1] = 2.5f;
	b2.fuel[2] = 3.5f;
	// b2.charge_count is left at 0 on purpose: a body carrying no electrics at all is the
	// case where a `charge` line with a count of zero has to survive a round trip as a count
	// of zero, and not come back as "absent, so assume full".
	w->body[2] = b2;

	buildStack(c, table);
	c->part[3].stage_link = 1;
}

// A character can be part of a number's PRINTED FORM (digits, sign, decimal point, or a
// scientific-notation exponent marker) or it can be a boundary between one number and the
// next thing in the file. This is what lets findWholeToken tell "3" the value apart from the
// "3" inside "103" or "1.3e5" without knowing anything about the surrounding key.
static bool isNumChar(char ch)
{
	return (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == '+' ||
	       ch == 'e' || ch == 'E';
}

// The first occurrence of `tok` in `text[0..len)` that is not glued to more of a number on
// either side, or NULL. See the file header for why this — and not a hand-typed line of the
// save format — is how the field-specific rejection cases below corrupt a real file.
static char *findWholeToken(char *text, size_t len, const char *tok)
{
	const size_t tok_len = strlen(tok);
	for (size_t i = 0; i + tok_len <= len; i++) {
		if (memcmp(text + i, tok, tok_len) != 0)
			continue;
		const bool left_ok  = (i == 0)           || !isNumChar(text[i - 1]);
		const bool right_ok = (i + tok_len >= len) || !isNumChar(text[i + tok_len]);
		if (left_ok && right_ok)
			return text + i;
	}
	return NULL;
}

// Replaces the first whole-token occurrence of `old_tok` with `new_tok` in place, within a
// buffer of capacity `cap`. Returns the new length, or 0 if the token was not found or the
// result would not fit — either is a bug in the CALLER (a test that built a source file
// whose target value is not actually present, or is not unique), not in the file under test,
// so every call site checks it.
static size_t replaceWholeToken(char *text, size_t len, size_t cap,
                                const char *old_tok, const char *new_tok)
{
	// P24: the search starts AFTER the header line, never at byte 0. Not one call site here
	// is aiming at the version digit, and every one of them is aiming at a small integer —
	// so the day WORLDSAVE_VERSION went from 2 to 3, three cases that meant to corrupt
	// `body_count` (3) silently corrupted the version instead. Two of them still passed,
	// because an unknown version is refused too, and the third stopped testing anything at
	// all. The header is not a field under test in this file; skipping it says so once here
	// rather than needing every caller to pick a value the header does not happen to hold.
	const char *hdr_end = (const char *)memchr(text, '\n', len);
	if (!hdr_end)
		return 0;                      // no header line: not a file this helper can edit
	const size_t skip = (size_t)(hdr_end - text) + 1;

	char *pos = findWholeToken(text + skip, len - skip, old_tok);
	if (!pos)
		return 0;
	const size_t old_n = strlen(old_tok);
	const size_t new_n = strlen(new_tok);
	const size_t tail   = len - (size_t)(pos - text) - old_n;
	const size_t new_len = len - old_n + new_n;
	if (new_len + 1 > cap)
		return 0;
	memmove(pos + new_n, pos + old_n, tail + 1);  // +1 carries the NUL along
	memcpy(pos, new_tok, new_n);
	return new_len;
}

// Inserts `line` (which must end in its own '\n') right after the first line of `text`.
// Used for the "unknown key" case: it does not need to know what a valid key looks like,
// only that this one — inserted where a key line is expected — is not one.
static size_t insertLineAfterFirst(char *text, size_t len, size_t cap, const char *line)
{
	char *nl = memchr(text, '\n', len);
	if (!nl)
		return 0;
	const size_t pos = (size_t)(nl - text) + 1;
	const size_t line_len = strlen(line);
	const size_t new_len = len + line_len;
	if (new_len + 1 > cap)
		return 0;
	memmove(text + pos + line_len, text + pos, len - pos + 1);  // +1 carries the NUL along
	memcpy(text + pos, line, line_len);
	return new_len;
}

// Every rejection case below funnels through here: it asserts the parse was refused, that
// `w` came back in exactly the state worldSaveClear defines as empty (not merely zeroed —
// worldsave.h says the parser uses worldSaveClear "to guarantee the failure invariant... so
// both agree on what empty means", which is why this compares against a freshly-cleared
// reference rather than against raw zero bytes), that the craft came back empty, and that the
// error said why. `w` and `c` are pre-filled with garbage before the call — matching
// test_mission.c's "init must not merely 'mostly' clear" discipline — so a parser that starts
// clean by accident cannot pass this by luck.
static void checkRejected(const char *why, const char *text, size_t len, const PartTable *table)
{
	WorldSave w;
	Craft c;
	memset(&w, 0xAB, sizeof w);
	memset(&c, 0xAB, sizeof c);

	WorldSaveError err;
	err.line = -1;
	err.msg[0] = '\0';

	const bool ok = worldSaveParse(&w, &c, table, text, len, &err);
	CHECK_TRUE(why, !ok);

	WorldSave ref;
	worldSaveClear(&ref);
	const bool left_clear =
		w.sim_time == ref.sim_time && w.primary == ref.primary &&
		w.active == ref.active && w.body_count == ref.body_count &&
		w.body_seq == ref.body_seq && w.warp_level == ref.warp_level &&
		w.captures == ref.captures && w.releases == ref.releases &&
		w.touchdowns == ref.touchdowns && w.liftoffs == ref.liftoffs &&
		w.burnups == ref.burnups && w.soi_enters == ref.soi_enters &&
		w.soi_exits == ref.soi_exits && w.despawns == ref.despawns &&
		w.switches == ref.switches && w.breaks_gone == ref.breaks_gone;
	CHECK_TRUE("and the world was left exactly what worldSaveClear defines as empty", left_clear);
	CHECK_TRUE("and the craft was left empty", c.count == 0);
	CHECK_TRUE("and the failure said why", err.msg[0] != '\0');
}

// ---------------------------------------------------------------------------------------
// 1. worldSaveClear leaves a genuinely empty struct, not a mostly-empty one.
// ---------------------------------------------------------------------------------------

static void testClear(void)
{
	WorldSave w;
	memset(&w, 0xAB, sizeof w);   // garbage first — see test_mission.c's identical discipline
	worldSaveClear(&w);

	CHECK_TRUE("sim_time is zero", w.sim_time == 0.0);
	CHECK_EQ_INT("primary is the Sun", w.primary, BODY_SUN);
	CHECK_EQ_INT("active names no body", w.active, -1);
	CHECK_EQ_INT("body_count is zero", w.body_count, 0);
	CHECK_EQ_INT("body_seq starts at zero", (int)w.body_seq, 0);
	CHECK_EQ_INT("warp_level is zero", w.warp_level, 0);

	CHECK_EQ_INT("captures tally is zero", w.captures, 0);
	CHECK_EQ_INT("releases tally is zero", w.releases, 0);
	CHECK_EQ_INT("touchdowns tally is zero", w.touchdowns, 0);
	CHECK_EQ_INT("liftoffs tally is zero", w.liftoffs, 0);
	CHECK_EQ_INT("burnups tally is zero", w.burnups, 0);
	CHECK_EQ_INT("soi_enters tally is zero", w.soi_enters, 0);
	CHECK_EQ_INT("soi_exits tally is zero", w.soi_exits, 0);
	CHECK_EQ_INT("despawns tally is zero", w.despawns, 0);
	CHECK_EQ_INT("switches tally is zero", w.switches, 0);
	CHECK_EQ_INT("breaks_gone tally is zero", w.breaks_gone, 0);

	CHECK_EQ_INT("mission log has no entries", w.mission.total, 0);
	CHECK_EQ_INT("mission ring head is at the start", w.mission.head, 0);
	bool no_flags_earned = true;
	for (int i = 0; i < BODIES_COUNT; i++)
		if (w.mission.earned[i] != 0)
			no_flags_earned = false;
	CHECK_TRUE("no achievement is earned anywhere", no_flags_earned);

	CHECK_TRUE("the node is not active", w.node.active == false);
	CHECK_TRUE("the node has no time", w.node.t == 0.0);
	CHECK_TRUE("the node has no prograde delta-v", w.node.dv_pro == 0.0);
	CHECK_TRUE("the node has no normal delta-v", w.node.dv_norm == 0.0);

	bool bodies_clear = true;
	for (int i = 0; i < WORLDSAVE_BODY_MAX; i++) {
		const WorldSaveBody *b = &w.body[i];
		bodies_clear = bodies_clear &&
			b->group == 0 && b->age == 0 &&
			b->com.x == 0.0 && b->com.y == 0.0 &&
			b->vel.x == 0.0 && b->vel.y == 0.0 &&
			b->rot == 0.0f && b->spin == 0.0f && b->throttle == 0.0f &&
			b->rails.on == false &&
			b->landed.landed == false && b->landed.dwell == 0.0f &&
			b->fix.angle == 0.0 && b->fix.radius == 0.0 && b->fix.rot == 0.0f &&
			b->heat.temp == 0.0f && b->heat.peak == 0.0f &&
			b->heat.glowing == false && b->heat.failed == false &&
			b->fuel_count == 0 && b->charge_count == 0;
	}
	CHECK_TRUE("every body slot is genuinely empty, not just body_count", bodies_clear);
}

// ---------------------------------------------------------------------------------------
// 2. The exact round trip: awkward, legal values, bit-exact coming back.
// ---------------------------------------------------------------------------------------

static void testRoundTrip(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave w;
	Craft c;
	buildGoodWorld(&w, &c, &s_table);

	const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
	CHECK_TRUE("a full world serialises", n > 0);
	CHECK_TRUE("the writer terminates what it wrote", n > 0 && buf[n] == '\0');
	CHECK_TRUE("the returned length is the string length", n > 0 && (size_t)n == strlen(buf));

	WorldSave w2;
	Craft c2;
	memset(&w2, 0xAB, sizeof w2);   // garbage first, so a real parse has to overwrite it all
	memset(&c2, 0xAB, sizeof c2);
	WorldSaveError err;
	const bool ok = worldSaveParse(&w2, &c2, &s_table, buf, (size_t)n, &err);
	if (!ok)
		printf("      parse error, line %d: %s\n", err.line, err.msg);
	CHECK_TRUE("and parses back", ok);
	if (!ok)
		return;

	// ---- the header scalars, each checked on its own so a copy-paste bug (one tally
	// landing in another's slot) names itself instead of hiding inside a loop's bool ----
	CHECK_TRUE("sim_time round-trips exactly", w2.sim_time == w.sim_time);
	CHECK_EQ_INT("primary round-trips", w2.primary, w.primary);
	CHECK_EQ_INT("active round-trips", w2.active, w.active);
	CHECK_EQ_INT("body_count round-trips", w2.body_count, w.body_count);
	CHECK_EQ_INT("body_seq round-trips", (int)w2.body_seq, (int)w.body_seq);
	CHECK_EQ_INT("warp_level round-trips", w2.warp_level, w.warp_level);

	CHECK_EQ_INT("captures round-trips", w2.captures, w.captures);
	CHECK_EQ_INT("releases round-trips", w2.releases, w.releases);
	CHECK_EQ_INT("touchdowns round-trips", w2.touchdowns, w.touchdowns);
	CHECK_EQ_INT("liftoffs round-trips", w2.liftoffs, w.liftoffs);
	CHECK_EQ_INT("burnups round-trips", w2.burnups, w.burnups);
	CHECK_EQ_INT("soi_enters round-trips", w2.soi_enters, w.soi_enters);
	CHECK_EQ_INT("soi_exits round-trips", w2.soi_exits, w.soi_exits);
	CHECK_EQ_INT("despawns round-trips", w2.despawns, w.despawns);
	CHECK_EQ_INT("switches round-trips", w2.switches, w.switches);
	CHECK_EQ_INT("breaks_gone round-trips", w2.breaks_gone, w.breaks_gone);

	CHECK_TRUE("the node's active flag round-trips", w2.node.active == w.node.active);
	CHECK_TRUE("the node's time round-trips exactly", w2.node.t == w.node.t);
	CHECK_TRUE("the node's prograde delta-v round-trips exactly", w2.node.dv_pro == w.node.dv_pro);
	CHECK_TRUE("the node's normal delta-v round-trips exactly", w2.node.dv_norm == w.node.dv_norm);

	// ---- the mission log: the table and the ring, both sides ----
	CHECK_EQ_INT("mission total round-trips", w2.mission.total, w.mission.total);
	CHECK_EQ_INT("mission ring head round-trips", w2.mission.head, w.mission.head);
	bool earned_same = true;
	for (int i = 0; i < BODIES_COUNT; i++)
		if (w2.mission.earned[i] != w.mission.earned[i])
			earned_same = false;
	CHECK_TRUE("every body's earned flags round-trip", earned_same);
	bool entries_same = true;
	for (int i = 0; i < MISSION_LOG_MAX; i++)
		entries_same = entries_same &&
			w2.mission.entry[i].t == w.mission.entry[i].t &&
			w2.mission.entry[i].body == w.mission.entry[i].body &&
			w2.mission.entry[i].flag == w.mission.entry[i].flag;
	CHECK_TRUE("every ring entry round-trips exactly", entries_same);
	// Checked through the real API too, not just the raw struct — the same distinction
	// test_craftfile.c draws between "the same numbers" and "the same THING".
	const MissionEntry *recent = missionRecent(&w2.mission, 0);
	CHECK_TRUE("the most recent achievement is still readable through missionRecent",
	           recent != NULL && recent->body == BODY_EARTH && recent->flag == MISSION_LEFT);

	// ---- the bodies: the bulk comparison first, then the fields a bug is most likely to
	// hide in — the three different simulation modes — named on their own ----
	bool bodies_same = (w2.body_count == w.body_count);
	for (int i = 0; i < w.body_count && bodies_same; i++) {
		const WorldSaveBody *a = &w.body[i];
		const WorldSaveBody *b = &w2.body[i];
		bool fuel_same = (a->fuel_count == b->fuel_count);
		for (int k = 0; k < a->fuel_count && fuel_same; k++)
			fuel_same = (a->fuel[k] == b->fuel[k]);

		bool charge_same = (a->charge_count == b->charge_count);
		for (int k = 0; k < a->charge_count && charge_same; k++)
			charge_same = (a->charge[k] == b->charge[k]);

		bodies_same = bodies_same &&
			a->group == b->group && a->age == b->age &&
			a->com.x == b->com.x && a->com.y == b->com.y &&
			a->vel.x == b->vel.x && a->vel.y == b->vel.y &&
			a->rot == b->rot && a->spin == b->spin && a->throttle == b->throttle &&
			a->rails.on == b->rails.on &&
			a->rails.orbit.mu == b->rails.orbit.mu &&
			a->rails.orbit.a == b->rails.orbit.a &&
			a->rails.orbit.e == b->rails.orbit.e &&
			a->rails.orbit.argp == b->rails.orbit.argp &&
			a->rails.orbit.t0 == b->rails.orbit.t0 &&
			a->rails.orbit.dir == b->rails.orbit.dir &&
			a->rails.rot == b->rails.rot && a->rails.spin == b->rails.spin &&
			a->rails.t_cap == b->rails.t_cap &&
			a->landed.landed == b->landed.landed && a->landed.dwell == b->landed.dwell &&
			a->fix.angle == b->fix.angle && a->fix.radius == b->fix.radius &&
			a->fix.rot == b->fix.rot &&
			a->heat.temp == b->heat.temp && a->heat.peak == b->heat.peak &&
			a->heat.glowing == b->heat.glowing && a->heat.failed == b->heat.failed &&
			fuel_same && charge_same;
	}
	CHECK_TRUE("every field of every body round-tripped exactly", bodies_same);

	// Named on its own as well as folded into the bulk comparison above, because "stored
	// charge is not in the save format at all" is the bug this arrived to catch and a bulk
	// boolean says only that SOMETHING moved.
	CHECK_EQ_INT("the charged body's slot count came back", w2.body[0].charge_count, 3);
	CHECK_TRUE("and its stored charge came back exactly",
	           w2.body[0].charge[0] == w.body[0].charge[0] &&
	           w2.body[0].charge[1] == w.body[0].charge[1] &&
	           w2.body[0].charge[2] == w.body[0].charge[2]);
	CHECK_EQ_INT("a body with no electrics still round-trips a count of zero",
	             w2.body[2].charge_count, 0);

	CHECK_TRUE("the on-rails body's orbit came back on rails",
	           w2.body[0].rails.on &&
	           w2.body[0].rails.orbit.a == w.body[0].rails.orbit.a &&
	           w2.body[0].rails.orbit.e == w.body[0].rails.orbit.e);
	CHECK_TRUE("the parked body's surface fix came back exactly",
	           w2.body[1].landed.landed &&
	           w2.body[1].fix.radius == w.body[1].fix.radius &&
	           w2.body[1].fix.angle == w.body[1].fix.angle);
	CHECK_TRUE("the hot body's temperature came back exactly",
	           w2.body[2].heat.glowing &&
	           w2.body[2].heat.temp == w.body[2].heat.temp &&
	           w2.body[2].heat.peak == w.body[2].heat.peak);

	// ---- the embedded craft ----
	CHECK_EQ_INT("the craft's part count round-trips", c2.count, c.count);
	bool parts_same = (c2.count == c.count);
	for (int i = 0; i < c.count && parts_same; i++) {
		// The id is compared through the TABLE, not the raw index — an index match alone
		// would not catch a parser that looked up the wrong slot but got lucky on order.
		const char *id_a = s_table.part[c.part[i].part].id;
		const char *id_b = s_table.part[c2.part[i].part].id;
		parts_same = parts_same &&
			strcmp(id_a, id_b) == 0 &&
			c.part[i].parent == c2.part[i].parent &&
			c.part[i].group == c2.part[i].group &&
			c.part[i].stage_link == c2.part[i].stage_link &&
			fabsf(c.part[i].offset.x - c2.part[i].offset.x) < 1.0e-5f &&
			fabsf(c.part[i].offset.y - c2.part[i].offset.y) < 1.0e-5f &&
			fabsf(c.part[i].rot - c2.part[i].rot) < 1.0e-5f;
	}
	CHECK_TRUE("every part of the embedded craft round-tripped", parts_same);
	CHECK_EQ_INT("the stage link survived embedding", c2.part[3].stage_link, 1);
	CHECK_NEAR_F("the rotated engine came back rotated", c2.part[4].rot, 0.5f, 1.0e-5f);
}

// ---------------------------------------------------------------------------------------
// 3. The craft travels with the world: it still flies the same, not just the same numbers.
// ---------------------------------------------------------------------------------------
//
// test 2 already checks every part field. This checks the THING a craft file actually has
// to preserve for the game to work — the stage sequence — exactly as test_craftfile.c's
// second block does for a craft saved on its own. A world save that preserved every float
// but let a parent link drift would pass test 2's field comparison and fail this one.

static void testCraftTravelsWithWorld(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave w;
	Craft a;
	buildGoodWorld(&w, &a, &s_table);   // reuses the same stack, stage link included

	const int n = worldSaveWrite(&w, &a, buf, sizeof buf);
	CHECK_TRUE("the world with its craft serialised", n > 0);

	WorldSave w2;
	Craft b;
	WorldSaveError err;
	const bool ok = worldSaveParse(&w2, &b, &s_table, buf, (size_t)n, &err);
	CHECK_TRUE("and parsed back", ok);
	if (!ok)
		return;

	StageList sa, sb;
	stageListBuild(&a, &sa);
	stageListBuild(&b, &sb);

	CHECK_EQ_INT("the reloaded craft has the same stage count", sb.count, sa.count);
	CHECK_EQ_INT("and takes the same number of activation presses",
	             stageListActivationCount(&sb), stageListActivationCount(&sa));

	bool rows_same = (sa.count == sb.count);
	for (int k = 0; k < sa.count && rows_same; k++)
		rows_same = sa.fire_slot[k] == sb.fire_slot[k] &&
		            sa.part_count[k] == sb.part_count[k] &&
		            sa.linked[k] == sb.linked[k];
	CHECK_TRUE("and fires exactly the same stages in the same order", rows_same);
}

// ---------------------------------------------------------------------------------------
// 3b. P7's docked-port link lines: additive keys, so a save without them must parse exactly
// as before, and a save with them must carry the pairs back untouched.
// ---------------------------------------------------------------------------------------

static void testDockLinks(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];
	static char buf2[WORLDSAVE_MAX_BYTES];

	// ---- zero links is byte-compatible with the pre-docking format ----
	{
		WorldSave w;
		Craft c;
		buildGoodWorld(&w, &c, &s_table);
		CHECK_EQ_INT("(setup) a good world carries no links", w.link_count, 0);

		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("a link-free world serialises", n > 0);
		CHECK_TRUE("a link-free world mentions no links",
		           findWholeToken(buf, (size_t)n, "link") == NULL);
	}

	// ---- one link survives the round trip field-exactly ----
	{
		WorldSave w;
		Craft c;
		buildGoodWorld(&w, &c, &s_table);
		w.link_count = 1;
		w.link[0].a_slot = 1;
		w.link[0].b_slot = 3;

		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("the docked world serialises", n > 0);
		CHECK_TRUE("its link line is present",
		           findWholeToken(buf, (size_t)n, "link") != NULL);

		WorldSave w2;
		Craft c2;
		WorldSaveError err;
		const bool ok = worldSaveParse(&w2, &c2, &s_table, buf, (size_t)n, &err);
		CHECK_TRUE("the docked world parses back", ok);
		if (!ok)
			return;
		CHECK_EQ_INT("the pair count came back", w2.link_count, 1);
		CHECK_EQ_INT("the pair's low slot came back", w2.link[0].a_slot, 1);
		CHECK_EQ_INT("the pair's high slot came back", w2.link[0].b_slot, 3);
	}

	// ---- every way a link can be wrong ----
	{
		WorldSave w;
		Craft c;
		buildGoodWorld(&w, &c, &s_table);
		w.link_count = 1;
		w.link[0].a_slot = 1;
		w.link[0].b_slot = 3;
		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("(setup) the linked world serialises", n > 0);

		// The WRITER side of each rule, exercised through the struct because the writer
		// is what consistent() guards: a file nothing of ours could have written is a
		// file this build should refuse to produce at all.
		w.link[0].a_slot = 3;
		w.link[0].b_slot = 1;
		CHECK_TRUE("the writer refuses a backwards pair", worldSaveWrite(&w, &c, buf2, sizeof buf2) < 0);
		w.link[0].a_slot = 2;
		w.link[0].b_slot = 2;
		CHECK_TRUE("the writer refuses a self-paired port", worldSaveWrite(&w, &c, buf2, sizeof buf2) < 0);
		w.link[0].a_slot = 0;
		w.link[0].b_slot = CRAFT_PART_MAX;
		CHECK_TRUE("the writer refuses an out-of-range slot",
		           worldSaveWrite(&w, &c, buf2, sizeof buf2) < 0);
		w.link_count = WORLDSAVE_LINK_MAX + 1;
		CHECK_TRUE("the writer refuses past the link cap", worldSaveWrite(&w, &c, buf2, sizeof buf2) < 0);

		// The PARSER side, by patching the one link line in place — found by its key,
		// not by a byte offset, so the rest of the file stays exactly what the writer
		// produced.
		memcpy(buf2, buf, (size_t)n + 1);
		char *lk = strstr(buf2, "link ");
		CHECK_TRUE("(setup) the link line was found", lk != NULL);
		if (lk) {
			memcpy(lk, "link 3 1\n", 9); // same length as "link 1 3\n"
			checkRejected("a backwards link is refused", buf2, (size_t)n, &s_table);

			memcpy(lk, "link 1 999\n", 11);
			memmove(lk + 11, lk + 9, strlen(lk + 9) + 1);
			checkRejected("an out-of-range port slot is refused", buf2,
			              (size_t)n + 2, &s_table);
		}

		// Before the header completes is where no section may start.
		char *nl = (char *)memchr(buf, '\n', (size_t)n);
		CHECK_TRUE("(setup) the file has a first line", nl != NULL);
		if (nl) {
			snprintf(buf2, sizeof buf2, "%.*s\nlink 1 3\n%s",
			         (int)(nl - buf), buf, nl + 1);
			checkRejected("a link before the header is refused",
			              buf2, strlen(buf2), &s_table);
		}
	}
}

// ---------------------------------------------------------------------------------------
// 4. Every way the file can be wrong. See the file header for how these are built without
// knowing worldsave.c's exact text grammar.
// ---------------------------------------------------------------------------------------

static void testRejections(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];
	static char buf2[WORLDSAVE_MAX_BYTES];

	// ---- the empty buffer needs no format knowledge at all ----
	checkRejected("an empty buffer is refused", "", 0, &s_table);

	// ---- a trivial, otherwise-valid file, reused for the header-level corruptions ----
	{
		WorldSave w;
		Craft c;
		worldSaveClear(&w);
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("(setup) the trivial world serialises", n > 0);

		char *nl = (char *)memchr(buf, '\n', (size_t)n);
		CHECK_TRUE("(setup) the file has a first line", nl != NULL);
		if (nl) {
			const char *rest = nl + 1;

			snprintf(buf2, sizeof buf2, "not-%s %d\n%s", WORLDSAVE_MAGIC, WORLDSAVE_VERSION, rest);
			checkRejected("the wrong magic is refused", buf2, strlen(buf2), &s_table);

			snprintf(buf2, sizeof buf2, "%s %d\n%s", WORLDSAVE_MAGIC, WORLDSAVE_VERSION + 98, rest);
			checkRejected("a version this build does not know is refused", buf2, strlen(buf2), &s_table);
		}

		// Inserted right after the header line: not a key this or any format recognises.
		size_t len2 = (size_t)n;
		memcpy(buf2, buf, len2 + 1);
		len2 = insertLineAfterFirst(buf2, len2, sizeof buf2, "definitely_not_a_real_key 42\n");
		CHECK_TRUE("(setup) the unknown-key line was inserted", len2 > 0);
		checkRejected("an unknown key line is refused", buf2, len2, &s_table);
	}

	// ---- a good, elaborate file, cut and pruned for the structural corruptions ----
	{
		WorldSave w;
		Craft c;
		buildGoodWorld(&w, &c, &s_table);
		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("(setup) the full world serialises", n > 0);

		checkRejected("a file cut in half is refused", buf, (size_t)n / 2, &s_table);

		char *craft_at = strstr(buf, "apsis-craft");
		CHECK_TRUE("(setup) the embedded craft block is findable", craft_at != NULL);
		if (craft_at)
			checkRejected("a world with no craft block is refused",
			               buf, (size_t)(craft_at - buf), &s_table);

		// The exact %.17g rendering of sim_time is located, not guessed, so this does not
		// depend on which key precedes the number — only on the format's own stated promise
		// that a double is written %.17g.
		char numtxt[64], badnum[68];
		snprintf(numtxt, sizeof numtxt, "%.17g", w.sim_time);
		snprintf(badnum, sizeof badnum, "%sx", numtxt);
		size_t lenN = (size_t)n;
		memcpy(buf2, buf, lenN + 1);
		lenN = replaceWholeToken(buf2, lenN, sizeof buf2, numtxt, badnum);
		CHECK_TRUE("(setup) sim_time's text was found and mangled", lenN > 0);
		checkRejected("a malformed number (1.5x-shaped) is refused", buf2, lenN, &s_table);
	}

	// ---- body_count vs. WORLDSAVE_BODY_MAX and vs. the records actually present ----
	//
	// One base file: three real bodies, body_count 3, and nothing else in the header equal
	// to 3, 9, 2 or 5 — chosen so the single token search below cannot land on the wrong
	// field. See findWholeToken's comment for why a token, not a byte offset.
	{
		WorldSave w;
		Craft c;
		worldSaveClear(&w);
		w.body_count = 3;
		w.active = 0;
		w.body[0] = (WorldSaveBody){0}; w.body[0].group = 0; w.body[0].age = 1;
		w.body[1] = (WorldSaveBody){0}; w.body[1].group = 1; w.body[1].age = 4;
		w.body[2] = (WorldSaveBody){0}; w.body[2].group = 6; w.body[2].age = 7;
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("(setup) the three-body world serialises", n > 0);

		size_t len2 = (size_t)n;
		memcpy(buf2, buf, len2 + 1);
		size_t mutated = replaceWholeToken(buf2, len2, sizeof buf2, "3", "9");
		CHECK_TRUE("(setup) body_count's token was found", mutated > 0);
		checkRejected("body_count past WORLDSAVE_BODY_MAX is refused", buf2, mutated, &s_table);

		memcpy(buf2, buf, len2 + 1);
		mutated = replaceWholeToken(buf2, len2, sizeof buf2, "3", "2");
		CHECK_TRUE("(setup) body_count's token was found", mutated > 0);
		checkRejected("body_count undercounting the records present is refused",
		              buf2, mutated, &s_table);

		memcpy(buf2, buf, len2 + 1);
		mutated = replaceWholeToken(buf2, len2, sizeof buf2, "3", "5");
		CHECK_TRUE("(setup) body_count's token was found", mutated > 0);
		checkRejected("body_count overcounting the records present is refused",
		              buf2, mutated, &s_table);
	}

	// ---- active >= body_count ----
	{
		WorldSave w;
		Craft c;
		worldSaveClear(&w);
		w.body_count = 4;
		w.active = 3;   // valid: the last of four
		// P24: the groups were 100 + i, picked only so three digits could not alias a bare
		// "3" or "4". A group is now range-checked against CRAFT_GROUP_MAX, so 100 makes the
		// world unwritable — and the "(setup) serialises" check below caught it while the
		// UNGUARDED use of `n` two lines later turned a -1 into a (size_t)-1 and segfaulted
		// inside memmove. Hence both changes here: legal group ids, and a hard stop if the
		// setup ever fails again.
		//
		// 5, 6, 7 and 0 keep the disambiguation the old numbers were for: none of them is a
		// bare "3", and the ages are three digits, so the first whole "3" in the file after
		// the header line is still `active`'s.
		static const int group_id[4] = { 5, 6, 7, 0 };
		for (int i = 0; i < 4; i++) {
			w.body[i] = (WorldSaveBody){0};
			w.body[i].group = group_id[i];
			w.body[i].age   = 200 + i;
		}
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("(setup) the four-body world serialises", n > 0);
		if (n <= 0)
			return;

		const size_t mutated = replaceWholeToken(buf, (size_t)n, sizeof buf, "3", "4");
		CHECK_TRUE("(setup) active's token was found", mutated > 0);
		checkRejected("an active index >= body_count is refused", buf, mutated, &s_table);
	}

	// ---- primary out of range, both directions ----
	{
		WorldSave w;
		Craft c;
		worldSaveClear(&w);
		w.primary = BODY_MARS;   // 5 — distinct from every other field, which stays at 0/-1
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("(setup) the world with a non-Earth primary serialises", n > 0);

		size_t len2 = (size_t)n;
		memcpy(buf2, buf, len2 + 1);
		size_t mutated = replaceWholeToken(buf2, len2, sizeof buf2, "5", "-1");
		CHECK_TRUE("(setup) primary's token was found", mutated > 0);
		checkRejected("a negative primary is refused", buf2, mutated, &s_table);

		memcpy(buf2, buf, len2 + 1);
		// BODIES_COUNT, which P5 moved from 8 to 10 by appending Jupiter and Saturn.
		// Spelled out rather than stringified from the macro because what is being
		// checked is that the parser refuses ONE PAST the table — if this literal ever
		// silently disagrees with BODIES_COUNT the case stops testing the boundary and
		// starts testing an index that is merely large.
		CHECK_EQ_INT("(setup) the literal below is still one past the table",
		             BODIES_COUNT, 10);
		mutated = replaceWholeToken(buf2, len2, sizeof buf2, "5", "10");
		CHECK_TRUE("(setup) primary's token was found", mutated > 0);
		checkRejected("a primary >= BODIES_COUNT is refused", buf2, mutated, &s_table);
	}

	// ---- a fuel line whose count exceeds CRAFT_PART_MAX ----
	{
		WorldSave w;
		Craft c;
		worldSaveClear(&w);
		w.body_count = 1;
		w.active = 0;
		w.body[0] = (WorldSaveBody){0};
		w.body[0].fuel_count = 77;   // <= CRAFT_PART_MAX(160), and unlike anything else here
		craftInit(&c, &s_table);
		craftSetRoot(&c, "tank_small");
		const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
		CHECK_TRUE("(setup) the one-body world with 77 fuel slots serialises", n > 0);

		const size_t mutated = replaceWholeToken(buf, (size_t)n, sizeof buf, "77", "999");
		CHECK_TRUE("(setup) fuel_count's token was found", mutated > 0);
		checkRejected("a fuel line past CRAFT_PART_MAX is refused", buf, mutated, &s_table);
	}
}

// ---------------------------------------------------------------------------------------
// 5. worldSaveWrite refuses to truncate.
// ---------------------------------------------------------------------------------------

static void testWriteRefusesTruncation(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave w;
	Craft c;
	buildGoodWorld(&w, &c, &s_table);

	CHECK_TRUE("(setup) the full world fits in its own max buffer",
	           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);

	const size_t too_small[] = { 0, 1, 32, 256, 1024 };
	for (size_t i = 0; i < sizeof too_small / sizeof too_small[0]; i++) {
		char name[96];
		snprintf(name, sizeof name, "cap %zu is refused, not truncated", too_small[i]);
		CHECK_EQ_INT(name, worldSaveWrite(&w, &c, buf, too_small[i]), -1);
	}

	CHECK_EQ_INT("a null world is refused", worldSaveWrite(NULL, &c, buf, sizeof buf), -1);
	CHECK_EQ_INT("a null craft is refused", worldSaveWrite(&w, NULL, buf, sizeof buf), -1);
	CHECK_EQ_INT("a null output pointer is refused", worldSaveWrite(&w, &c, NULL, sizeof buf), -1);
}

// ---------------------------------------------------------------------------------------
// 6. worldSaveWrite validates `w` itself, not just `cap`.
// ---------------------------------------------------------------------------------------

static void testWriteValidatesInput(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave good;
	Craft c;
	buildGoodWorld(&good, &c, &s_table);
	CHECK_TRUE("(setup) the baseline world is itself valid to write",
	           worldSaveWrite(&good, &c, buf, sizeof buf) > 0);

	{
		WorldSave w = good;
		w.body_count = WORLDSAVE_BODY_MAX + 1;
		CHECK_EQ_INT("body_count past WORLDSAVE_BODY_MAX is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.active = w.body_count;   // one past the last real body — names nothing
		CHECK_EQ_INT("an active index naming no body is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.primary = -1;
		CHECK_EQ_INT("a negative primary is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.primary = BODIES_COUNT;
		CHECK_EQ_INT("a primary >= BODIES_COUNT is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].fuel_count = CRAFT_PART_MAX + 1;
		CHECK_EQ_INT("a fuel_count past CRAFT_PART_MAX is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].charge_count = CRAFT_PART_MAX + 1;
		CHECK_EQ_INT("a charge_count past CRAFT_PART_MAX is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	// P24 — the body's GROUP, which had no range test anywhere: not here, not in the parser.
	// It is the same field, with the same ceiling, that sim/craftfile.c was just taught to
	// check. The consequence differs though, and is worse: scene/world.c hands sb->group
	// straight to craftBodyInit, which finds no parts in a group that cannot exist and fails
	// the WHOLE load — so one bad number throws away every other body, the mission log and
	// the tallies, and drops the player into a fresh world.
	{
		WorldSave w = good;
		w.body[0].group = -1;
		CHECK_EQ_INT("a negative body group is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].group = CRAFT_GROUP_MAX;
		CHECK_EQ_INT("a body group at the island ceiling is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	// P24 — a link slot must name a part the accompanying craft ACTUALLY HAS, not merely a
	// slot number inside CRAFT_PART_MAX. sim/docking.c copies the pair unchecked and
	// scene/world.c then reads s_ship.part[slot].group on it: inside the fixed array, so no
	// crash, but reading whatever the last craft left in that slot.
	{
		WorldSave w = good;
		w.link_count = 1;
		w.link[0].a_slot = 0;
		w.link[0].b_slot = c.count;   // one past the last real part
		CHECK_EQ_INT("a link naming a slot the craft does not have is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.link_count = 1;
		w.link[0].a_slot = 0;
		w.link[0].b_slot = c.count - 1;   // the LAST real part: legal, and the control arm
		CHECK_TRUE("while a link naming the craft's last real part is still written",
		           worldSaveWrite(&w, &c, buf, sizeof buf) > 0);
	}
}

// ---------------------------------------------------------------------------------------
// 6.5. P24, wave 7: worldSaveWrite refuses a NaN or an infinity, not just an out-of-range int.
// ---------------------------------------------------------------------------------------
//
// consistent() checked every INT field in a WorldSave and not one float or double. The read
// side, asDouble/asFloatV further down this file, rejects a NaN or an infinity from the TEXT
// with isfinite() — but nothing stopped a live in-memory WorldSave carrying one from reaching
// worldSaveWrite directly, skipping the parser entirely. worldStoreSave writes to a temp file
// and renames it over the real one, so that write would have serialized the NaN, silently
// overwritten the player's last good save, and the corruption would only surface on the NEXT
// load — by which point the good save is already gone.
//
// One mutation per field, each on its own copy of `good`, exactly like testWriteValidatesInput
// above — plus a positive control at the end confirming the baseline itself still writes, so
// this suite can tell "the fix rejects bad input" apart from "the fix rejects everything".
static void testWriteRefusesNonFinite(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave good;
	Craft c;
	buildGoodWorld(&good, &c, &s_table);
	CHECK_TRUE("(setup) the baseline world is itself valid to write",
	           worldSaveWrite(&good, &c, buf, sizeof buf) > 0);

	{
		WorldSave w = good;
		w.sim_time = (double)NAN;
		CHECK_EQ_INT("a NaN sim_time is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.sim_time = (double)INFINITY;
		CHECK_EQ_INT("an infinite sim_time is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.node.t = (double)NAN;
		CHECK_EQ_INT("a NaN node.t is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.node.dv_pro = (double)NAN;
		CHECK_EQ_INT("a NaN node.dv_pro is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.node.dv_norm = (double)NAN;
		CHECK_EQ_INT("a NaN node.dv_norm is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		// Every ring slot is written, not just the ones head/total say are live — slot 15 is
		// not one buildGoodWorld touched, which is exactly the slot a "only check the used
		// entries" fix would miss.
		WorldSave w = good;
		w.mission.entry[15].t = (double)NAN;
		CHECK_EQ_INT("a NaN mission log entry, even an unused ring slot, is refused",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].com.x = (double)NAN;
		CHECK_EQ_INT("a NaN body com.x is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].vel.y = (double)NAN;
		CHECK_EQ_INT("a NaN body vel.y is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].rot = (float)NAN;
		CHECK_EQ_INT("a NaN body rot is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].spin = (float)NAN;
		CHECK_EQ_INT("a NaN body spin is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].throttle = (float)NAN;
		CHECK_EQ_INT("a NaN body throttle is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].rails.orbit.a = (double)NAN;
		CHECK_EQ_INT("a NaN rails.orbit.a is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].rails.t_cap = (double)NAN;
		CHECK_EQ_INT("a NaN rails.t_cap is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].rails.rot = (float)NAN;
		CHECK_EQ_INT("a NaN rails.rot is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[1].landed.dwell = (float)NAN;
		CHECK_EQ_INT("a NaN landed.dwell is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[1].fix.angle = (double)NAN;
		CHECK_EQ_INT("a NaN fix.angle is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[1].fix.radius = (double)NAN;
		CHECK_EQ_INT("a NaN fix.radius is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[2].heat.temp = (float)NAN;
		CHECK_EQ_INT("a NaN heat.temp is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[2].heat.peak = (float)NAN;
		CHECK_EQ_INT("a NaN heat.peak is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].fuel[0] = (float)NAN;
		CHECK_EQ_INT("a NaN fuel[0] is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}
	{
		WorldSave w = good;
		w.body[0].charge[1] = (float)NAN;
		CHECK_EQ_INT("a NaN charge[1] is refused at write time",
		             worldSaveWrite(&w, &c, buf, sizeof buf), -1);
	}

	// The positive control: after all of the above, the untouched baseline still writes.
	// Without this, a `consistent()` that had regressed to "always return false" would pass
	// every assertion in this function.
	CHECK_TRUE("(control) the untouched baseline still writes after the fix",
	           worldSaveWrite(&good, &c, buf, sizeof buf) > 0);
}

// ---------------------------------------------------------------------------------------
// 7. A zero-body world — the state a world is in before anything is spawned.
// ---------------------------------------------------------------------------------------

static void testZeroBodyWorld(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];

	WorldSave w;
	Craft c;
	worldSaveClear(&w);           // body_count 0, active -1 — pinned by testClear already
	craftInit(&c, &s_table);      // no parts either: nothing has been designed yet

	const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
	CHECK_TRUE("an empty world still writes a header", n > 0);

	WorldSave w2;
	Craft c2;
	memset(&w2, 0xAB, sizeof w2);
	memset(&c2, 0xAB, sizeof c2);
	WorldSaveError err;
	CHECK_TRUE("and parses back", worldSaveParse(&w2, &c2, &s_table, buf, (size_t)n, &err));

	CHECK_EQ_INT("body_count comes back zero", w2.body_count, 0);
	CHECK_EQ_INT("active comes back -1", w2.active, -1);
	CHECK_EQ_INT("primary comes back the Sun", w2.primary, BODY_SUN);
	CHECK_TRUE("sim_time comes back zero", w2.sim_time == 0.0);
	CHECK_EQ_INT("the craft comes back with no parts", c2.count, 0);
}

// ---------------------------------------------------------------------------------------
// 8. P5: a world saved BEFORE Jupiter and Saturn existed still loads.
//
// This is the case the whole version bump exists for, and it is the one that cannot be
// checked by round-tripping the current build against itself — a writer and a parser that
// agree with each other agree just as happily when both are wrong.
//
// WHY THE OLD FILE IS MANUFACTURED AND NOT CHECKED IN. There is no version-1 fixture in the
// repo to load, and inventing one by hand would mean hand-typing the whole grammar (every
// header key, sixteen `mlog` lines and an embedded craft block) — a fixture that could drift
// from what version 1 actually wrote without anything noticing. So this follows the same
// discipline the malformed cases at the top of this file use: generate a REAL file with
// worldSaveWrite, then edit it at the byte level using only what worldsave.h commits to.
// The two edits are exactly the two ways version 2 differs from version 1, and nothing else:
//
//   1. the version digit on the header line;
//   2. the `mission` line carrying WORLDSAVE_V1_BODIES earned values instead of
//      BODIES_COUNT of them.
//
// Everything else in a version-1 file is byte-for-byte a version-2 file, because the enum in
// sim/bodies.h is append-only — that is the property being relied on, and the assertions
// below are what stop it being merely assumed.
// ---------------------------------------------------------------------------------------

// Rewrites `text` in place into the bytes version 1 would have produced. Returns the new
// length, or 0 if the buffer was not the shape this expects.
//
// The 0 return matters as much as the rewrite: a downgrade that quietly did nothing would
// leave the section below feeding a version-2 file to a version-2 parser and passing for
// entirely the wrong reason, so every call site checks it and the two "(setup)" assertions
// after the call confirm the file really did change.
// P24. Rewrites `text` in place into the bytes version 2 would have produced. Returns the
// new length, or 0 if the buffer was not the shape this expects.
//
// Version 3 differs from version 2 in exactly one way: a `charge` line per body. So the
// downgrade is the header digit plus the removal of those lines — and removing them is the
// whole point, because a version-2 world on a player's SD card genuinely has no record of
// how full its batteries were, and the question this answers is what the build does when it
// meets one.
static size_t downgradeToV2(char *text, size_t len)
{
	// Written out in full rather than searched for, so that a change to WORLDSAVE_VERSION
	// that this helper has not been taught about returns 0 instead of mangling byte 12.
	static const char v3_header[] = WORLDSAVE_MAGIC " 3\n";
	const size_t hdr_n = sizeof v3_header - 1;
	if (len < hdr_n || memcmp(text, v3_header, hdr_n) != 0)
		return 0;
	text[hdr_n - 2] = '2';

	// Every `charge` line, cut whole including its newline. Matched only at a line start
	// (the preceding byte is a '\n') so that the word appearing anywhere else — inside the
	// craft block, say — cannot take a bite out of an unrelated line.
	int cut_lines = 0;
	for (char *p = text; p + 8 <= text + len; ) {
		if (*p == '\n' && memcmp(p + 1, "charge ", 7) == 0) {
			char *eol = (char *)memchr(p + 1, '\n', len - (size_t)(p + 1 - text));
			if (!eol)
				return 0;              // an unterminated last line: not our format
			const size_t tail = len - (size_t)(eol - text);
			memmove(p, eol, tail + 1); // +1 carries the NUL along
			len -= (size_t)(eol - p);
			cut_lines++;
			continue;                  // p stays put: the next line is now under it
		}
		p++;
	}
	if (cut_lines == 0)
		return 0;                      // nothing was cut — this file never had the line

	return len;
}

static size_t downgradeToV1(char *text, size_t len)
{
	// --- 1. version 3 down to version 2, which is the header digit and the charge lines --
	len = downgradeToV2(text, len);
	if (len == 0)
		return 0;

	// --- 2. the header line ---------------------------------------------------------
	static const char v2_header[] = WORLDSAVE_MAGIC " 2\n";
	const size_t hdr_n = sizeof v2_header - 1;
	if (len < hdr_n || memcmp(text, v2_header, hdr_n) != 0)
		return 0;
	text[hdr_n - 2] = '1';

	// --- 3. the mission line --------------------------------------------------------
	char *m = NULL;
	for (char *p = text; p + 9 <= text + len; p++) {
		if (*p == '\n' && memcmp(p + 1, "mission ", 8) == 0) {
			m = p + 1;
			break;
		}
	}
	if (!m)
		return 0;

	char *eol = (char *)memchr(m, '\n', len - (size_t)(m - text));
	if (!eol)
		return 0;

	// Walk past the key, `head`, `total` and the first WORLDSAVE_V1_BODIES earned values,
	// then cut the rest of the line. Token-walked rather than counted in bytes because an
	// earned value is one to three characters wide depending on which flags are set.
	char *cut = m;
	for (int i = 0; i < 3 + WORLDSAVE_V1_BODIES; i++) {
		while (cut < eol && *cut == ' ')
			cut++;
		if (cut >= eol)
			return 0;              // shorter than version 1's own line: not our format
		while (cut < eol && *cut != ' ')
			cut++;
	}
	if (cut >= eol)
		return 0;                  // nothing left to cut — the line was never widened

	const size_t tail = len - (size_t)(eol - text);
	memmove(cut, eol, tail + 1);   // +1 carries the NUL along
	return len - (size_t)(eol - cut);
}

static void testVersion1SaveStillLoads(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];
	// P24: renamed from v2copy. It is a copy of whatever THIS build writes, which is now
	// version 3 — a name that pins it to one version is a name that goes quietly wrong the
	// next time the format moves, which is the second time it has now happened here.
	static char curcopy[WORLDSAVE_MAX_BYTES];

	WorldSave w;
	Craft c;
	buildGoodWorld(&w, &c, &s_table);

	// Achievements chosen so the three ways this can go wrong are all distinguishable:
	// carried across, zeroed, or shifted. Deimos is index 7 — the LAST body a version-1
	// file has a column for, so an off-by-one in the width drops it. Phobos, index 6, is
	// left deliberately empty so a shift by one would show up as a flag appearing where
	// nothing was earned. Jupiter is index 8, which version 1 has no column for at all.
	missionEarn(&w.mission, BODY_DEIMOS,  MISSION_ARRIVED, 600.0);
	missionEarn(&w.mission, BODY_JUPITER, MISSION_ARRIVED, 700.0);
	CHECK_TRUE("(setup) Phobos's column is deliberately empty",
	           w.mission.earned[BODY_PHOBOS] == 0);

	const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
	CHECK_TRUE("(setup) the current build writes a world", n > 0);
	if (n <= 0)
		return;
	memcpy(curcopy, buf, (size_t)n + 1);

	// THE CONTROL ARM. The untouched current-version file must load, in this same test, so
	// that a red result below can only mean the migration — not the format, the craft block
	// or the part table.
	{
		WorldSave wc;
		Craft cc;
		WorldSaveError e;
		CHECK_TRUE("the current-version file this was made from loads (control)",
		           worldSaveParse(&wc, &cc, &s_table, curcopy, (size_t)n, &e));
		CHECK_TRUE("and Jupiter's flag is present in it, as versions past 1 can express",
		           (wc.mission.earned[BODY_JUPITER] & MISSION_ARRIVED) != 0);
	}

	// P24 — THE VERSION-2 ARM, run before the version-1 one because it is the smaller step
	// and because a red here localises the failure to the charge line alone. A version-2
	// world is one written before stored charge was in the format at all: it must still
	// load, and every body must come back saying it has NO recorded charge, which is what
	// makes scene/world.c leave craftPowerInit's full batteries alone. Anything else would
	// be an invented number presented as a measurement.
	{
		static char v2[WORLDSAVE_MAX_BYTES];
		memcpy(v2, curcopy, (size_t)n + 1);

		const size_t n2 = downgradeToV2(v2, (size_t)n);
		CHECK_TRUE("(setup) a version 3 file downgrades to the bytes version 2 wrote", n2 > 0);
		CHECK_TRUE("(setup) and it really is shorter — the charge lines went away",
		           n2 > 0 && n2 < (size_t)n);
		if (n2 > 0) {
			CHECK_TRUE("(setup) the file now says version 2",
			           memcmp(v2, WORLDSAVE_MAGIC " 2\n",
			                  sizeof(WORLDSAVE_MAGIC " 2\n") - 1) == 0);

			WorldSave      w2v;
			Craft          c2v;
			WorldSaveError e2;
			memset(&w2v, 0xAB, sizeof w2v);   // garbage first: a half-fill cannot pass
			const bool ok2 = worldSaveParse(&w2v, &c2v, &s_table, v2, n2, &e2);
			if (!ok2)
				printf("      parse error, line %d: %s\n", e2.line, e2.msg);
			CHECK_TRUE("a version 2 world, written before charge existed, still loads", ok2);
			if (ok2) {
				CHECK_EQ_INT("and all three of its bodies came back", w2v.body_count, 3);
				bool no_charge = true;
				for (int i = 0; i < w2v.body_count; i++)
					no_charge = no_charge && w2v.body[i].charge_count == 0;
				CHECK_TRUE("and every body reports no recorded charge, not a guessed one",
				           no_charge);
				CHECK_TRUE("while its propellant is untouched by the migration",
				           w2v.body[0].fuel_count == 2 &&
				           w2v.body[0].fuel[0] == w.body[0].fuel[0]);
			}
		}
	}

	const size_t v1 = downgradeToV1(buf, (size_t)n);
	CHECK_TRUE("(setup) it downgrades to the bytes version 1 would have produced", v1 > 0);
	if (v1 == 0)
		return;
	CHECK_TRUE("(setup) the file now says version 1",
	           memcmp(buf, WORLDSAVE_MAGIC " 1\n", sizeof(WORLDSAVE_MAGIC " 1\n") - 1) == 0);
	CHECK_TRUE("(setup) and it really is shorter — two earned values went away",
	           v1 < (size_t)n);

	WorldSave w2;
	Craft c2;
	memset(&w2, 0xAB, sizeof w2);   // garbage first: a parser that half-fills cannot pass
	memset(&c2, 0xAB, sizeof c2);
	WorldSaveError err;
	err.line = -1;
	err.msg[0] = '\0';
	const bool ok = worldSaveParse(&w2, &c2, &s_table, buf, v1, &err);
	if (!ok)
		printf("      parse error, line %d: %s\n", err.line, err.msg);
	CHECK_TRUE("A WORLD SAVED BEFORE JUPITER EXISTED STILL LOADS", ok);
	if (!ok)
		return;

	// ---- the earned[] table: the only thing the two versions disagree about ----
	bool old_columns_intact = true;
	for (int i = 0; i < WORLDSAVE_V1_BODIES; i++)
		if (w2.mission.earned[i] != w.mission.earned[i])
			old_columns_intact = false;
	CHECK_TRUE("every body the old file knew about came back with the same flags",
	           old_columns_intact);

	// Named individually, because a loop's bool cannot tell "all eight matched" from "all
	// eight were zero and so were the originals".
	CHECK_EQ_INT("Earth's three flags survived", (int)w2.mission.earned[BODY_EARTH],
	             (int)(MISSION_ARRIVED | MISSION_ORBIT | MISSION_LEFT));
	CHECK_EQ_INT("Mars's flag survived", (int)w2.mission.earned[BODY_MARS],
	             (int)MISSION_ARRIVED);
	CHECK_EQ_INT("the Moon's flag survived", (int)w2.mission.earned[BODY_MOON],
	             (int)MISSION_LANDED);
	CHECK_EQ_INT("Deimos — the LAST column version 1 had — survived",
	             (int)w2.mission.earned[BODY_DEIMOS], (int)MISSION_ARRIVED);
	CHECK_EQ_INT("and Phobos, one before it, is still empty — nothing shifted",
	             (int)w2.mission.earned[BODY_PHOBOS], 0);

	// The two new columns are absent from the file, which reads as "nothing earned there",
	// because that is what it means: the player never went, the planet did not exist.
	CHECK_EQ_INT("Jupiter's column reads empty — the old file had none",
	             (int)w2.mission.earned[BODY_JUPITER], 0);
	CHECK_EQ_INT("and so does Saturn's", (int)w2.mission.earned[BODY_SATURN], 0);

	// ---- and NOTHING ELSE changed. The append-only enum is what makes this true, so it
	// is asserted rather than assumed: an old `primary` and an old mission-log body index
	// still name the same worlds they named when they were written. ----
	CHECK_EQ_INT("primary still names Mars, the same index it always did",
	             w2.primary, BODY_MARS);
	CHECK_TRUE("sim_time is bit-exact", w2.sim_time == w.sim_time);
	CHECK_EQ_INT("body_count is unchanged", w2.body_count, w.body_count);
	CHECK_EQ_INT("active is unchanged", w2.active, w.active);
	CHECK_EQ_INT("warp_level is unchanged", w2.warp_level, w.warp_level);
	CHECK_EQ_INT("the tallies are unchanged", w2.breaks_gone, w.breaks_gone);
	CHECK_EQ_INT("the mission ring head is unchanged", w2.mission.head, w.mission.head);
	CHECK_EQ_INT("and its total is unchanged", w2.mission.total, w.mission.total);

	bool ring_same = true;
	for (int i = 0; i < MISSION_LOG_MAX; i++)
		ring_same = ring_same &&
			w2.mission.entry[i].t    == w.mission.entry[i].t &&
			w2.mission.entry[i].body == w.mission.entry[i].body &&
			w2.mission.entry[i].flag == w.mission.entry[i].flag;
	CHECK_TRUE("every mission-log line came back naming the same body", ring_same);

	CHECK_EQ_INT("the embedded craft came back whole", c2.count, c.count);
	CHECK_TRUE("body 0 is still on rails where it was",
	           w2.body[0].rails.on && w2.body[0].rails.orbit.a == w.body[0].rails.orbit.a);

	// ---- the direction that MUST still fail: a file from a build that does not exist ----
	{
		static char future[WORLDSAVE_MAX_BYTES];
		memcpy(future, curcopy, (size_t)n + 1);
		future[sizeof(WORLDSAVE_MAGIC " ") - 1] = '4';   // P24: 3 is a version that now EXISTS
		checkRejected("a version this build has never heard of is still refused",
		              future, (size_t)n, &s_table);
	}
}

// ---------------------------------------------------------------------------------------
// P24 — NOT A NUMBER IS NOT A NUMBER.
//
// `strtod` is C99-conformant and therefore parses "nan", "inf" and "infinity" happily, and
// returns HUGE_VAL with errno ERANGE on something like 9e999. The parser's asDouble only
// asked whether the WHOLE token was consumed, which all of those satisfy — so a save file
// carrying `time nan` loaded cleanly and handed a NaN straight to the orbital integrator,
// where it spreads to every position it touches and never comes back. A craft that vanishes
// on load with no error is the worst possible shape for this: nothing says the file was bad.
//
// The values are written into a REAL file the writer produced, one field at a time, so the
// test cannot pass by rejecting the surrounding format instead of the value. A control arm
// loads the untouched buffer first, for the reason the migration test states: a red below can
// then only mean the value.
//
// Written with a helper that finds a "key value" line and rewrites just the value, because
// spelling out whole save files inline would pin the FORMAT and this test is about one token.
static bool rewriteValue(char *text, const char *key, const char *value)
{
	const size_t keyn = strlen(key);
	for (char *p = text; *p; p++) {
		if (p != text && p[-1] != '\n')
			continue;
		if (strncmp(p, key, keyn) != 0 || p[keyn] != ' ')
			continue;

		char *eol = strchr(p, '\n');
		if (!eol)
			return false;

		// The replacement must not be longer than the line it replaces, so the tail can be
		// moved with a plain memmove and the length the caller already has stays right. Every
		// value this test substitutes is shorter than the number the writer emitted.
		const size_t valn = strlen(value);
		char *val = p + keyn + 1;
		if (valn > (size_t)(eol - val))
			return false;

		memcpy(val, value, valn);
		memmove(val + valn, eol, strlen(eol) + 1);
		return true;
	}
	return false;
}

static void testNonFiniteValuesRefused(void)
{
	static char buf[WORLDSAVE_MAX_BYTES];
	static char scratch[WORLDSAVE_MAX_BYTES];

	WorldSave w;
	Craft     c;
	worldSaveClear(&w);
	craftInit(&c, &s_table);

	w.sim_time = 1234.5;
	w.primary  = BODY_EARTH;

	const int n = worldSaveWrite(&w, &c, buf, sizeof buf);
	CHECK_TRUE("(setup) a world to corrupt one field of writes", n > 0);
	if (n <= 0)
		return;

	{
		WorldSave      wc;
		Craft          cc;
		WorldSaveError e;
		CHECK_TRUE("the untouched file loads (control)",
		           worldSaveParse(&wc, &cc, &s_table, buf, (size_t)n, &e));
	}

	static const struct { const char *value; const char *why; } BAD[] = {
		{ "nan",  "a save saying the sim time is nan is refused" },
		{ "inf",  "a save saying the sim time is inf is refused" },
		{ "-inf", "a save saying the sim time is -inf is refused" },
		{ "9e999", "a save whose sim time overflows a double is refused" },
	};

	for (size_t i = 0; i < sizeof BAD / sizeof BAD[0]; i++) {
		memcpy(scratch, buf, (size_t)n + 1);
		if (!rewriteValue(scratch, "time", BAD[i].value)) {
			CHECK_TRUE("(setup) the time line was found and rewritten", false);
			continue;
		}
		checkRejected(BAD[i].why, scratch, strlen(scratch), &s_table);
	}

	// AND THE ORDINARY NUMBER STILL LOADS. Without this the whole section could be passed by
	// an asDouble that refused everything — see the project's own rule that a check which
	// cannot go green proves as little as one that cannot go red.
	{
		memcpy(scratch, buf, (size_t)n + 1);
		CHECK_TRUE("(setup) an ordinary value rewrites too",
		           rewriteValue(scratch, "time", "12"));

		WorldSave      wg;
		Craft          cg;
		WorldSaveError e;
		CHECK_TRUE("a finite sim time is still accepted",
		           worldSaveParse(&wg, &cg, &s_table, scratch, strlen(scratch), &e));
		CHECK_TRUE("...and it is the value that was written",
		           wg.sim_time == 12.0);
	}
}

// ---------------------------------------------------------------------------------------

void test_worldsave(void);

void test_worldsave(void)
{
	printf("\n-- world save format (8.6) --\n");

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

	testClear();
	testRoundTrip();
	testCraftTravelsWithWorld();
	testDockLinks();
	testRejections();
	testWriteRefusesTruncation();
	testWriteValidatesInput();
	testWriteRefusesNonFinite();
	testZeroBodyWorld();
	testVersion1SaveStillLoads();
	testNonFiniteValuesRefused();
}
