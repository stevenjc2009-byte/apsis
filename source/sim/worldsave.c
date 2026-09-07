#include "sim/worldsave.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/bodies.h"

// The append-only rule on sim/bodies.h's enum, enforced rather than trusted. Every version
// this file can read is a PREFIX of the current table, so a row may only ever be added to
// the end; the day somebody removes one, a version-1 file's eighth earned value would be
// written past the end of `mission.earned[]` and the first symptom would be a corrupted
// neighbouring field, not a failed load.
_Static_assert(WORLDSAVE_V1_BODIES <= BODIES_COUNT,
               "sim/bodies.h's body enum is append-only: a row was removed");

// ---------------------------------------------------------------------------
// Shared
// ---------------------------------------------------------------------------

// The keys, named once so the writer and the parser cannot disagree about a spelling. That
// is not hypothetical tidiness: a writer emitting `tally` and a parser expecting `tallies`
// produces a file that saves cleanly and refuses to load, and the only symptom is a lost
// world.
#define KEY_TIME    "time"
#define KEY_PRIMARY "primary"
#define KEY_ACTIVE  "active"
#define KEY_COUNT   "count"
#define KEY_SEQ     "seq"
#define KEY_WARP    "warp"
#define KEY_TALLY   "tally"
#define KEY_NODE    "node"
#define KEY_MISSION "mission"
#define KEY_MLOG    "mlog"
#define KEY_BODY    "body"
#define KEY_RAILS   "rails"
#define KEY_LAND    "land"
#define KEY_HEAT    "heat"
#define KEY_FUEL    "fuel"
#define KEY_CHARGE  "charge"   // P24, version 3. The `fuel` line's twin.
#define KEY_LINK    "link"

// Which of a body's four sub-records have been seen. A body is not complete until all of
// them have, and the parser refuses a file where one is missing — a body restored with its
// `rails` line dropped would come back off rails at orbital speed, which Box2D would step,
// and the craft would be somewhere else entirely one frame later.
enum {
	GOT_RAILS = 1 << 0,
	GOT_LAND  = 1 << 1,
	GOT_HEAT  = 1 << 2,
	GOT_FUEL  = 1 << 3,
	// P24. Deliberately NOT in GOT_ALL: a version-1 or version-2 file has no `charge` line
	// at all, and demanding one would stop every world already on a player's SD card from
	// loading. The bit exists only to catch the same line twice for one body.
	GOT_CHARGE = 1 << 4,
	GOT_ALL   = GOT_RAILS | GOT_LAND | GOT_HEAT | GOT_FUEL
};

// Which of the header scalars have been seen. Same reason: a file missing `time` would load
// at the epoch, and every craft on rails would be wherever it was when the world began.
enum {
	HDR_TIME    = 1 << 0,
	HDR_PRIMARY = 1 << 1,
	HDR_ACTIVE  = 1 << 2,
	HDR_COUNT   = 1 << 3,
	HDR_SEQ     = 1 << 4,
	HDR_WARP    = 1 << 5,
	HDR_TALLY   = 1 << 6,
	HDR_NODE    = 1 << 7,
	HDR_MISSION = 1 << 8,
	HDR_ALL     = HDR_TIME | HDR_PRIMARY | HDR_ACTIVE | HDR_COUNT | HDR_SEQ |
	              HDR_WARP | HDR_TALLY | HDR_NODE | HDR_MISSION
};

void worldSaveClear(WorldSave *w)
{
	if (!w)
		return;

	memset(w, 0, sizeof *w);

	// Not zero. Zero is a valid body index (index 0 is the flown craft), so a cleared world
	// claiming to be flying body 0 out of nothing would be a world one despawn away from
	// reading a body that is not there. -1 is the "none" the header documents.
	w->active = -1;
}

// Everything this module has to agree about with itself: the invariants that make a
// WorldSave loadable. Used by the writer to refuse to emit a broken world and by the parser
// to refuse to accept one, so a file can never be produced that this build would reject —
// and, more usefully, a file hand-edited into an impossible state is caught on the way in
// rather than at the frame that dereferences it.
// P24: `c` is the craft this world travels with, and it is not optional. Two of the checks
// below are about slots and groups, and a slot number is only meaningful against the craft
// that has the slots — CRAFT_PART_MAX is the size of the array, not the number of parts in
// it, and checking against the array is checking that a read stays in bounds rather than
// that it means anything.
static bool consistent(const WorldSave *w, const Craft *c)
{
	if (!c)
		return false;

	if (w->body_count < 0 || w->body_count > WORLDSAVE_BODY_MAX)
		return false;
	if (w->active < -1 || w->active >= w->body_count)
		return false;
	if (w->primary < 0 || w->primary >= BODIES_COUNT)
		return false;
	if (w->warp_level < 0)
		return false;
	if (w->mission.head < 0 || w->mission.head >= MISSION_LOG_MAX)
		return false;
	if (w->mission.total < 0)
		return false;

	// P24, wave 7: every field above is an int, and every int here was already checked
	// against a real range. Every FLOAT and DOUBLE field in a WorldSave was checked against
	// nothing — asDouble/asFloatV, the read side of this same format, reject a NaN or an
	// infinity from the text with isfinite() (see below), but nothing stopped this struct
	// being built directly by the live sim, bypassing that parser entirely, and then handed
	// to worldSaveWrite. consistent() is worldSaveWrite's ONLY gate, so a NaN sim_time
	// serialized clean, atomically replaced the player's last good save (worldStoreSave
	// writes to a temp file and renames over it), and the corruption was only ever caught on
	// the NEXT load — permanently, since the good save was already gone.
	//
	// Refusal, not repair: a clamped or zeroed placeholder here would be inventing a number
	// nobody asked for, the same reasoning asDouble's own comment gives for refusing rather
	// than guessing, and it matches worldStoreSave's existing contract for a write that fails
	// — leave the old save alone.
	if (!isfinite(w->sim_time))
		return false;
	if (!isfinite(w->node.t) || !isfinite(w->node.dv_pro) || !isfinite(w->node.dv_norm))
		return false;
	// Every ring slot is written unconditionally (see the loop in worldSaveWrite below), not
	// just the ones head/total say are in use, so every slot has to be finite before any of
	// them reach the writer.
	//
	// DEFECT (found in this pass): `t` was the only field of a ring slot checked here.
	// `body` and `flag` were not, even though the PARSER holds every `mlog` line it reads to
	// exactly this test (see the KEY_MLOG case below: `body >= BODIES_COUNT` or a `flag` that
	// is neither an achievement bit nor a MISSION_DEATH_* tag is refused as "mission log entry
	// out of range"). `earned[]` had no test here at all, though the parser holds every byte
	// of it to `e > MISSION_ALL` under the KEY_MISSION case.
	//
	// consistent() is worldSaveWrite's ONLY gate — the same reasoning the sim_time comment
	// above gives — and `w->mission` reaches worldSaveWrite as a raw struct copy of
	// scene/world.c's `s_mission` (`w->mission = s_mission;`), never through this parser's
	// own line-level checks. missionEarn/missionLogDeath document rejecting an out-of-range
	// body or a non-single flag, so nothing in today's call graph is known to produce one —
	// but that is exactly the same position sim_time was in before this file grew a check for
	// it, and the failure mode is worse here: a `body` or `flag` byte that slips past this
	// gate is written into the save unchecked, and the NEXT load hits the parser's own test on
	// that same byte and refuses with "mission log entry out of range" or "unknown mission
	// flag bits" — the good save having already been overwritten in place. REACHABLE TODAY via
	// worldstore.c's worldSaveWrite call on every save, though not exercised by any currently
	// known bad input.
	for (int i = 0; i < MISSION_LOG_MAX; i++) {
		const MissionEntry *e = &w->mission.entry[i];
		if (!isfinite(e->t))
			return false;
		if (e->body >= BODIES_COUNT)
			return false;
		if (e->flag > MISSION_ALL &&
		    (e->flag < MISSION_DEATH_SOLAR || e->flag > MISSION_DEATH_CRUSH))
			return false;
	}
	for (int b = 0; b < BODIES_COUNT; b++) {
		if (w->mission.earned[b] > MISSION_ALL)
			return false;
	}

	// P7. Links are optional (a pre-docking save has none), but a PRESENT link must name
	// real craft slots in canonical order — the parser stores what it reads and world.c
	// dereferences it, so an out-of-range or swapped pair is caught here rather than at
	// the frame a port lookup walks off the part array.
	if (w->link_count < 0 || w->link_count > WORLDSAVE_LINK_MAX)
		return false;
	for (int i = 0; i < w->link_count; i++) {
		const int lo = w->link[i].a_slot, hi = w->link[i].b_slot;
		if (lo < 0 || hi < 0 || lo >= CRAFT_PART_MAX || hi >= CRAFT_PART_MAX)
			return false;
		// P24 — and against the craft's REAL part count, not just the array size. The old
		// test only proved the read would stay inside `part[]`; it did not prove the slot
		// was a part. sim/docking.c copies the pair straight out of the save and
		// scene/world.c then reads s_ship.part[slot].group on it, so a link naming slot 90
		// of a twelve-part craft quietly picks up whatever a previous craft left in that
		// slot and docks against it.
		if (lo >= c->count || hi >= c->count)
			return false;
		if (lo >= hi)
			return false;
	}

	for (int i = 0; i < w->body_count; i++) {
		// P24. The island id, which had no test anywhere — not here and not in the parser,
		// while sim/craftfile.c checks exactly this field for exactly this ceiling. The
		// consequence here is worse than a part that will not fly: scene/world.c hands
		// sb->group to craftBodyInit, which finds no parts in a group that cannot exist and
		// fails the whole load, so one impossible number throws away every other body, the
		// mission log and the tallies and drops the player into a fresh world.
		if (w->body[i].group < 0 || w->body[i].group >= CRAFT_GROUP_MAX)
			return false;
		if (w->body[i].fuel_count < 0 || w->body[i].fuel_count > CRAFT_PART_MAX)
			return false;
		// P24. Charge gets the same test as fuel, and for the same reason: the count drives
		// a write loop over a fixed array, so an out-of-range one reads past the end of it.
		if (w->body[i].charge_count < 0 || w->body[i].charge_count > CRAFT_PART_MAX)
			return false;

		// P24, wave 7: the rest of this body's floats and doubles, none of them checked
		// before. Named one at a time rather than memcmp'd against a zeroed struct because
		// zero is a legitimate value for most of these — throttle 0, spin 0, an unlanded
		// craft's fix — and it is specifically non-finite that must be refused, not "unset".
		const WorldSaveBody *sb = &w->body[i];
		if (!isfinite(sb->com.x)   || !isfinite(sb->com.y)   ||
		    !isfinite(sb->vel.x)   || !isfinite(sb->vel.y)   ||
		    !isfinite(sb->rot)     || !isfinite(sb->spin)    || !isfinite(sb->throttle))
			return false;
		if (!isfinite(sb->rails.orbit.mu)   || !isfinite(sb->rails.orbit.a)  ||
		    !isfinite(sb->rails.orbit.e)    || !isfinite(sb->rails.orbit.argp) ||
		    !isfinite(sb->rails.orbit.t0)   || !isfinite(sb->rails.t_cap)    ||
		    !isfinite(sb->rails.rot)        || !isfinite(sb->rails.spin))
			return false;
		// DEFECT (found in this pass): `orbit.dir` is an int, so it was never touched by any
		// isfinite() sweep, and nothing else checked it either — not here, not in the parser's
		// `rails` case (a bare FIELD_I with no range test). orbit.h documents its whole domain
		// as exactly two values, "+1 counter-clockwise, -1 clockwise", and sim/orbit.c uses it
		// as a plain multiplier on the physical angle (`theta = argp + (double)dir * nu`,
		// orbit.c:228, and again at :379, :410) — never as a sign test. A `dir` of, say, 47
		// does not fail an isfinite() check anywhere; it scales every angle this orbit ever
		// reports by 47, producing a finite, deterministic, and completely wrong position for
		// as long as the body stays on rails.
		//
		// Gated on `rails.on`, unlike the isfinite sweep just above — and deliberately not
		// folded into it. RailsState's own comment says the orbit is "valid only while `on`",
		// and for `dir` that is not a formality: scene/world.c's worldSaveWrite-side snapshot
		// (`sb->rails = s_rails[b];`) copies it verbatim from live state whether or not the
		// body is on rails, and an off-rails body's `dir` sits at whatever a fresh spawn zeroed
		// it to or a previous capture left it as — never read until the NEXT railsCapture
		// overwrites the whole orbit, dir included, from the angular-momentum sign (orbit.c:311,
		// `o.dir = (h < 0.0) ? -1 : 1`). Checking it unconditionally was tried first in this
		// pass and immediately failed test_worldsave.c's own buildGoodWorld — two of its three
		// bodies are off rails with a zeroed (and therefore momentarily invalid-by-this-test)
		// `dir` — which is the isfinite fields' "zero is legitimate, only non-finite must be
		// refused" rule playing out for an int instead of a float: off rails, 0 is exactly as
		// legitimate as any other value, because nothing will ever read it before it is
		// overwritten.
		// REACHABLE TODAY: directly from a hand-edited save file with `rails 1 ...` (on rails)
		// and a `dir` slot of 47 — parses today with no complaint from either the parser or
		// this function — and from a live `w` built by scene/world.c the same way every other
		// unchecked field here is reachable (see the sim_time comment above).
		if (sb->rails.on && sb->rails.orbit.dir != 1 && sb->rails.orbit.dir != -1)
			return false;
		if (!isfinite(sb->landed.dwell))
			return false;
		if (!isfinite(sb->fix.angle) || !isfinite(sb->fix.radius) || !isfinite(sb->fix.rot))
			return false;
		if (!isfinite(sb->heat.temp) || !isfinite(sb->heat.peak))
			return false;
		for (int s = 0; s < sb->fuel_count; s++) {
			if (!isfinite(sb->fuel[s]))
				return false;
		}
		for (int s = 0; s < sb->charge_count; s++) {
			if (!isfinite(sb->charge[s]))
				return false;
		}
	}
	return true;
}

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

// craftfile.c's `put`, for craftfile.c's reason: vsnprintf returns the length it WANTED, so
// the overflow test is possible here and only here. Copied rather than shared because the
// two formats are independent — 7.4's is allowed to change without dragging 8.6's with it.
__attribute__((format(printf, 3, 4)))
static bool put(char **at, size_t *left, const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	const int n = vsnprintf(*at, *left, fmt, ap);
	va_end(ap);

	if (n < 0 || (size_t)n >= *left)
		return false;

	*at   += n;
	*left -= (size_t)n;
	return true;
}

// %.17g and %.9g are the shortest formats that round-trip an IEEE-754 double and float
// exactly. See the header: this is what lets the tests assert the restored world equals the
// saved one with `==` rather than with a tolerance that would hide the bug they exist for.
#define FD "%.17g"
#define FF "%.9g"

int worldSaveWrite(const WorldSave *w, const Craft *c, char *out, size_t cap)
{
	if (!w || !c || !out || cap == 0)
		return -1;
	if (!consistent(w, c))
		return -1;

	char  *at   = out;
	size_t left = cap;

	if (!put(&at, &left, "%s %d\n", WORLDSAVE_MAGIC, WORLDSAVE_VERSION))
		return -1;

	if (!put(&at, &left, KEY_TIME " " FD "\n", w->sim_time) ||
	    !put(&at, &left, KEY_PRIMARY " %d\n", w->primary) ||
	    !put(&at, &left, KEY_ACTIVE " %d\n", w->active) ||
	    !put(&at, &left, KEY_COUNT " %d\n", w->body_count) ||
	    !put(&at, &left, KEY_SEQ " %lu\n", (unsigned long)w->body_seq) ||
	    !put(&at, &left, KEY_WARP " %d\n", w->warp_level))
		return -1;

	if (!put(&at, &left, KEY_TALLY " %d %d %d %d %d %d %d %d %d %d\n",
	         w->captures, w->releases, w->touchdowns, w->liftoffs, w->burnups,
	         w->soi_enters, w->soi_exits, w->despawns, w->switches, w->breaks_gone))
		return -1;

	if (!put(&at, &left, KEY_NODE " %d " FD " " FD " " FD "\n",
	         w->node.active ? 1 : 0, w->node.t, w->node.dv_pro, w->node.dv_norm))
		return -1;

	// The mission log, head and total first so the parser knows the ring's shape before it
	// starts filling it.
	if (!put(&at, &left, KEY_MISSION " %d %d", w->mission.head, w->mission.total))
		return -1;
	for (int b = 0; b < BODIES_COUNT; b++) {
		if (!put(&at, &left, " %u", (unsigned)w->mission.earned[b]))
			return -1;
	}
	if (!put(&at, &left, "\n"))
		return -1;

	// EVERY ring slot, not just the ones in use, and each carrying its own index. Writing
	// only the used ones would be shorter and would round-trip only as long as the unused
	// slots happened to be zero — true today because missionInit zeroes them, and a thing
	// no test could see stop being true.
	for (int i = 0; i < MISSION_LOG_MAX; i++) {
		const MissionEntry *e = &w->mission.entry[i];
		if (!put(&at, &left, KEY_MLOG " %d " FD " %u %u\n",
		         i, e->t, (unsigned)e->body, (unsigned)e->flag))
			return -1;
	}

	for (int i = 0; i < w->body_count; i++) {
		const WorldSaveBody *b = &w->body[i];

		if (!put(&at, &left, KEY_BODY " %d %lu " FD " " FD " " FD " " FD " " FF " " FF " " FF "\n",
		         b->group, (unsigned long)b->age,
		         b->com.x, b->com.y, b->vel.x, b->vel.y,
		         (double)b->rot, (double)b->spin, (double)b->throttle))
			return -1;

		if (!put(&at, &left, KEY_RAILS " %d " FD " " FD " " FD " " FD " " FD " %d " FD " " FF " " FF "\n",
		         b->rails.on ? 1 : 0,
		         b->rails.orbit.mu, b->rails.orbit.a, b->rails.orbit.e,
		         b->rails.orbit.argp, b->rails.orbit.t0, b->rails.orbit.dir,
		         b->rails.t_cap, (double)b->rails.rot, (double)b->rails.spin))
			return -1;

		if (!put(&at, &left, KEY_LAND " %d " FF " " FD " " FD " " FF "\n",
		         b->landed.landed ? 1 : 0, (double)b->landed.dwell,
		         b->fix.angle, b->fix.radius, (double)b->fix.rot))
			return -1;

		if (!put(&at, &left, KEY_HEAT " " FF " " FF " %d %d\n",
		         (double)b->heat.temp, (double)b->heat.peak,
		         b->heat.glowing ? 1 : 0, b->heat.failed ? 1 : 0))
			return -1;

		if (!put(&at, &left, KEY_FUEL " %d", b->fuel_count))
			return -1;
		for (int s = 0; s < b->fuel_count; s++) {
			if (!put(&at, &left, " " FF, (double)b->fuel[s]))
				return -1;
		}
		if (!put(&at, &left, "\n"))
			return -1;

		// P24. Always written, even for a body with no electrics, so that a count of zero on
		// the way back means "this body records no charge" and an ABSENT line means "this
		// file predates the field". Skipping the line when the count is zero would collapse
		// those two into one and hand a version-3 body with no batteries the version-2
		// migration — harmless today and exactly the kind of thing that stops being harmless
		// the moment charge_max can be zero for a reason other than having no battery.
		if (!put(&at, &left, KEY_CHARGE " %d", b->charge_count))
			return -1;
		for (int s = 0; s < b->charge_count; s++) {
			if (!put(&at, &left, " " FF, (double)b->charge[s]))
				return -1;
		}
		if (!put(&at, &left, "\n"))
			return -1;
	}

	// P7. The docked-port pairs, after the bodies (they are per-craft facts, not per-body
	// ones) and before the embedded craft. Absent entirely when there are none, which is
	// what keeps a pre-docking save byte-identical to what 8.6 would have written.
	for (int i = 0; i < w->link_count; i++) {
		if (!put(&at, &left, KEY_LINK " %d %d\n", w->link[i].a_slot, w->link[i].b_slot))
			return -1;
	}

	// The craft LAST, in exactly the bytes 7.4 produces, so the world header can be read
	// without walking a hundred and sixty part lines first — and so `apsis-craft` on a line
	// of its own is the unambiguous marker for where this format stops and that one starts.
	const int n = craftFileWrite(c, at, left);
	if (n < 0)
		return -1;
	at += n;

	return (int)(at - out);
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

static void fail(WorldSaveError *err, int line, const char *msg)
{
	if (!err)
		return;
	err->line = line;
	snprintf(err->msg, sizeof err->msg, "%s", msg);
}

static bool isSpace(char ch)
{
	return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n';
}

static bool token(const char **at, const char *end, char *buf, size_t cap)
{
	const char *p = *at;

	while (p < end && (*p == ' ' || *p == '\t'))
		p++;
	if (p >= end || *p == '\n' || *p == '\r' || *p == '#')
		return false;

	size_t n = 0;
	while (p < end && !isSpace(*p) && *p != '#') {
		if (n + 1 >= cap)
			return false;
		buf[n++] = *p++;
	}
	buf[n] = '\0';
	*at = p;
	return n > 0;
}

static const char *nextLine(const char *at, const char *end)
{
	while (at < end && *at != '\n')
		at++;
	return at < end ? at + 1 : end;
}

// True if the rest of this line holds nothing but whitespace or a comment. craftfile.c says
// why this matters and it matters more here: the field after the last one this version knows
// about is the field the NEXT version will add, and silently ignoring it is how a save from a
// later build loads as a world missing whatever that field was.
static bool lineEnded(const char *at, const char *end)
{
	while (at < end && (*at == ' ' || *at == '\t'))
		at++;
	return at >= end || *at == '\n' || *at == '\r' || *at == '#';
}

// P24 — AND THE RESULT HAS TO BE A NUMBER. `strtod` is C99-conformant, so it parses "nan",
// "inf" and "infinity" as happily as it parses "1.5", and returns HUGE_VAL for a literal that
// overflows a double. All three consume their whole token, so the endp test below — which was
// the only test — accepted every one of them.
//
// That is not a theoretical hardening. `time nan` in a save file reached the orbital
// integrator, and NaN is contagious: every position, velocity and orbit it touches becomes
// NaN and never comes back. The craft is then drawn nowhere and reported as nowhere, with no
// error anywhere, because as far as this parser was concerned the file was fine. A save that
// is refused with a message is a bad save; a save that loads into a world that no longer
// exists is a bug report nobody can write.
//
// Rejected here, at the boundary, rather than clamped: this is a parser, and the house rule
// is that input is validated where it enters. Clamping would invent a number and present it
// as the one the file held.
static bool asDouble(const char *t, double *out)
{
	char *endp = NULL;
	const double v = strtod(t, &endp);
	if (endp == t || (endp && *endp != '\0'))
		return false;
	if (!isfinite(v))
		return false;
	*out = v;
	return true;
}

static bool asFloatV(const char *t, float *out)
{
	double v = 0.0;
	if (!asDouble(t, &v))
		return false;

	// P24, the second half of asDouble's guard: a value can be a perfectly finite DOUBLE and
	// still be an infinity once it is a float. 1e300 is the whole of this case — it survives
	// asDouble, and the narrowing cast below turns it into +inf, which is exactly the value
	// asDouble just refused to let through in words.
	const float f = (float)v;
	if (!isfinite(f))
		return false;

	*out = f;
	return true;
}

static bool asInt(const char *t, int *out)
{
	char *endp = NULL;
	const long v = strtol(t, &endp, 10);
	if (endp == t || (endp && *endp != '\0'))
		return false;
	*out = (int)v;
	return true;
}

static bool asUInt(const char *t, unsigned *out)
{
	char *endp = NULL;
	if (t[0] == '-')
		return false;                 // strtoul wraps a negative; a wrapped age is not an age
	const unsigned long v = strtoul(t, &endp, 10);
	if (endp == t || (endp && *endp != '\0'))
		return false;
	*out = (unsigned)v;
	return true;
}

// A 0-or-1 flag. Anything else is rejected rather than treated as truthy: `landed 2` is
// somebody's typo, and reading it as "landed" would park a craft that is not on the ground.
static bool asFlag(const char *t, bool *out)
{
	int v = 0;
	if (!asInt(t, &v) || (v != 0 && v != 1))
		return false;
	*out = (v != 0);
	return true;
}

// The field readers below all share one shape: pull the next token, convert it, and give up
// on the first thing that is not what it should be. Written as macros rather than functions
// because every one of them needs to `return false` out of the enclosing parse and needs the
// cursor, the line bound and the error record, which is four arguments of ceremony per field
// on a format with sixty of them.
#define NEXT_TOK()                                                        \
	do {                                                                  \
		if (!token(&p, ln, tok, sizeof tok)) {                            \
			fail(err, line, "line ended early");                          \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

#define FIELD_D(dst)                                                      \
	do {                                                                  \
		NEXT_TOK();                                                       \
		if (!asDouble(tok, &(dst))) {                                     \
			fail(err, line, "not a number");                              \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

#define FIELD_F(dst)                                                      \
	do {                                                                  \
		NEXT_TOK();                                                       \
		if (!asFloatV(tok, &(dst))) {                                     \
			fail(err, line, "not a number");                              \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

#define FIELD_I(dst)                                                      \
	do {                                                                  \
		NEXT_TOK();                                                       \
		if (!asInt(tok, &(dst))) {                                        \
			fail(err, line, "not an integer");                            \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

#define FIELD_U(dst)                                                      \
	do {                                                                  \
		NEXT_TOK();                                                       \
		if (!asUInt(tok, &(dst))) {                                       \
			fail(err, line, "not an unsigned integer");                   \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

#define FIELD_B(dst)                                                      \
	do {                                                                  \
		NEXT_TOK();                                                       \
		if (!asFlag(tok, &(dst))) {                                       \
			fail(err, line, "not 0 or 1");                                \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

#define END_OF_LINE()                                                     \
	do {                                                                  \
		if (!lineEnded(p, ln)) {                                          \
			fail(err, line, "unexpected extra field");                    \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

// Only once per key. A file with two `time` lines does not have a time; it has two, and
// taking the last silently picks one.
#define ONCE(bit, name)                                                   \
	do {                                                                  \
		if (seen & (bit)) {                                               \
			fail(err, line, "duplicate " name);                           \
			goto bad;                                                     \
		}                                                                 \
		seen |= (bit);                                                    \
	} while (0)

// Header scalars must all be in before the first body, because `count` is what says how many
// bodies to expect and a body arriving before it would have nothing to be checked against.
#define BEFORE_BODIES(name)                                               \
	do {                                                                  \
		if (bi >= 0) {                                                    \
			fail(err, line, name " after the first body");                \
			goto bad;                                                     \
		}                                                                 \
	} while (0)

bool worldSaveParse(WorldSave *w, Craft *c, const PartTable *table,
                    const char *text, size_t len, WorldSaveError *err)
{
	if (err) {
		err->line   = 0;
		err->msg[0] = '\0';
	}

	if (!w || !c || !table || !text) {
		fail(err, 0, "null argument");
		if (w)
			worldSaveClear(w);
		if (c && table)
			craftInit(c, table);
		return false;
	}

	// Cleared FIRST, so every failure below lands on an empty world rather than on a mixture
	// of the old one and however far this parse got. See the header.
	worldSaveClear(w);
	craftInit(c, table);

	const char *at   = text;
	const char *end  = text + len;
	int         line = 0;
	bool        seen_header = false;
	// The file's own version, kept in scope past the header because the `mission` line's
	// WIDTH depends on it — see WORLDSAVE_V1_BODIES. Nothing else in the format does.
	int         version = 0;
	bool        seen_craft  = false;
	unsigned    seen = 0;     // HDR_* bits
	int         bi   = -1;    // index of the body being filled; -1 before the first
	unsigned    got  = 0;     // GOT_* bits for body `bi`

	while (at < end) {
		const char *ls = at;
		const char *ln = nextLine(at, end);
		at = ln;
		line++;

		char tok[64];
		const char *p = ls;
		if (!token(&p, ln, tok, sizeof tok))
			continue;                       // blank line or a comment

		if (!seen_header) {
			if (strcmp(tok, WORLDSAVE_MAGIC) != 0) {
				fail(err, line, "not an apsis world file");
				goto bad;
			}
			int ver = 0;
			FIELD_I(ver);
			// Every version this build can read, listed rather than expressed as a range:
			// "1 or 2 or 3" is a fact about which files exist in the world, and `<=` would
			// silently claim a version 0 nobody ever wrote.
			if (ver != 1 && ver != 2 && ver != WORLDSAVE_VERSION) {
				char m[64];
				snprintf(m, sizeof m, "unsupported version %d", ver);
				fail(err, line, m);
				goto bad;
			}
			END_OF_LINE();
			version     = ver;
			seen_header = true;
			continue;
		}

		// The craft block. Everything from this line to the end of the buffer belongs to
		// 7.4's parser — including this line, which is its header. Nothing of ours may follow
		// it, which is why the loop stops rather than resuming afterwards.
		if (strcmp(tok, CRAFTFILE_MAGIC) == 0) {
			CraftFileError ce = { 0, { 0 } };
			if (!craftFileParse(c, table, ls, (size_t)(end - ls), &ce)) {
				// The precision is explicit rather than left to snprintf's own clipping:
				// both message buffers are 96 bytes, so "craft: " plus a full-length craft
				// error cannot fit, and -Wformat-truncation is right to say so.
				char m[96];
				snprintf(m, sizeof m, "craft: %.88s", ce.msg);
				fail(err, line + (ce.line > 0 ? ce.line - 1 : 0), m);
				goto bad;
			}
			seen_craft = true;
			break;
		}

		if (strcmp(tok, KEY_TIME) == 0) {
			ONCE(HDR_TIME, KEY_TIME);
			BEFORE_BODIES(KEY_TIME);
			FIELD_D(w->sim_time);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_PRIMARY) == 0) {
			ONCE(HDR_PRIMARY, KEY_PRIMARY);
			BEFORE_BODIES(KEY_PRIMARY);
			FIELD_I(w->primary);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_ACTIVE) == 0) {
			ONCE(HDR_ACTIVE, KEY_ACTIVE);
			BEFORE_BODIES(KEY_ACTIVE);
			FIELD_I(w->active);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_COUNT) == 0) {
			ONCE(HDR_COUNT, KEY_COUNT);
			BEFORE_BODIES(KEY_COUNT);
			FIELD_I(w->body_count);
			END_OF_LINE();
			// Checked here and not only at the end, because everything after this point
			// indexes body[] with it.
			if (w->body_count < 0 || w->body_count > WORLDSAVE_BODY_MAX) {
				fail(err, line, "body count out of range");
				goto bad;
			}

		} else if (strcmp(tok, KEY_SEQ) == 0) {
			ONCE(HDR_SEQ, KEY_SEQ);
			BEFORE_BODIES(KEY_SEQ);
			FIELD_U(w->body_seq);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_WARP) == 0) {
			ONCE(HDR_WARP, KEY_WARP);
			BEFORE_BODIES(KEY_WARP);
			FIELD_I(w->warp_level);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_TALLY) == 0) {
			ONCE(HDR_TALLY, KEY_TALLY);
			BEFORE_BODIES(KEY_TALLY);
			FIELD_I(w->captures);
			FIELD_I(w->releases);
			FIELD_I(w->touchdowns);
			FIELD_I(w->liftoffs);
			FIELD_I(w->burnups);
			FIELD_I(w->soi_enters);
			FIELD_I(w->soi_exits);
			FIELD_I(w->despawns);
			FIELD_I(w->switches);
			FIELD_I(w->breaks_gone);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_NODE) == 0) {
			ONCE(HDR_NODE, KEY_NODE);
			BEFORE_BODIES(KEY_NODE);
			FIELD_B(w->node.active);
			FIELD_D(w->node.t);
			FIELD_D(w->node.dv_pro);
			FIELD_D(w->node.dv_norm);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_MISSION) == 0) {
			ONCE(HDR_MISSION, KEY_MISSION);
			BEFORE_BODIES(KEY_MISSION);
			FIELD_I(w->mission.head);
			FIELD_I(w->mission.total);
			// The one width in this format that is not the same in every version. A
			// version-1 file was written when the table had WORLDSAVE_V1_BODIES rows and
			// carries exactly that many values; the slots past them stay at the zero
			// worldSaveClear already put there, which is what "nothing earned at Jupiter"
			// means. See worldsave.h for why this is a width and not a translation.
			const int earned_n = (version == 1) ? WORLDSAVE_V1_BODIES : BODIES_COUNT;
			for (int b = 0; b < earned_n; b++) {
				unsigned e = 0;
				FIELD_U(e);
				if (e > MISSION_ALL) {
					fail(err, line, "unknown mission flag bits");
					goto bad;
				}
				w->mission.earned[b] = (unsigned char)e;
			}
			END_OF_LINE();
			if (w->mission.head < 0 || w->mission.head >= MISSION_LOG_MAX ||
			    w->mission.total < 0) {
				fail(err, line, "mission ring out of range");
				goto bad;
			}

		} else if (strcmp(tok, KEY_MLOG) == 0) {
			BEFORE_BODIES(KEY_MLOG);
			int idx = 0;
			FIELD_I(idx);
			if (idx < 0 || idx >= MISSION_LOG_MAX) {
				fail(err, line, "mission log index out of range");
				goto bad;
			}
			MissionEntry *e = &w->mission.entry[idx];
			unsigned body = 0, flag = 0;
			FIELD_D(e->t);
			FIELD_U(body);
			FIELD_U(flag);
			END_OF_LINE();
			// P8. A ring flag is either one achievement bit (<= MISSION_ALL) or exactly
			// one death tag from celestial_rules.h — the 0x10.. band above the achievement
			// space, chosen so this stays a single range test. Anything else is a value
			// no version of the game ever wrote, and loading it would be inventing an
			// event nobody recorded.
			if (body >= BODIES_COUNT ||
			    (flag > MISSION_ALL &&
			     (flag < MISSION_DEATH_SOLAR || flag > MISSION_DEATH_CRUSH))) {
				fail(err, line, "mission log entry out of range");
				goto bad;
			}
			e->body = (unsigned char)body;
			e->flag = (unsigned char)flag;

		} else if (strcmp(tok, KEY_BODY) == 0) {
			if ((seen & HDR_ALL) != HDR_ALL) {
				fail(err, line, "body before the world header is complete");
				goto bad;
			}
			// P24: `&` and not `!=`. GOT_ALL is the set of records a body MUST have, and
			// `got` now also carries GOT_CHARGE, which is optional — an exact comparison
			// read every version-3 body as incomplete because it had one record too many.
			if (bi >= 0 && (got & GOT_ALL) != GOT_ALL) {
				fail(err, line, "previous body is missing a record");
				goto bad;
			}
			if (bi + 1 >= w->body_count) {
				fail(err, line, "more bodies than the count says");
				goto bad;
			}
			bi++;
			got = 0;

			WorldSaveBody *b = &w->body[bi];
			FIELD_I(b->group);
			FIELD_U(b->age);
			FIELD_D(b->com.x);
			FIELD_D(b->com.y);
			FIELD_D(b->vel.x);
			FIELD_D(b->vel.y);
			FIELD_F(b->rot);
			FIELD_F(b->spin);
			FIELD_F(b->throttle);
			END_OF_LINE();

		} else if (strcmp(tok, KEY_RAILS) == 0) {
			if (bi < 0 || (got & GOT_RAILS)) {
				fail(err, line, "rails without a body, or twice");
				goto bad;
			}
			WorldSaveBody *b = &w->body[bi];
			FIELD_B(b->rails.on);
			FIELD_D(b->rails.orbit.mu);
			FIELD_D(b->rails.orbit.a);
			FIELD_D(b->rails.orbit.e);
			FIELD_D(b->rails.orbit.argp);
			FIELD_D(b->rails.orbit.t0);
			FIELD_I(b->rails.orbit.dir);
			FIELD_D(b->rails.t_cap);
			FIELD_F(b->rails.rot);
			FIELD_F(b->rails.spin);
			END_OF_LINE();
			got |= GOT_RAILS;

		} else if (strcmp(tok, KEY_LAND) == 0) {
			if (bi < 0 || (got & GOT_LAND)) {
				fail(err, line, "land without a body, or twice");
				goto bad;
			}
			WorldSaveBody *b = &w->body[bi];
			FIELD_B(b->landed.landed);
			FIELD_F(b->landed.dwell);
			FIELD_D(b->fix.angle);
			FIELD_D(b->fix.radius);
			FIELD_F(b->fix.rot);
			END_OF_LINE();
			got |= GOT_LAND;

		} else if (strcmp(tok, KEY_HEAT) == 0) {
			if (bi < 0 || (got & GOT_HEAT)) {
				fail(err, line, "heat without a body, or twice");
				goto bad;
			}
			WorldSaveBody *b = &w->body[bi];
			FIELD_F(b->heat.temp);
			FIELD_F(b->heat.peak);
			FIELD_B(b->heat.glowing);
			FIELD_B(b->heat.failed);
			END_OF_LINE();
			got |= GOT_HEAT;

		} else if (strcmp(tok, KEY_FUEL) == 0) {
			if (bi < 0 || (got & GOT_FUEL)) {
				fail(err, line, "fuel without a body, or twice");
				goto bad;
			}
			WorldSaveBody *b = &w->body[bi];
			FIELD_I(b->fuel_count);
			if (b->fuel_count < 0 || b->fuel_count > CRAFT_PART_MAX) {
				fail(err, line, "fuel count out of range");
				goto bad;
			}
			for (int s = 0; s < b->fuel_count; s++)
				FIELD_F(b->fuel[s]);
			END_OF_LINE();
			got |= GOT_FUEL;

		} else if (strcmp(tok, KEY_CHARGE) == 0) {
			// P24. Optional — versions 1 and 2 have no such line — but a PRESENT one is
			// held to everything the fuel line above is held to.
			if (bi < 0 || (got & GOT_CHARGE)) {
				fail(err, line, "charge without a body, or twice");
				goto bad;
			}
			// And the version has to admit to it. A file that says version 2 and then
			// carries a version-3 line is not an old save being generous, it is a file
			// that has been edited — and reading it would mean trusting a charge value
			// from a build that never wrote one.
			if (version < 3) {
				fail(err, line, "charge line in a file older than version 3");
				goto bad;
			}
			WorldSaveBody *b = &w->body[bi];
			FIELD_I(b->charge_count);
			if (b->charge_count < 0 || b->charge_count > CRAFT_PART_MAX) {
				fail(err, line, "charge count out of range");
				goto bad;
			}
			for (int s = 0; s < b->charge_count; s++)
				FIELD_F(b->charge[s]);
			END_OF_LINE();
			got |= GOT_CHARGE;

		} else if (strcmp(tok, KEY_LINK) == 0) {
			// P7. Optional lines, so no GOT bit guards them — but the header must be
			// complete first, because that is where the format's other sections start
			// taking facts, and a link before `time` would be a file written by nothing.
			if ((seen & HDR_ALL) != HDR_ALL) {
				fail(err, line, "link before the world header is complete");
				goto bad;
			}
			if (w->link_count >= WORLDSAVE_LINK_MAX) {
				fail(err, line, "more docked links than the cap holds");
				goto bad;
			}
			WorldSaveLink *l = &w->link[w->link_count];
			FIELD_I(l->a_slot);
			FIELD_I(l->b_slot);
			END_OF_LINE();
			w->link_count++;

		} else {
			fail(err, line, "unknown key");
			goto bad;
		}
	}

	if (!seen_header) {
		fail(err, line, "no header");
		goto bad;
	}
	if ((seen & HDR_ALL) != HDR_ALL) {
		fail(err, line, "the world header is incomplete");
		goto bad;
	}
	if (bi + 1 != w->body_count) {
		fail(err, line, "fewer bodies than the count says");
		goto bad;
	}
	if (bi >= 0 && (got & GOT_ALL) != GOT_ALL) {   // P24: see the same test at the body key
		fail(err, line, "last body is missing a record");
		goto bad;
	}
	if (!seen_craft) {
		// Not optional, and not recoverable by falling back to craft.txt: every group id and
		// fuel slot above is stated in terms of THIS craft's slots. See the header.
		fail(err, line, "no craft block");
		goto bad;
	}
	if (!consistent(w, c)) {
		fail(err, line, "world is internally inconsistent");
		goto bad;
	}
	return true;

bad:
	worldSaveClear(w);
	craftInit(c, table);
	return false;
}
