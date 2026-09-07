#include "sim/craftfile.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Writing
// ---------------------------------------------------------------------------

// snprintf into a moving cursor, returning false the moment it would not fit. Every write
// below goes through this, so "did it fit" is decided in one place instead of at eight call
// sites where one of them would eventually forget.
//
// vsnprintf's return is the length it WANTED, not the length it wrote, which is exactly what
// makes the overflow test possible — and exactly what makes ignoring it a silent truncation.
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

int craftFileWrite(const Craft *c, char *out, size_t cap)
{
	if (!c || !out || cap == 0)
		return -1;

	char  *at   = out;
	size_t left = cap;

	if (!put(&at, &left, "%s %d\n", CRAFTFILE_MAGIC, CRAFTFILE_VERSION))
		return -1;

	for (int i = 0; i < c->count; i++) {
		// The part is named by its id, not by its table index. See the header.
		const char *id = c->table ? c->table->part[c->part[i].part].id : NULL;
		if (!id || id[0] == '\0')
			return -1;   // a craft whose table does not know its own parts is not saveable

		// %.6f on metres is a micrometre, which is four orders of magnitude finer than
		// SNAP_RADIUS_M and well inside a float's 7 significant digits — so a round trip
		// cannot move a part far enough to change which node it snapped to.
		//
		// P18 appends the flip bit as a SEVENTH field, which is why the header version went
		// to 2. It is written last so that the six fields a version 1 file has are the first
		// six here, in the same order — the reader below is then one optional token rather
		// than two parsers.
		if (!put(&at, &left, "part %s %d %.6f %.6f %.6f %d %d %d\n",
		         id,
		         c->part[i].parent,
		         (double)c->part[i].offset.x,
		         (double)c->part[i].offset.y,
		         (double)c->part[i].rot,
		         c->part[i].group,
		         c->part[i].stage_link ? 1 : 0,
		         c->part[i].flip ? 1 : 0))
			return -1;
	}

	return (int)(at - out);
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

static void fail(CraftFileError *err, int line, const char *msg)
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

// The next whitespace-delimited token in [*at, end), copied into `buf`. Returns false at the
// end of the line or the buffer, or if the token is longer than the buffer — a truncated id
// would match the wrong part, so it is an error rather than a silent clip.
//
// `#` starts a comment and ends the line, same as data/parts.txt.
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

// Advance to the start of the next line.
static const char *nextLine(const char *at, const char *end)
{
	while (at < end && *at != '\n')
		at++;
	return at < end ? at + 1 : end;
}

// True if the rest of this line holds nothing but whitespace or a comment. A file whose
// "part" line has a stray eighth field is rejected rather than half-read, because the field
// after the last one this version knows about is the field the NEXT version will add.
static bool lineEnded(const char *at, const char *end)
{
	while (at < end && (*at == ' ' || *at == '\t'))
		at++;
	return at >= end || *at == '\n' || *at == '\r' || *at == '#';
}

// strtod with the whole token required to be consumed. Rejects "1.5x" and "" alike, which
// sim/part.c's tokFloat does for the same reason: a number that half-parses is a number
// somebody typed wrong.
static bool asFloat(const char *t, float *out)
{
	char *endp = NULL;
	const double v = strtod(t, &endp);
	if (endp == t || (endp && *endp != '\0'))
		return false;

	// P24 — "nan", "inf" and "infinity" are all things strtod parses, and all three consume
	// their whole token, so the test above passed them straight through. The cast is checked
	// rather than the double, which catches 1e300 as well: finite as a double, +inf as a
	// float. A part placed at NaN metres has no position the editor can draw, no hull Box2D
	// can weld and no error anybody sees — see sim/worldsave.c's asDouble, which carries the
	// full argument.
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

bool craftFileParse(Craft *c, const PartTable *table,
                    const char *text, size_t len, CraftFileError *err)
{
	if (err) {
		err->line   = 0;
		err->msg[0] = '\0';
	}

	if (!c || !table || !text) {
		fail(err, 0, "null argument");
		return false;
	}

	// The craft is emptied FIRST, so a failure anywhere below leaves it empty rather than
	// leaving whatever was in it before mixed with whatever parsed. See the header.
	craftInit(c, table);

	const char *at   = text;
	const char *end  = text + len;
	int         line = 0;
	bool        seen_header = false;
	int         file_version = 0;   // P18. Which row format the part lines below are in.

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
			if (strcmp(tok, CRAFTFILE_MAGIC) != 0) {
				fail(err, line, "not an apsis craft file");
				craftInit(c, table);
				return false;
			}
			int ver = 0;
			if (!token(&p, ln, tok, sizeof tok) || !asInt(tok, &ver)) {
				fail(err, line, "header has no version");
				craftInit(c, table);
				return false;
			}
			// A NEWER version is still refused, and for the original reason: a file from a
			// future build may carry fields this one would drop, and dropping them is how a
			// save quietly loses a rocket's staging. An OLDER version is read, because every
			// field version 2 added has a meaning for a file that predates it — an unflipped
			// part is what every part in every version 1 craft was.
			if (ver < 1 || ver > CRAFTFILE_VERSION) {
				snprintf(tok, sizeof tok, "unsupported version %d", ver);
				fail(err, line, tok);
				craftInit(c, table);
				return false;
			}
			file_version = ver;
			seen_header  = true;
			continue;
		}

		if (strcmp(tok, "part") != 0) {
			fail(err, line, "expected 'part'");
			craftInit(c, table);
			return false;
		}

		if (c->count >= CRAFT_PART_MAX) {
			fail(err, line, "too many parts");
			craftInit(c, table);
			return false;
		}

		char id[PART_ID_MAX];
		if (!token(&p, ln, id, sizeof id)) {
			fail(err, line, "part has no id");
			craftInit(c, table);
			return false;
		}

		const Part *def = partFind(table, id);
		if (!def) {
			char msg[96];
			snprintf(msg, sizeof msg, "unknown part '%s'", id);
			fail(err, line, msg);
			craftInit(c, table);
			return false;
		}

		int   parent = 0, group = 0, link = 0, flip = 0;
		float x = 0.0f, y = 0.0f, rot = 0.0f;

		if (!token(&p, ln, tok, sizeof tok) || !asInt(tok, &parent) ||
		    !token(&p, ln, tok, sizeof tok) || !asFloat(tok, &x) ||
		    !token(&p, ln, tok, sizeof tok) || !asFloat(tok, &y) ||
		    !token(&p, ln, tok, sizeof tok) || !asFloat(tok, &rot) ||
		    !token(&p, ln, tok, sizeof tok) || !asInt(tok, &group) ||
		    !token(&p, ln, tok, sizeof tok) || !asInt(tok, &link)) {
			fail(err, line, "part needs id parent x y rot group link");
			craftInit(c, table);
			return false;
		}

		// P18. The seventh field, required from version 2 and absent by definition in
		// version 1. Keyed off the HEADER rather than off whether a token happens to be
		// there, so a version 2 file with a truncated row is an error instead of being
		// quietly read as an unflipped part.
		if (file_version >= 2) {
			if (!token(&p, ln, tok, sizeof tok) || !asInt(tok, &flip)) {
				fail(err, line, "part needs id parent x y rot group link flip");
				craftInit(c, table);
				return false;
			}
			if (flip != 0 && flip != 1) {
				fail(err, line, "flip must be 0 or 1");
				craftInit(c, table);
				return false;
			}
		}

		if (!lineEnded(p, ln)) {
			fail(err, line, "trailing junk after part");
			craftInit(c, table);
			return false;
		}

		const int slot = c->count;

		// THE INVARIANT, checked rather than assumed. sim/craft.h: a part's parent is always
		// a LOWER slot index, which is what makes every walk up the tree terminate without a
		// visited set. A file claiming otherwise would not draw a strange rocket, it would
		// hang in craftGroupConnected. The root is the one part allowed a parent of -1, and
		// only the FIRST part may be the root — two roots is two rockets in one file.
		//
		// FREE PLACEMENT relaxes exactly one thing: a later part with parent -1 is an
		// ISLAND the editor left detached, and it must carry its own group id — an island
		// inside group 0 would be two disconnected pieces sharing one body id, which
		// craftBodyInit refuses at launch. Refused here, where the file is the problem.
		if (slot == 0) {
			if (parent != -1) {
				fail(err, line, "first part must be the root (parent -1)");
				craftInit(c, table);
				return false;
			}
		} else if (parent == -1) {
			if (group == CRAFT_GROUP_ROOT) {
				fail(err, line, "a detached part must be its own island group");
				craftInit(c, table);
				return false;
			}
		} else if (parent < 0 || parent >= slot) {
			fail(err, line, "parent must be an earlier part");
			craftInit(c, table);
			return false;
		}

		// P24 — BOTH ends of the range. The ceiling was missing, and missing it failed in the
		// worst way available: craft.h:243 has flight finding every island by scanning
		// 0..CRAFT_GROUP_MAX-1, so a part filed under group 8 parses, loads and draws in the
		// editor, and then never gets a body at launch. A part the player can see and cannot
		// fly, with nothing printed anywhere. Every path that assigns a group in-game already
		// refuses past the ceiling (placement.c's two sites, docking.c); this loader is the
		// only path that takes the number from outside, so it is the only one that could let
		// it through.
		if (group < 0 || group >= CRAFT_GROUP_MAX) {
			fail(err, line, "group must be from 0 to CRAFT_GROUP_MAX-1");
			craftInit(c, table);
			return false;
		}

		if (link != 0 && link != 1) {
			fail(err, line, "link must be 0 or 1");
			craftInit(c, table);
			return false;
		}

		c->part[slot].part       = (int)(def - table->part);
		c->part[slot].offset     = v2(x, y);
		c->part[slot].rot        = rot;
		c->part[slot].parent     = parent;
		c->part[slot].group      = group;
		c->part[slot].stage_link = link;
		c->part[slot].flip       = flip;   // 0 for every part of a version 1 file
		c->count = slot + 1;
	}

	if (!seen_header) {
		fail(err, 0, "empty file");
		craftInit(c, table);
		return false;
	}

	return true;
}
