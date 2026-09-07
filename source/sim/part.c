// APSIS — the part definition parser (Phase 4.1). See part.h for the format and for
// why it is a text file at all.
//
// Everything here is bounded and allocation-free. The tokenizer copies into a fixed
// array, the table is a fixed array, and every limit that can be exceeded produces a
// line number and a sentence rather than a truncation. This file runs once at load on
// a 268 MHz core, so it is written for clarity, not for speed.

#include "sim/part.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// A hull line is the widest thing the format has: `hull` plus 8 vertices of 2 numbers.
// 24 leaves margin without leaving room for a runaway line to matter.
#define TOK_MAX     24
#define TOK_LEN_MAX 32

static bool fail(PartParseError *err, int line, const char *fmt, ...)
{
	if (err) {
		va_list ap;
		err->line = line;
		va_start(ap, fmt);
		vsnprintf(err->msg, sizeof err->msg, fmt, ap);
		va_end(ap);
	}
	return false;
}

static bool isSpace(char c)
{
	return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

// Splits [s, e) into whitespace-separated tokens, stopping at the first '#'. Returns
// the count, or -1 if a token is too long or there are too many of them — both of
// which are data errors worth reporting rather than silently clipping.
static int tokenize(const char *s, const char *e, char tok[TOK_MAX][TOK_LEN_MAX])
{
	int n = 0;
	while (s < e) {
		while (s < e && isSpace(*s))
			s++;
		if (s >= e || *s == '#')
			break;
		if (n >= TOK_MAX)
			return -1;

		int k = 0;
		while (s < e && !isSpace(*s) && *s != '#') {
			if (k >= TOK_LEN_MAX - 1)
				return -1;
			tok[n][k++] = *s++;
		}
		tok[n][k] = '\0';
		n++;
	}
	return n;
}

// Strict: the whole token must be the number. `1.5kg` and `` are errors, not 1.5 and 0.
static bool tokFloat(const char *t, float *out)
{
	char *endp = NULL;
	const double v = strtod(t, &endp);
	if (endp == t || *endp != '\0' || !isfinite(v))
		return false;
	*out = (float)v;
	return true;
}

static bool copyId(char *dst, size_t cap, const char *src)
{
	const size_t n = strlen(src);
	if (n == 0 || n >= cap)
		return false;
	memcpy(dst, src, n + 1);
	return true;
}

// Joins tokens [from, n) with single spaces — the one place the format allows a value
// to contain spaces, because a label is prose and "Small Tank" should not need quotes.
static bool joinWords(char *dst, size_t cap, char tok[TOK_MAX][TOK_LEN_MAX],
                      int from, int n)
{
	size_t w = 0;
	for (int i = from; i < n; i++) {
		const size_t l = strlen(tok[i]);
		const size_t need = (i > from ? 1u : 0u) + l;
		if (w + need >= cap)
			return false;
		if (i > from)
			dst[w++] = ' ';
		memcpy(dst + w, tok[i], l);
		w += l;
	}
	dst[w] = '\0';
	return w > 0;
}

// Counter-clockwise AND strictly convex, which is what Box2D's b2PolygonShape wants and
// will not tell you it did not get. Collinear points are rejected too: they are legal
// geometry and illegal input, because b2PolygonShape::Set welds them away and the hull
// that reaches the solver then differs from the one in the data file.
static bool hullIsConvexCCW(const vec2 *v, int n)
{
	float area2 = 0.0f;
	for (int i = 0; i < n; i++)
		area2 += v2Cross(v[i], v[(i + 1) % n]);
	if (area2 <= 0.0f)
		return false;

	for (int i = 0; i < n; i++) {
		const vec2 a = v[i], b = v[(i + 1) % n], c = v[(i + 2) % n];
		if (v2Cross(v2Sub(b, a), v2Sub(c, b)) <= 0.0f)
			return false;
	}
	return true;
}

static void partClear(Part *p)
{
	memset(p, 0, sizeof *p);
	p->engine_node = -1;
}

// Everything a part must have, and everything that must be true of it, checked in one
// place at `end`. Keeping it here rather than sprinkling it through the key handlers is
// what makes "a field was simply left out" an error instead of a zero.
static bool partValidate(const Part *p, PartParseError *err, int line)
{
	if (p->sprite[0] == '\0')
		return fail(err, line, "part '%s' has no sprite", p->id);
	if (!(p->width > 0.0f) || !(p->height > 0.0f))
		return fail(err, line, "part '%s' needs a positive size", p->id);
	if (!(p->dry_mass > 0.0f))
		return fail(err, line, "part '%s' needs a positive mass", p->id);
	if (p->fuel_mass < 0.0f)
		return fail(err, line, "part '%s' has negative fuel", p->id);
	if (p->cd < 0.0f)
		return fail(err, line, "part '%s' has negative drag", p->id);
	// 5.2. Negative would push the two stages INTO each other at separation, which is a
	// data typo that Box2D would then resolve as an explosion rather than as an error.
	if (p->sep_impulse < 0.0f)
		return fail(err, line, "part '%s' has negative separation impulse", p->id);
	// 5.3. Zero is the documented "indestructible" default; negative is a typo that would
	// make partCanBreak false while reading as though a limit had been set.
	if (p->joint_strength < 0.0f)
		return fail(err, line, "part '%s' has negative strength", p->id);
	// 5.5. A negative gimbal range would deflect the wrong way for every command; a negative
	// RCS force would make a thruster suck.
	if (p->gimbal_range < 0.0f)
		return fail(err, line, "part '%s' has negative gimbal range", p->id);
	if (p->rcs_force < 0.0f)
		return fail(err, line, "part '%s' has negative rcs force", p->id);
	// 6. A negative canopy area or strut reach would read as a chute that sucks or a leg
	// that pulls — same treatment as every other negative physical quantity above.
	if (p->chute_area < 0.0f)
		return fail(err, line, "part '%s' has negative chute area", p->id);
	if (p->leg_reach < 0.0f)
		return fail(err, line, "part '%s' has negative leg reach", p->id);
	// P7. A negative capture range would read as a port that repels — and worse, a NEGATIVE
	// range passes every `> 0` flag test nowhere while still reaching the capture maths, so
	// it is refused here rather than trusted to be meaningless downstream.
	if (p->dock_range < 0.0f)
		return fail(err, line, "part '%s' has negative docking range", p->id);
	// P18. A negative store, a negative generator or a negative load all read as their
	// own opposite — a battery that drains, a panel that consumes, a consumer that
	// generates — while every `> 0` flag test says the part is not one of those at all.
	// Refused here for the same reason the docking range above is.
	if (p->charge_max < 0.0f)
		return fail(err, line, "part '%s' has negative battery capacity", p->id);
	if (p->solar_output < 0.0f)
		return fail(err, line, "part '%s' has negative solar output", p->id);
	if (p->rtg_output < 0.0f)
		return fail(err, line, "part '%s' has negative rtg output", p->id);
	if (p->power_draw < 0.0f)
		return fail(err, line, "part '%s' has negative power draw", p->id);

	if (p->hull_count < 3)
		return fail(err, line, "part '%s' has no hull", p->id);
	if (!hullIsConvexCCW(p->hull, p->hull_count))
		return fail(err, line, "part '%s' hull is not convex counter-clockwise", p->id);

	// A negative thrust would drag the rocket backward under its own engine, and it
	// would do so QUIETLY: partIsEngine (see part.h) is `thrust_vac > 0.0f`, so a
	// negative value fails that test the same way zero does. That means a negative
	// thrust also slips past both checks immediately below — "thrust but no engine
	// node" and "thrust but no isp" only fire when thrust_vac is POSITIVE — and reaches
	// the struct as a force nothing downstream was ever asked to handle. Refused here
	// for the same reason as every other negative capability field above.
	if (p->thrust_vac < 0.0f)
		return fail(err, line, "part '%s' has negative thrust", p->id);

	// Thrust and an engine node are one fact stated twice; either without the other is
	// a part that will silently never fire, or a plume anchored to nothing.
	if (p->thrust_vac > 0.0f && p->engine_node < 0)
		return fail(err, line, "part '%s' has thrust but no engine node", p->id);
	if (p->engine_node >= 0 && !(p->thrust_vac > 0.0f))
		return fail(err, line, "part '%s' has an engine node but no thrust", p->id);
	if (p->thrust_vac > 0.0f && (!(p->isp_sl > 0.0f) || !(p->isp_vac > 0.0f)))
		return fail(err, line, "part '%s' has thrust but no isp", p->id);

	// 5.5. A gimbal is a thing an ENGINE has. On anything else it is a line that reads as
	// though the craft can steer and does nothing at all, which is the worst kind of typo:
	// it fails silently, in flight, only when the player needs it.
	if (p->gimbal_range > 0.0f && !(p->thrust_vac > 0.0f))
		return fail(err, line, "part '%s' has a gimbal but no thrust", p->id);

	return true;
}

int partNodeIndex(const Part *p, const char *name)
{
	for (int i = 0; i < p->node_count; i++) {
		if (strcmp(p->node[i].name, name) == 0)
			return i;
	}
	return -1;
}

const Part *partFind(const PartTable *table, const char *id)
{
	for (int i = 0; i < table->count; i++) {
		if (strcmp(table->part[i].id, id) == 0)
			return &table->part[i];
	}
	return NULL;
}

bool partTableParse(PartTable *table, const char *text, size_t len, PartParseError *err)
{
	if (!table)
		return fail(err, 0, "no table");
	table->count = 0;
	if (!text)
		return fail(err, 0, "no text");

	Part cur;
	partClear(&cur);
	bool in_part = false;
	int  part_line = 0;

	const char *p = text;
	const char *end = text + len;
	int line = 0;

	char tok[TOK_MAX][TOK_LEN_MAX];

	while (p < end) {
		const char *nl = memchr(p, '\n', (size_t)(end - p));
		const char *lend = nl ? nl : end;
		line++;

		const int n = tokenize(p, lend, tok);
		p = nl ? nl + 1 : end;

		if (n < 0)
			return fail(err, line, "line is too long or has too many words");
		if (n == 0)
			continue;

		const char *key = tok[0];

		if (!in_part) {
			if (strcmp(key, "part") != 0)
				return fail(err, line, "'%s' outside a part block", key);
			if (n != 2)
				return fail(err, line, "part needs exactly one id");
			if (table->count >= PART_TABLE_MAX)
				return fail(err, line, "more than %d parts", PART_TABLE_MAX);

			partClear(&cur);
			if (!copyId(cur.id, sizeof cur.id, tok[1]))
				return fail(err, line, "part id '%s' is empty or too long", tok[1]);
			if (partFind(table, cur.id))
				return fail(err, line, "duplicate part id '%s'", cur.id);

			in_part = true;
			part_line = line;
			continue;
		}

		if (strcmp(key, "end") == 0) {
			if (n != 1)
				return fail(err, line, "end takes no arguments");
			if (!partValidate(&cur, err, line))
				return false;
			if (cur.label[0] == '\0')
				memcpy(cur.label, cur.id, strlen(cur.id) + 1);
			// The editor's part browser groups by this. A part that does not say
			// is a utility part — the honest default for the structural bits.
			if (cur.category[0] == '\0')
				memcpy(cur.category, "utility", sizeof "utility");

			table->part[table->count++] = cur;
			in_part = false;
			continue;
		}

		if (strcmp(key, "part") == 0)
			return fail(err, line, "part '%s' was never closed with end", cur.id);

		if (strcmp(key, "label") == 0) {
			if (n < 2 || !joinWords(cur.label, sizeof cur.label, tok, 1, n))
				return fail(err, line, "label is empty or too long");
			continue;
		}

		if (strcmp(key, "category") == 0) {
			if (n != 2 || !copyId(cur.category, sizeof cur.category, tok[1]))
				return fail(err, line, "category needs one name");
			continue;
		}

		if (strcmp(key, "sprite") == 0) {
			if (n != 2 || !copyId(cur.sprite, sizeof cur.sprite, tok[1]))
				return fail(err, line, "sprite needs one name");
			continue;
		}

		if (strcmp(key, "size") == 0) {
			if (n != 3 || !tokFloat(tok[1], &cur.width) || !tokFloat(tok[2], &cur.height))
				return fail(err, line, "size needs width and height in metres");
			continue;
		}

		if (strcmp(key, "mass") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.dry_mass))
				return fail(err, line, "mass needs one number in kg");
			continue;
		}

		if (strcmp(key, "fuel") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.fuel_mass))
				return fail(err, line, "fuel needs one number in kg");
			continue;
		}

		if (strcmp(key, "thrust") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.thrust_vac))
				return fail(err, line, "thrust needs one number in newtons");
			continue;
		}

		if (strcmp(key, "isp") == 0) {
			if (n != 3 || !tokFloat(tok[1], &cur.isp_sl) || !tokFloat(tok[2], &cur.isp_vac))
				return fail(err, line, "isp needs sea-level and vacuum seconds");
			continue;
		}

		if (strcmp(key, "drag") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.cd))
				return fail(err, line, "drag needs one coefficient");
			continue;
		}

		// 5.2. Newton-seconds, applied equal and opposite to the two stages the moment
		// the join is cut. SI like everything else here: a 4000 figure on a 4300 kg
		// upper stage is a metre per second of separation, which is what it reads as.
		if (strcmp(key, "separate") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.sep_impulse))
				return fail(err, line, "separate needs one impulse in newton-seconds");
			continue;
		}

		// 5.3. Newtons of axial force the join above this part carries before it lets go.
		// Optional, and zero — the default — means indestructible. See sim/part.h.
		if (strcmp(key, "strength") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.joint_strength))
				return fail(err, line, "strength needs one force in newtons");
			continue;
		}

		// 5.5. DEGREES in the file, radians in the struct — the conversion is here so that
		// nothing downstream ever has to know which unit it is holding. Optional; zero, the
		// default, is a fixed engine.
		if (strcmp(key, "gimbal") == 0) {
			float deg;
			if (n != 2 || !tokFloat(tok[1], &deg))
				return fail(err, line, "gimbal needs one half-range in degrees");
			cur.gimbal_range = deg * 3.14159265358979323846f / 180.0f;
			continue;
		}

	// 5.5. Newtons PER NOZZLE, and the flag that says this part is an RCS block at all.
		// The four-nozzle layout is a convention; see sim/part.h.
		if (strcmp(key, "rcs") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.rcs_force))
				return fail(err, line, "rcs needs one force per nozzle in newtons");
			continue;
		}

		// 6. FULL canopy area in m^2 — the flag that says this part is a parachute. The
		// drogue fraction of it is fixed in sim/mechanics.h rather than stated here, so
		// a chute cannot quietly disagree with the state machine about its own ladder.
		if (strcmp(key, "chute") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.chute_area))
				return fail(err, line, "chute needs one area in m^2");
			continue;
		}

		// 6. Metres below the part's own hull bottom the deployed foot reaches — the flag
		// that says this part is a landing leg.
		if (strcmp(key, "legs") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.leg_reach))
				return fail(err, line, "legs needs one reach in metres");
			continue;
		}

		// P7. Metres of magnetic capture reach per face — the flag that says this part is a
		// docking port at all. The closing-speed and weld-timing rules are constants in
		// sim/docking.h, not data: see the field note in sim/part.h.
		if (strcmp(key, "dock") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.dock_range))
				return fail(err, line, "dock needs one range in metres");
			continue;
		}

		// P16. How many people this part can fly the rocket with — the flag that says the
		// part is a command pod at all. Parsed through the same tokFloat every other number
		// here uses and then narrowed to an int, rather than adding a second numeric reader:
		// a whole-number check is one comparison, and refusing "1.5 crew" at parse time is
		// better than rounding it somewhere nobody looks.
		if (strcmp(key, "crew") == 0) {
			float c;
			if (n != 2 || !tokFloat(tok[1], &c))
				return fail(err, line, "crew needs one count");
			if (c < 0.0f || c > 16.0f || c != (float)(int)c)
				return fail(err, line, "crew must be a whole count from 0 to 16");
			cur.crew = (int)c;
			continue;
		}

		// P18. How many autopilot cores this part carries — the other half of the command
		// flag, and the thing that lets a satellite fly with nobody aboard. Same whole-count
		// treatment as `crew`, and a much lower ceiling: four cores is already more
		// redundancy than a 2D game will ever read.
		if (strcmp(key, "probe") == 0) {
			float c;
			if (n != 2 || !tokFloat(tok[1], &c))
				return fail(err, line, "probe needs one count");
			if (c < 0.0f || c > 4.0f || c != (float)(int)c)
				return fail(err, line, "probe must be a whole count from 0 to 4");
			cur.probe = (int)c;
			continue;
		}

		// P18. THE ELECTRICAL FAMILY. Joules for a store, watts for everything that makes
		// or spends it — SI with no conversion, like every other number in this file.
		if (strcmp(key, "battery") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.charge_max))
				return fail(err, line, "battery needs one capacity in joules");
			continue;
		}

		if (strcmp(key, "solar") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.solar_output))
				return fail(err, line, "solar needs one output in watts");
			continue;
		}

		if (strcmp(key, "rtg") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.rtg_output))
				return fail(err, line, "rtg needs one output in watts");
			continue;
		}

		if (strcmp(key, "draw") == 0) {
			if (n != 2 || !tokFloat(tok[1], &cur.power_draw))
				return fail(err, line, "draw needs one load in watts");
			continue;
		}

		if (strcmp(key, "hull") == 0) {
			const int vals = n - 1;
			if (vals < 6 || (vals & 1))
				return fail(err, line, "hull needs at least 3 x/y pairs");
			if (vals / 2 > PART_HULL_MAX)
				return fail(err, line, "hull has more than %d vertices", PART_HULL_MAX);
			if (cur.hull_count != 0)
				return fail(err, line, "part '%s' has two hulls", cur.id);

			for (int i = 0; i < vals / 2; i++) {
				if (!tokFloat(tok[1 + i * 2], &cur.hull[i].x) ||
				    !tokFloat(tok[2 + i * 2], &cur.hull[i].y))
					return fail(err, line, "hull vertex %d is not a number", i);
			}
			cur.hull_count = vals / 2;
			continue;
		}

		if (strcmp(key, "node") == 0) {
			if (n != 4)
				return fail(err, line, "node needs a name and an x/y in metres");
			if (cur.node_count >= PART_NODE_MAX)
				return fail(err, line, "part '%s' has more than %d nodes",
				            cur.id, PART_NODE_MAX);

			PartNode *nd = &cur.node[cur.node_count];
			if (!copyId(nd->name, sizeof nd->name, tok[1]))
				return fail(err, line, "node name '%s' is empty or too long", tok[1]);
			if (partNodeIndex(&cur, nd->name) >= 0)
				return fail(err, line, "duplicate node '%s'", nd->name);
			if (!tokFloat(tok[2], &nd->pos.x) || !tokFloat(tok[3], &nd->pos.y))
				return fail(err, line, "node '%s' position is not a number", nd->name);

			cur.node_count++;
			continue;
		}

		// `engine` names an EXISTING node, so it has to come after it in the file.
		// That ordering rule is why the lookup is here and not deferred to validate:
		// the error wanted is "there is no node called bottom", on the engine's line.
		if (strcmp(key, "engine") == 0) {
			if (n != 2)
				return fail(err, line, "engine needs one node name");
			const int idx = partNodeIndex(&cur, tok[1]);
			if (idx < 0)
				return fail(err, line, "engine names node '%s', which does not exist "
				            "above it", tok[1]);
			cur.engine_node = idx;
			continue;
		}

		return fail(err, line, "unknown key '%s'", key);
	}

	if (in_part)
		return fail(err, part_line, "part '%s' was never closed with end", cur.id);
	if (table->count == 0)
		return fail(err, 0, "no parts defined");

	return true;
}
