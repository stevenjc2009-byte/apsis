// APSIS — part definition format tests (Phase 4.1).
//
// Two jobs, and the second is the one that matters.
//
// 1. The parser reads what it is supposed to read.
// 2. THE PARSER REFUSES WHAT IT IS SUPPOSED TO REFUSE, on the right line. Every
//    validation rule in part.c is a claim that a particular kind of bad data cannot
//    reach the solver, and a claim like that is worthless unless something proves the
//    check can go red. So most of this file is deliberately-broken part definitions.
//
// Section 1 parses `data/parts.txt` — the file that actually ships — rather than an
// inline copy of it. An inline copy would test the parser against a string that nobody
// loads, and would go stale the first time the real file changed. Reading it here is
// the reason the buffer interface exists (see part.h).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/part.h"
#include "test.h"

// A minimal valid part, in pieces, so the line numbers asserted below can be counted by
// hand: P_HEAD is lines 1-4, and whatever follows starts at line 5.
#define P_HEAD \
	"part p\n" \
	"\tsprite s\n" \
	"\tsize 1 1\n" \
	"\tmass 10\n"

// One line. A unit square, counter-clockwise.
#define P_HULL "\thull -0.5 -0.5  0.5 -0.5  0.5 0.5  -0.5 0.5\n"

static bool parseText(PartTable *t, const char *text, PartParseError *e)
{
	memset(e, 0, sizeof *e);
	return partTableParse(t, text, strlen(text), e);
}

static void expectFail(const char *what, const char *text, int want_line)
{
	char n1[160], n2[160];
	PartTable t;
	PartParseError e;

	snprintf(n1, sizeof n1, "rejected: %s", what);
	snprintf(n2, sizeof n2, "rejected: %s, reported on the right line", what);

	const bool ok = parseText(&t, text, &e);
	CHECK_TRUE(n1, !ok);
	CHECK_EQ_INT(n2, ok ? -1 : e.line, want_line);
}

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
	*out_len = got;
	return buf;
}

void test_part(void);

void test_part(void)
{
	printf("\n-- part definition format (4.1) --\n");

	// ---------------------------------------------------------------------------
	// 1. The file that actually ships.
	// ---------------------------------------------------------------------------
	{
		size_t len = 0;
		char *text = readWholeFile("data/parts.txt", &len);
		CHECK_TRUE("data/parts.txt opens (run from the project root)", text != NULL);

		if (text) {
			PartTable t;
			PartParseError e;
			memset(&e, 0, sizeof e);
			const bool ok = partTableParse(&t, text, len, &e);
			if (!ok)
				printf("      parse error, line %d: %s\n", e.line, e.msg);
			CHECK_TRUE("the shipping part file parses", ok);

			if (ok) {
				// Two at Phase 4, three since 5.2 added the decoupler, four since
				// 5.5 added the RCS block, five since the half-size tank arrived,
				// eleven since the v0.4 library grew the tank family out to tiny,
				// medium and wide, extended the engine ladder with the Saker and
				// the Condor, and finally shipped the nose cone part.h promised.
				// Fourteen since P6's parachute and legs and P7's docking port
				// arrived. Thirty-one since P16 answered steve's part request of
				// 2026-08-23 — a command pod, two more tanks, three more engines,
				// two more nose cones, two fins, two separators, an adapter, a
				// girder, a large chute, large legs and an RCS nozzle.
				// Pinned to an exact count on purpose: a part that appears
				// in this file without a test is a part nothing checks the numbers of.
				//
				// Forty-eight since P19 answered the parts half of steve's overnight
				// brief of 2026-08-24: the 1 m tank ladder he asked for by name
				// ("small, medium and large for that one meter"), three solid
				// structural blocks at 1/2/4 m, two more command pods, two probe
				// cores, the whole new ELECTRICAL rail — two batteries, two solar
				// panels and an RTG — a drogue chute and a large docking port.
				CHECK_EQ_INT("it defines forty-eight parts", t.count, 48);

				const Part *tank = partFind(&t, "tank_small");
				const Part *eng  = partFind(&t, "engine_small");
				const Part *dec  = partFind(&t, "decoupler_small");
				const Part *rcs  = partFind(&t, "rcs_block");
				const Part *half = partFind(&t, "tank_half");
				const Part *tiny = partFind(&t, "tank_tiny");
				const Part *med  = partFind(&t, "tank_med");
				const Part *wide = partFind(&t, "tank_wide");
				const Part *nose = partFind(&t, "nose_cone");
				const Part *mid  = partFind(&t, "engine_mid");
				const Part *big  = partFind(&t, "engine_big");
				CHECK_TRUE("tank_small is there", tank != NULL);
				CHECK_TRUE("engine_small is there", eng != NULL);
				CHECK_TRUE("decoupler_small is there", dec != NULL);
				CHECK_TRUE("rcs_block is there", rcs != NULL);
				CHECK_TRUE("tank_half is there", half != NULL);
				CHECK_TRUE("tank_tiny is there", tiny != NULL);
				CHECK_TRUE("tank_med is there", med != NULL);
				CHECK_TRUE("tank_wide is there", wide != NULL);
				CHECK_TRUE("nose_cone is there", nose != NULL);
				CHECK_TRUE("engine_mid is there", mid != NULL);
				CHECK_TRUE("engine_big is there", big != NULL);
				CHECK_TRUE("a part that does not exist is not there",
				           partFind(&t, "nope") == NULL);

				if (dec) {
					// 4000 N s under a 4300 kg upper stage is 0.93 m/s of
					// separation - the figure data/parts.txt reasons about.
					// P16 gave the master spec's seven categories their own rail
					// entries, so the decoupler moved out of the utility drawer it
					// was parked in and into the one named for what it does.
					CHECK_TRUE("the decoupler is filed under separation",
					           strcmp(dec->category, "separation") == 0);
					CHECK_NEAR_F("the decoupler carries 4000 N s",
					             dec->sep_impulse, 4000.0f, 0.001f);
					CHECK_TRUE("the decoupler is a decoupler", partIsDecoupler(dec));
					CHECK_TRUE("the decoupler is not an engine", !partIsEngine(dec));
					CHECK_TRUE("the decoupler is not a tank", !partIsTank(dec));
					CHECK_EQ_INT("the decoupler has two nodes", dec->node_count, 2);
					CHECK_NEAR_F("it is half a metre tall", dec->height, 0.5f, 0.001f);
					// 8 texels per metre (BRANDING.md), so both sides must be whole
					// texels or tools/gen_atlas.py stops rather than rounding.
					CHECK_NEAR_F("its width is whole texels",
					             dec->width * 8.0f, 16.0f, 0.0001f);
					CHECK_NEAR_F("its height is whole texels",
					             dec->height * 8.0f, 4.0f, 0.0001f);
				}
				if (tank)
					CHECK_TRUE("the tank does not separate", !partIsDecoupler(tank));
				if (eng)
					CHECK_TRUE("the engine does not separate", !partIsDecoupler(eng));

				if (tank) {
					CHECK_TRUE("the tank's label kept its space",
					           strcmp(tank->label, "Small Tank") == 0);
					CHECK_NEAR_F("the tank is 3600 kg of fuel",
					             tank->fuel_mass, 3600.0f, 0.001f);
					CHECK_NEAR_F("the tank's wet mass is dry plus fuel",
					             partWetMass(tank), 4000.0f, 0.001f);
					CHECK_TRUE("the tank is a tank", partIsTank(tank));
					CHECK_TRUE("the tank is not an engine", !partIsEngine(tank));
					CHECK_EQ_INT("the tank has no engine node", tank->engine_node, -1);
					CHECK_EQ_INT("the tank's hull is a quad", tank->hull_count, 4);
					// Four, not the two it had through P15: P16 added `left` and
					// `right` at the flanks so radial parts — the fins and the
					// radial separator — have something to snap to. Every node in
					// the file used to sit on the centreline, which meant nothing
					// could mount on a tank's side at all.
					CHECK_EQ_INT("the tank has four nodes", tank->node_count, 4);
					CHECK_NEAR_F("the tank's top node is at the top of the hull",
					             tank->node[partNodeIndex(tank, "top")].pos.y,
					             tank->height * 0.5f, 0.001f);
					// `tanks` was renamed to `fuel` in P16 — the parts did not move,
					// the category took the word the master spec uses for it.
					CHECK_TRUE("the tank is filed under fuel",
					           strcmp(tank->category, "fuel") == 0);
				}

				if (half) {
					// The half-size tank: half of tank_small's volume in height
					// alone, so half of both masses. Everything else matches the
					// rest of the hull segments.
					CHECK_TRUE("the half tank's label kept its space",
					           strcmp(half->label, "Half Tank") == 0);
					CHECK_TRUE("the half tank is filed under fuel",
					           strcmp(half->category, "fuel") == 0);
					CHECK_NEAR_F("the half tank is 2.0 m wide",
					             half->width, 2.0f, 0.001f);
					CHECK_NEAR_F("the half tank is 2.0 m tall",
					             half->height, 2.0f, 0.001f);
					CHECK_NEAR_F("the half tank is 200 kg dry",
					             half->dry_mass, 200.0f, 0.001f);
					CHECK_NEAR_F("the half tank is 1800 kg of fuel",
					             half->fuel_mass, 1800.0f, 0.001f);
					CHECK_NEAR_F("the half tank's wet mass is dry plus fuel",
					             partWetMass(half), 2000.0f, 0.001f);
					CHECK_TRUE("the half tank is a tank", partIsTank(half));
					CHECK_TRUE("the half tank is not an engine", !partIsEngine(half));
					CHECK_TRUE("the half tank does not separate", !partIsDecoupler(half));
					CHECK_EQ_INT("the half tank has no engine node", half->engine_node, -1);
					CHECK_EQ_INT("the half tank's hull is a quad", half->hull_count, 4);
					CHECK_EQ_INT("the half tank has four nodes", half->node_count, 4);
					// 8 texels per metre (BRANDING.md), so both sides must be whole
					// texels or tools/gen_atlas.py stops rather than rounding.
					CHECK_NEAR_F("its width is whole texels",
					             half->width * 8.0f, 16.0f, 0.0001f);
					CHECK_NEAR_F("its height is whole texels",
					             half->height * 8.0f, 16.0f, 0.0001f);
				}

				// The v0.4 tank family. Each is checked against the tank law
				// data/parts.txt states once for all five: 50 kg of structure
				// and 450 kg of fuel per square metre of drawn area — so the
				// masses below are not four more magic numbers, they are the
				// same two numbers divided out again.
				if (tiny) {
					CHECK_TRUE("the tiny tank is filed under fuel",
					           strcmp(tiny->category, "fuel") == 0);
					CHECK_NEAR_F("the tiny tank is 2.0 m wide", tiny->width, 2.0f, 0.001f);
					CHECK_NEAR_F("the tiny tank is 1.0 m tall", tiny->height, 1.0f, 0.001f);
					CHECK_NEAR_F("the tiny tank is 100 kg dry", tiny->dry_mass, 100.0f, 0.001f);
					CHECK_NEAR_F("the tiny tank is 900 kg of fuel",
					             tiny->fuel_mass, 900.0f, 0.001f);
					CHECK_NEAR_F("the tiny tank's wet mass is dry plus fuel",
					             partWetMass(tiny), 1000.0f, 0.001f);
					CHECK_TRUE("the tiny tank is a tank", partIsTank(tiny));
					CHECK_TRUE("the tiny tank is nothing else",
					           !partIsEngine(tiny) && !partIsDecoupler(tiny));
					CHECK_EQ_INT("the tiny tank's hull is a quad", tiny->hull_count, 4);
					CHECK_EQ_INT("the tiny tank has four nodes", tiny->node_count, 4);
					CHECK_NEAR_F("its width is whole texels",
					             tiny->width * 8.0f, 16.0f, 0.0001f);
					CHECK_NEAR_F("its height is whole texels",
					             tiny->height * 8.0f, 8.0f, 0.0001f);
				}

				if (med) {
					CHECK_TRUE("the medium tank is filed under fuel",
					           strcmp(med->category, "fuel") == 0);
					CHECK_NEAR_F("the medium tank is 2.0 m wide", med->width, 2.0f, 0.001f);
					CHECK_NEAR_F("the medium tank is 6.0 m tall", med->height, 6.0f, 0.001f);
					CHECK_NEAR_F("the medium tank is 600 kg dry", med->dry_mass, 600.0f, 0.001f);
					CHECK_NEAR_F("the medium tank is 5400 kg of fuel",
					             med->fuel_mass, 5400.0f, 0.001f);
					CHECK_NEAR_F("the medium tank's wet mass is dry plus fuel",
					             partWetMass(med), 6000.0f, 0.001f);
					CHECK_TRUE("the medium tank is a tank", partIsTank(med));
					CHECK_TRUE("the medium tank is nothing else",
					           !partIsEngine(med) && !partIsDecoupler(med));
					CHECK_EQ_INT("the medium tank's hull is a quad", med->hull_count, 4);
					CHECK_EQ_INT("the medium tank has four nodes", med->node_count, 4);
					CHECK_NEAR_F("its width is whole texels",
					             med->width * 8.0f, 16.0f, 0.0001f);
					CHECK_NEAR_F("its height is whole texels",
					             med->height * 8.0f, 48.0f, 0.0001f);
				}

				if (wide) {
					// The first break from the 2.0 m girth: twice the diameter at
					// tank_small's height, so by the area law exactly twice both
					// of its figures.
					CHECK_TRUE("the wide tank is filed under fuel",
					           strcmp(wide->category, "fuel") == 0);
					CHECK_NEAR_F("the wide tank is 4.0 m wide", wide->width, 4.0f, 0.001f);
					CHECK_NEAR_F("the wide tank is 4.0 m tall", wide->height, 4.0f, 0.001f);
					CHECK_NEAR_F("the wide tank is 800 kg dry", wide->dry_mass, 800.0f, 0.001f);
					CHECK_NEAR_F("the wide tank is 7200 kg of fuel",
					             wide->fuel_mass, 7200.0f, 0.001f);
					CHECK_NEAR_F("the wide tank's wet mass is dry plus fuel",
					             partWetMass(wide), 8000.0f, 0.001f);
					CHECK_TRUE("the wide tank is a tank", partIsTank(wide));
					CHECK_TRUE("the wide tank is nothing else",
					           !partIsEngine(wide) && !partIsDecoupler(wide));
					CHECK_EQ_INT("the wide tank's hull is a quad", wide->hull_count, 4);
					// Four like the rest of the family, but its flank nodes sit at
					// +/-2.0 m rather than +/-1.0: the side node goes on the hull,
					// and this is the only tank that broke the 2.0 m girth.
					CHECK_EQ_INT("the wide tank has four nodes", wide->node_count, 4);
					CHECK_NEAR_F("the wide tank's right node is on its flank",
					             wide->node[partNodeIndex(wide, "right")].pos.x,
					             wide->width * 0.5f, 0.001f);
					CHECK_NEAR_F("its width is whole texels",
					             wide->width * 8.0f, 32.0f, 0.0001f);
					CHECK_NEAR_F("its height is whole texels",
					             wide->height * 8.0f, 32.0f, 0.0001f);
				}

				if (nose) {
					// The cap. Inert by construction — no thrust, no fuel, no
					// impulse, no nozzles — so every derived flag must read
					// false, and the join it carries is the only live number.
					// P16 moved it to `aerodynamics`, alongside the two new cones
					// and the two fins — it is drag furniture, not utility.
					CHECK_TRUE("the nose cone is filed under aerodynamics",
					           strcmp(nose->category, "aerodynamics") == 0);
					CHECK_NEAR_F("the nose cone is 2.0 m wide", nose->width, 2.0f, 0.001f);
					CHECK_NEAR_F("the nose cone is 2.0 m tall", nose->height, 2.0f, 0.001f);
					CHECK_NEAR_F("the nose cone is 100 kg dry", nose->dry_mass, 100.0f, 0.001f);
					CHECK_TRUE("the nose cone carries no fuel", !partIsTank(nose));
					CHECK_TRUE("the nose cone is none of engine, decoupler or RCS",
					           !partIsEngine(nose) && !partIsDecoupler(nose) &&
					           !partIsRcs(nose));
					CHECK_EQ_INT("the nose cone's hull is a quad", nose->hull_count, 4);
					CHECK_EQ_INT("the nose cone has two nodes", nose->node_count, 2);
					CHECK_NEAR_F("its width is whole texels",
					             nose->width * 8.0f, 16.0f, 0.0001f);
					CHECK_NEAR_F("its height is whole texels",
					             nose->height * 8.0f, 16.0f, 0.0001f);
				}

				if (eng) {
					// A label given in the file wins; the id is only the fallback.
					CHECK_TRUE("the engine's label is not its id",
					           strcmp(eng->label, "Kestrel") == 0);
					// `engines` was renamed to `propulsion` in P16, the master
					// spec's word; the engines themselves did not move.
					CHECK_TRUE("the engine is filed under propulsion",
					           strcmp(eng->category, "propulsion") == 0);
					CHECK_TRUE("the engine is an engine", partIsEngine(eng));
					CHECK_TRUE("the engine carries no fuel of its own",
					           !partIsTank(eng));
					CHECK_NEAR_F("the engine is 120 kN in vacuum",
					             eng->thrust_vac, 120000.0f, 0.1f);
					CHECK_TRUE("vacuum isp beats sea-level isp",
					           eng->isp_vac > eng->isp_sl);
					CHECK_TRUE("the engine node exists",
					           eng->engine_node >= 0 &&
					           eng->engine_node < eng->node_count);
					CHECK_TRUE("thrust comes out of the bottom",
					           eng->node[eng->engine_node].pos.y < 0.0f);
					CHECK_EQ_INT("a node name that is not there is -1",
					             partNodeIndex(eng, "side"), -1);
				}

				// v0.4. The ladder above the Kestrel, pinned at its anchors:
				// thrust tiers are EXACT multiples of the Kestrel's 120 kN, isp
				// drifts up with bell size rather than with the tier (a 1.5x isp
				// scaling would make the mid strictly better in every column),
				// and gimbal range falls as the nozzles get heavier to swing.
				if (mid && big) {
					CHECK_TRUE("both new engines are filed under propulsion",
					           strcmp(mid->category, "propulsion") == 0 &&
					           strcmp(big->category, "propulsion") == 0);
					CHECK_NEAR_F("the Saker is 180 kN in vacuum — exactly 1.5 Kestrels",
					             mid->thrust_vac, 180000.0f, 0.1f);
					CHECK_NEAR_F("the Condor is 300 kN in vacuum — exactly 2.5 Kestrels",
					             big->thrust_vac, 300000.0f, 0.1f);
					CHECK_TRUE("both new engines prefer vacuum isp",
					           mid->isp_vac > mid->isp_sl && big->isp_vac > big->isp_sl);
					CHECK_TRUE("neither new engine carries fuel",
					           !partIsTank(mid) && !partIsTank(big));
					CHECK_TRUE("both fire from a node below centre",
					           mid->engine_node >= 0 &&
					           mid->node[mid->engine_node].pos.y < 0.0f &&
					           big->engine_node >= 0 &&
					           big->node[big->engine_node].pos.y < 0.0f);
					CHECK_NEAR_F("4 degrees reached the table as radians",
					             mid->gimbal_range, 0.0698132f, 1e-5f);
					CHECK_NEAR_F("3 degrees reached the table as radians",
					             big->gimbal_range, 0.0523599f, 1e-5f);
					CHECK_NEAR_F("both new joins are rated 4 MN too",
					             mid->joint_strength, 4000000.0f, 1.0f);
					CHECK_NEAR_F("the Saker is whole texels",
					             mid->width * 8.0f, 24.0f, 0.0001f);
					CHECK_NEAR_F("the Condor is whole texels",
					             big->width * 8.0f, 32.0f, 0.0001f);
				}

				// 5.3. `strength` is the axial force the join ABOVE a part carries
				// before it lets go. Every shipping part carries the same 4 MN,
				// and data/parts.txt derives that number in its header — if it is
				// ever retuned this is the assertion that says so out loud rather
				// than letting a rocket quietly start surviving crashes.
				if (tank && eng && dec) {
					CHECK_NEAR_F("the tank's join is rated 4 MN",
					             tank->joint_strength, 4000000.0f, 1.0f);
					CHECK_NEAR_F("the engine's join is rated 4 MN",
					             eng->joint_strength, 4000000.0f, 1.0f);
					CHECK_NEAR_F("the decoupler's join is rated 4 MN",
					             dec->joint_strength, 4000000.0f, 1.0f);
					CHECK_TRUE("the tank's join can break", partCanBreak(tank));
					CHECK_TRUE("the engine's join can break", partCanBreak(eng));
					CHECK_TRUE("the decoupler's join can break", partCanBreak(dec));
				}

				// 5.5. The shipping engine gimbals, and the number it gimbals by
				// has to survive the DEGREES-to-RADIANS conversion at parse time.
				// Asserting the radian value here rather than the degree one is
				// deliberate: everything downstream is handed radians, so this is
				// the assertion that goes red if the conversion is ever dropped or
				// doubled up.
				if (eng) {
					CHECK_TRUE("the engine can gimbal", partCanGimbal(eng));
					CHECK_NEAR_F("5 degrees reached the table as radians",
					             eng->gimbal_range, 0.0872665f, 1e-5f);
					CHECK_TRUE("the engine is not an RCS block", !partIsRcs(eng));
				}
				if (tank)
					CHECK_TRUE("the tank cannot gimbal", !partCanGimbal(tank));
				if (dec)
					CHECK_TRUE("the decoupler cannot gimbal", !partCanGimbal(dec));

				if (rcs) {
					CHECK_TRUE("the RCS block is an RCS block", partIsRcs(rcs));
					CHECK_NEAR_F("its nozzles are 500 N each",
					             rcs->rcs_force, 500.0f, 0.001f);
					CHECK_TRUE("it is not an engine", !partIsEngine(rcs));
					CHECK_TRUE("it is not a tank", !partIsTank(rcs));
					CHECK_TRUE("it does not separate", !partIsDecoupler(rcs));
					CHECK_TRUE("it cannot gimbal", !partCanGimbal(rcs));
					CHECK_EQ_INT("it has no engine node", rcs->engine_node, -1);
					CHECK_EQ_INT("it has two nodes so it stacks inline",
					             rcs->node_count, 2);
					// Same rule as the decoupler: 8 texels per metre, so both sides
					// have to be whole texels or tools/gen_atlas.py stops.
					CHECK_NEAR_F("its width is whole texels",
					             rcs->width * 8.0f, 16.0f, 0.0001f);
					CHECK_NEAR_F("its height is whole texels",
					             rcs->height * 8.0f, 4.0f, 0.0001f);
				}

				// -----------------------------------------------------------
				// P16. The seventeen parts steve asked for on 2026-08-23, and
				// the one new capability that came with them. The count pin at
				// the top of this block says a part with no test is a part
				// nothing checks the numbers of — this is those numbers.
				// -----------------------------------------------------------
				const Part *pod    = partFind(&t, "command_pod");
				const Part *large  = partFind(&t, "tank_large");
				const Part *whalf  = partFind(&t, "tank_wide_half");
				const Part *etiny  = partFind(&t, "engine_tiny");
				const Part *ehuge  = partFind(&t, "engine_huge");
				const Part *evac   = partFind(&t, "engine_vac");
				const Part *nwide  = partFind(&t, "nose_cone_wide");
				const Part *nlong  = partFind(&t, "nose_cone_long");
				const Part *fins   = partFind(&t, "fin_small");
				const Part *finl   = partFind(&t, "fin_large");
				const Part *sepw   = partFind(&t, "separator_wide");
				const Part *sepr   = partFind(&t, "separator_radial");
				const Part *adapt  = partFind(&t, "adapter_wide");
				const Part *gird   = partFind(&t, "girder");
				const Part *chutel = partFind(&t, "parachute_large");
				const Part *legsl  = partFind(&t, "legs_large");
				const Part *rcsn   = partFind(&t, "rcs_nozzle");
				CHECK_TRUE("every P16 part is in the table",
				           pod && large && whalf && etiny && ehuge && evac &&
				           nwide && nlong && fins && finl && sepw && sepr &&
				           adapt && gird && chutel && legsl && rcsn);

				if (pod) {
					// The whole point of the pod. steve's rule, in his words:
					// "rockets cannot launch unless they have a command pod".
					// partIsCommand is the question; scene/editor.c is where the
					// refusal lives.
					CHECK_EQ_INT("the pod carries one crew", pod->crew, 1);
					CHECK_TRUE("the pod can command", partIsCommand(pod));
					CHECK_TRUE("the pod is filed under command",
					           strcmp(pod->category, "command") == 0);
					CHECK_TRUE("the pod is inert otherwise",
					           !partIsEngine(pod) && !partIsTank(pod) &&
					           !partIsDecoupler(pod) && !partIsRcs(pod));
					CHECK_NEAR_F("the pod is 500 kg dry", pod->dry_mass, 500.0f, 0.001f);
				}
				// The control the flag needs: if EVERY part answered yes, or every
				// part answered no, the launch gate would be untestable. These two
				// are the parts a craft is otherwise made of.
				if (tank)
					CHECK_TRUE("a tank cannot command", !partIsCommand(tank));
				if (eng)
					CHECK_TRUE("an engine cannot command", !partIsCommand(eng));

				// The tank law again — 50 kg of structure and 450 kg of fuel per
				// square metre of drawn area — carried out to the two new sizes,
				// so they are not two more magic numbers either.
				if (large) {
					CHECK_TRUE("the large tank is filed under fuel",
					           strcmp(large->category, "fuel") == 0);
					CHECK_NEAR_F("32 square metres is 1600 kg dry",
					             large->dry_mass, 1600.0f, 0.001f);
					CHECK_NEAR_F("...and 14400 kg of fuel",
					             large->fuel_mass, 14400.0f, 0.001f);
					CHECK_EQ_INT("it has flank nodes like the rest of the family",
					             large->node_count, 4);
				}
				if (whalf) {
					CHECK_NEAR_F("8 square metres is 400 kg dry",
					             whalf->dry_mass, 400.0f, 0.001f);
					CHECK_NEAR_F("...and 3600 kg of fuel",
					             whalf->fuel_mass, 3600.0f, 0.001f);
				}

				// The engine ladder's two new ends and the vacuum bell. The vacuum
				// engine is the one worth pinning: its sea-level isp is DELIBERATELY
				// terrible, which is the only thing stopping it being a free upgrade.
				if (etiny && ehuge && evac) {
					CHECK_TRUE("all three are filed under propulsion",
					           strcmp(etiny->category, "propulsion") == 0 &&
					           strcmp(ehuge->category, "propulsion") == 0 &&
					           strcmp(evac->category, "propulsion") == 0);
					CHECK_NEAR_F("the Sparrow is 40 kN", etiny->thrust_vac, 40000.0f, 0.1f);
					CHECK_NEAR_F("the Titan is 750 kN", ehuge->thrust_vac, 750000.0f, 0.1f);
					// Against ALL FIVE other engines, not just one neighbour — a single
					// comparison only proves "smaller than eng", which is compatible
					// with the Sparrow secretly being the second-largest of the six.
					CHECK_TRUE("the Sparrow is the smallest of the six",
					           etiny->thrust_vac < eng->thrust_vac &&
					           etiny->thrust_vac < mid->thrust_vac &&
					           etiny->thrust_vac < big->thrust_vac &&
					           etiny->thrust_vac < ehuge->thrust_vac &&
					           etiny->thrust_vac < evac->thrust_vac);
					CHECK_TRUE("the Titan is the largest of the six",
					           ehuge->thrust_vac > eng->thrust_vac &&
					           ehuge->thrust_vac > mid->thrust_vac &&
					           ehuge->thrust_vac > big->thrust_vac &&
					           ehuge->thrust_vac > etiny->thrust_vac &&
					           ehuge->thrust_vac > evac->thrust_vac);
					CHECK_TRUE("the Frontier is punished at sea level",
					           evac->isp_sl < evac->isp_vac * 0.5f);
					CHECK_TRUE("...and rewarded in vacuum",
					           evac->isp_vac > eng->isp_vac);
					CHECK_TRUE("all three fire downward",
					           etiny->node[etiny->engine_node].pos.y < 0.0f &&
					           ehuge->node[ehuge->engine_node].pos.y < 0.0f &&
					           evac->node[evac->engine_node].pos.y < 0.0f);
				}

				// Fins. Drag is what makes them stabilising rather than decorative
				// — Phase 3 applies drag at a cd-weighted centre of pressure, so a
				// fin with the nose cone's drag would do nothing at all.
				if (fins && finl && nose) {
					CHECK_TRUE("both fins are filed under aerodynamics",
					           strcmp(fins->category, "aerodynamics") == 0 &&
					           strcmp(finl->category, "aerodynamics") == 0);
					CHECK_TRUE("a fin drags harder than a nose cone",
					           fins->cd > nose->cd);
					CHECK_TRUE("the large fin drags harder than the small one",
					           finl->cd > fins->cd);
					CHECK_EQ_INT("a fin mounts by one node only", fins->node_count, 1);
					CHECK_TRUE("that node is on its root edge",
					           partNodeIndex(fins, "root") >= 0);
					CHECK_EQ_INT("its hull is the triangle it is drawn as",
					             fins->hull_count, 3);
					CHECK_TRUE("a fin carries no fuel and no thrust",
					           !partIsTank(fins) && !partIsEngine(fins));
				}
				if (nwide && nlong) {
					CHECK_TRUE("both new cones are filed under aerodynamics",
					           strcmp(nwide->category, "aerodynamics") == 0 &&
					           strcmp(nlong->category, "aerodynamics") == 0);
					CHECK_NEAR_F("the wide cone caps a 4 m stack",
					             nwide->width, 4.0f, 0.001f);
					CHECK_NEAR_F("the long cone is taller than it is wide",
					             nlong->height - nlong->width, 2.0f, 0.001f);
				}

				// Separation. The wide separator has to shove twice the mass the
				// small one does, so it carries twice the impulse.
				if (sepw && sepr && dec) {
					CHECK_TRUE("both are filed under separation",
					           strcmp(sepw->category, "separation") == 0 &&
					           strcmp(sepr->category, "separation") == 0);
					CHECK_TRUE("both actually separate",
					           partIsDecoupler(sepw) && partIsDecoupler(sepr));
					CHECK_NEAR_F("the wide separator carries 8000 N s",
					             sepw->sep_impulse, 8000.0f, 0.001f);
					CHECK_TRUE("...which is twice the small one",
					           sepw->sep_impulse > dec->sep_impulse * 1.99f);
					CHECK_EQ_INT("the radial separator mounts sideways",
					             sepr->node_count, 2);
				}

				// Structural. These two are the only parts in the file that carry
				// no capability at all — the assertion is that they stay that way.
				if (adapt && gird) {
					CHECK_TRUE("both are filed under structural",
					           strcmp(adapt->category, "structural") == 0 &&
					           strcmp(gird->category, "structural") == 0);
					CHECK_TRUE("the adapter does nothing but hold",
					           !partIsTank(adapt) && !partIsEngine(adapt) &&
					           !partIsDecoupler(adapt) && !partIsRcs(adapt) &&
					           !partIsCommand(adapt));
					CHECK_TRUE("the girder does nothing but hold",
					           !partIsTank(gird) && !partIsEngine(gird) &&
					           !partIsDecoupler(gird) && !partIsRcs(gird) &&
					           !partIsCommand(gird));
					CHECK_NEAR_F("the adapter is the 4 m to 2 m taper",
					             adapt->width, 4.0f, 0.001f);
					CHECK_EQ_INT("the girder mounts on all four sides",
					             gird->node_count, 4);
				}

				// Utility's three new members. Each is pinned on its ONE capability
				// number, which is also the flag that says what it is.
				if (chutel && legsl && rcsn) {
					CHECK_TRUE("the large chute is a chute", chutel->chute_area > 0.0f);
					CHECK_NEAR_F("it is worth 400 square metres of canopy",
					             chutel->chute_area, 400.0f, 0.001f);
					CHECK_EQ_INT("a chute mounts by its bottom only",
					             chutel->node_count, 1);
					CHECK_TRUE("the large legs are legs", legsl->leg_reach > 0.0f);
					CHECK_NEAR_F("they reach 1.4 m", legsl->leg_reach, 1.4f, 0.001f);
					CHECK_TRUE("the RCS nozzle is an RCS part", partIsRcs(rcsn));
					CHECK_NEAR_F("it is 250 N", rcsn->rcs_force, 250.0f, 0.001f);
					// Asserted as the ratio itself, not merely "less than" — a
					// less-than check would still pass at a tenth, or a thousandth,
					// of the block's force, which is not what "a HALF" claims.
					if (rcs) {
						CHECK_NEAR_F("it is exactly HALF of the block's 500 N per nozzle",
						             rcsn->rcs_force, rcs->rcs_force * 0.5f, 0.001f);
					}
				}

				// -----------------------------------------------------------
				// P19. The seventeen parts steve asked for on 2026-08-24, by
				// the same rule as the P16 block above: the count pin at the
				// top of this function says a part with no test is a part
				// nothing checks the numbers of, so these are those numbers.
				// -----------------------------------------------------------
				const Part *tss   = partFind(&t, "tank_slim_small");
				const Part *tsm   = partFind(&t, "tank_slim_med");
				const Part *tsl   = partFind(&t, "tank_slim_large");
				const Part *blk1  = partFind(&t, "block_one");
				const Part *blk2  = partFind(&t, "block_two");
				const Part *blk4  = partFind(&t, "block_four");
				const Part *podS  = partFind(&t, "command_pod_small");
				const Part *podL  = partFind(&t, "command_pod_large");
				const Part *prb   = partFind(&t, "probe_core");
				const Part *prbL  = partFind(&t, "probe_core_large");
				const Part *batS  = partFind(&t, "battery_small");
				const Part *batL  = partFind(&t, "battery_large");
				const Part *sol   = partFind(&t, "solar_panel");
				const Part *solL  = partFind(&t, "solar_panel_large");
				const Part *rtg   = partFind(&t, "rtg");
				const Part *drog  = partFind(&t, "parachute_drogue");
				const Part *dockL = partFind(&t, "docking_port_large");
				CHECK_TRUE("every P19 part is in the table",
				           tss && tsm && tsl && blk1 && blk2 && blk4 && podS &&
				           podL && prb && prbL && batS && batL && sol && solL &&
				           rtg && drog && dockL);

				// The 1 m ladder, which is the gap steve named: "if there's,
				// like, a one meter width, make sure there's small, medium, and
				// large for that one meter". Same tank law as every tank above
				// — 50 kg of structure and 450 kg of fuel per square metre —
				// so these are the same two numbers divided out again, not six
				// new magic ones. 1 m wide at 1/2/3 m tall is 1/2/3 m².
				if (tss && tsm && tsl) {
					CHECK_TRUE("all three are filed under fuel",
					           strcmp(tss->category, "fuel") == 0 &&
					           strcmp(tsm->category, "fuel") == 0 &&
					           strcmp(tsl->category, "fuel") == 0);
					CHECK_TRUE("all three are 1 m wide",
					           tss->width == 1.0f && tsm->width == 1.0f &&
					           tsl->width == 1.0f);
					CHECK_NEAR_F("1 square metre is 50 kg dry",
					             tss->dry_mass, 50.0f, 0.001f);
					CHECK_NEAR_F("...and 450 kg of fuel",
					             tss->fuel_mass, 450.0f, 0.001f);
					CHECK_NEAR_F("2 square metres is 100 kg dry",
					             tsm->dry_mass, 100.0f, 0.001f);
					CHECK_NEAR_F("...and 900 kg of fuel",
					             tsm->fuel_mass, 900.0f, 0.001f);
					CHECK_NEAR_F("3 square metres is 150 kg dry",
					             tsl->dry_mass, 150.0f, 0.001f);
					CHECK_NEAR_F("...and 1350 kg of fuel",
					             tsl->fuel_mass, 1350.0f, 0.001f);
					CHECK_TRUE("the ladder actually climbs",
					           tss->fuel_mass < tsm->fuel_mass &&
					           tsm->fuel_mass < tsl->fuel_mass);
					CHECK_TRUE("all three are tanks and nothing else",
					           partIsTank(tss) && partIsTank(tsm) &&
					           partIsTank(tsl) && !partIsEngine(tsl) &&
					           !partIsDecoupler(tsl));
					CHECK_EQ_INT("and they carry the family's four nodes",
					             tsl->node_count, 4);
				}

				// The structural blocks — "one little block, two block, four
				// block", in his words. 30 kg per square metre, which is the
				// same law the girder is priced on (60 kg at 1 x 2 m), so a
				// 2 m block is 2/4/8 m² and 60/120/240 kg.
				if (blk1 && blk2 && blk4) {
					CHECK_TRUE("all three are filed under structural",
					           strcmp(blk1->category, "structural") == 0 &&
					           strcmp(blk2->category, "structural") == 0 &&
					           strcmp(blk4->category, "structural") == 0);
					CHECK_NEAR_F("2 square metres is 60 kg",
					             blk1->dry_mass, 60.0f, 0.001f);
					CHECK_NEAR_F("4 square metres is 120 kg",
					             blk2->dry_mass, 120.0f, 0.001f);
					CHECK_NEAR_F("8 square metres is 240 kg",
					             blk4->dry_mass, 240.0f, 0.001f);
					CHECK_TRUE("a block does nothing but hold",
					           !partIsTank(blk2) && !partIsEngine(blk2) &&
					           !partIsDecoupler(blk2) && !partIsRcs(blk2) &&
					           !partIsCommand(blk2) && !partIsBattery(blk2));
					CHECK_TRUE("and carries no fuel",
					           blk4->fuel_mass == 0.0f);
				}

				// The pod variants. The load-bearing assertion is the crew
				// count, because partIsCommand is what the launch gate reads:
				// a variant that forgot `crew` would be a capsule that cannot
				// fly, and it would LOOK completely fine in the browser.
				if (podS && podL) {
					CHECK_TRUE("both are filed under command",
					           strcmp(podS->category, "command") == 0 &&
					           strcmp(podL->category, "command") == 0);
					CHECK_EQ_INT("the lander can carries one", podS->crew, 1);
					CHECK_EQ_INT("the heavy capsule carries three", podL->crew, 3);
					CHECK_TRUE("both can command",
					           partIsCommand(podS) && partIsCommand(podL));
					CHECK_TRUE("the heavy capsule is the heavier of the two",
					           podL->dry_mass > podS->dry_mass);
					CHECK_TRUE("neither is a tank or an engine",
					           !partIsTank(podL) && !partIsEngine(podL));
				}

				// Probe cores — "satellite probe cores that can be unmanned".
				// Two assertions matter: they command (so a craft can fly
				// without a crew), and they are NOT crewed (so the EVA path
				// and the pod art never see them as a capsule).
				if (prb && prbL) {
					CHECK_TRUE("both are filed under command",
					           strcmp(prb->category, "command") == 0 &&
					           strcmp(prbL->category, "command") == 0);
					CHECK_TRUE("a probe core commands",
					           partIsCommand(prb) && partIsProbe(prb));
					CHECK_EQ_INT("but carries nobody", prb->crew, 0);
					CHECK_TRUE("and it eats power to do it",
					           partDrawsPower(prb) && prb->power_draw > 0.0f);
					CHECK_TRUE("the large core draws more than the small one",
					           prbL->power_draw > prb->power_draw);
					// The control: a crewed pod is not a probe, or partIsProbe
					// would be true of everything that can command and the
					// distinction would be untestable.
					CHECK_TRUE("a crewed pod is not a probe", !partIsProbe(podS));
				}

				// The ELECTRICAL rail. Units are stated once in sim/electric.h
				// and are the thing to get wrong here: charge is JOULES, output
				// and draw are WATTS. A battery in watts would run a probe core
				// for a fraction of a second and look like a physics bug.
				if (batS && batL && sol && solL && rtg) {
					CHECK_TRUE("all five are filed under electrical",
					           strcmp(batS->category, "electrical") == 0 &&
					           strcmp(batL->category, "electrical") == 0 &&
					           strcmp(sol->category, "electrical") == 0 &&
					           strcmp(solL->category, "electrical") == 0 &&
					           strcmp(rtg->category, "electrical") == 0);
					CHECK_TRUE("the batteries store charge",
					           partIsBattery(batS) && partIsBattery(batL));
					CHECK_NEAR_F("the small cell is 150 kJ",
					             batS->charge_max, 150000.0f, 1.0f);
					CHECK_NEAR_F("the large cell is 900 kJ",
					             batL->charge_max, 900000.0f, 1.0f);
					CHECK_TRUE("a battery generates nothing on its own",
					           partPeakOutput(batS) == 0.0f);
					CHECK_TRUE("the panels generate",
					           partIsSolar(sol) && partIsSolar(solL));
					CHECK_NEAR_F("the small panel is 60 W",
					             sol->solar_output, 60.0f, 0.001f);
					CHECK_NEAR_F("the large panel is 140 W",
					             solL->solar_output, 140.0f, 0.001f);
					CHECK_TRUE("a panel stores nothing",
					           !partIsBattery(sol) && !partIsBattery(solL));
					CHECK_TRUE("the RTG generates too", partIsRtg(rtg));
					CHECK_NEAR_F("at 40 W", rtg->rtg_output, 40.0f, 0.001f);
					CHECK_TRUE("but not from sunlight", !partIsSolar(rtg));
					CHECK_TRUE("the RTG is the heaviest watt in the game",
					           rtg->dry_mass / rtg->rtg_output >
					           solL->dry_mass / solL->solar_output);
					// And the point of the whole family: an RTG can run a probe
					// core outright. sim/electric.h's worked example is exactly
					// this pair, so if this goes red that comment is a lie.
					if (prb)
						CHECK_TRUE("an RTG outruns a probe core's draw",
						           rtg->rtg_output > prb->power_draw);
				}

				// The drogue, which is a SEPARATE canopy and not a smaller main
				// — it exists to be deployed fast and high, so the assertion
				// that matters is that it is much smaller than the mains.
				if (drog && chutel) {
					CHECK_TRUE("the drogue is a chute", drog->chute_area > 0.0f);
					CHECK_NEAR_F("it is worth 40 square metres",
					             drog->chute_area, 40.0f, 0.001f);
					CHECK_TRUE("which is a fraction of the large main",
					           drog->chute_area < chutel->chute_area * 0.2f);
					CHECK_EQ_INT("and it mounts by its bottom only",
					             drog->node_count, 1);
				}

				// The large docking port, checked against the small one so the
				// family has a control: both dock, and the large one has the
				// wider capture range that is the only reason to carry it.
				if (dockL) {
					const Part *dockS = partFind(&t, "docking_port");
					CHECK_TRUE("the large port docks", dockL->dock_range > 0.0f);
					CHECK_TRUE("with a wider capture range than the small one",
					           dockS && dockL->dock_range > dockS->dock_range);
					CHECK_TRUE("...and it is heavier for it",
					           dockS && dockL->dry_mass > dockS->dry_mass);
				}
			}
			free(text);
		}
	}

	// ---------------------------------------------------------------------------
	// 2. The dull parts of the format, which are the ones that break quietly.
	// ---------------------------------------------------------------------------
	{
		PartTable t;
		PartParseError e;

		// A comment after a value, a comment-only line, blank lines, CRLF, and no
		// trailing newline at all — every one of these is something an editor or a
		// git checkout does to a file without asking.
		const char *awkward =
			"# leading comment\r\n"
			"\r\n"
			"part p   # trailing comment\r\n"
			"\tsprite s\r\n"
			"\tsize 1 1\r\n"
			"\tmass 10 # kilograms\r\n"
			"\thull -0.5 -0.5  0.5 -0.5  0.5 0.5  -0.5 0.5\r\n"
			"end";
		CHECK_TRUE("comments, blank lines, CRLF and no final newline all parse",
		           parseText(&t, awkward, &e));
		CHECK_EQ_INT("and it produced one part", t.count, 1);
		if (t.count == 1) {
			CHECK_NEAR_F("a trailing comment did not become part of the number",
			             t.part[0].dry_mass, 10.0f, 0.001f);
			CHECK_TRUE("a part with no label falls back to its id",
			           strcmp(t.part[0].label, "p") == 0);
			// 5.3. The default this whole design rests on: a part written before
			// `strength` existed is INDESTRUCTIBLE, so adding the field changed
			// the behaviour of nothing. A built-in finite default would have
			// silently made every old craft breakable.
			CHECK_NEAR_F("a part that says nothing about strength gets zero",
			             t.part[0].joint_strength, 0.0f, 0.0f);
			CHECK_TRUE("...and zero means its join cannot break",
			           !partCanBreak(&t.part[0]));
		}

		// len, not a NUL, is authoritative — the 3DS gets these bytes from bin2s,
		// which does not append a terminator.
		const char *unterminated = P_HEAD P_HULL "end\nGARBAGE";
		CHECK_TRUE("parsing stops at len, not at a NUL",
		           partTableParse(&t, unterminated,
		                          strlen(unterminated) - strlen("\nGARBAGE"), &e));
	}

	// ---------------------------------------------------------------------------
	// 3. Geometry the solver cannot have. These are the controls: each is a hull
	//    Box2D would accept and then simulate as something else.
	// ---------------------------------------------------------------------------
	{
		// The same quad as P_HULL, wound the other way. This is the control that
		// proves the winding check can go red — without it, "the hull is CCW" is an
		// assertion no test has ever seen fail.
		expectFail("a clockwise hull",
		           P_HEAD
		           "\thull -0.5 -0.5  -0.5 0.5  0.5 0.5  0.5 -0.5\n"
		           "end\n",
		           6);

		expectFail("a hull with a reflex corner",
		           P_HEAD
		           "\thull -1 -1   1 -1   0 0   1 1   -1 1\n"
		           "end\n",
		           6);

		// Legal geometry, illegal input: b2PolygonShape::Set welds collinear points
		// away, so the hull reaching the solver would not be the one in the file.
		expectFail("a hull with three points in a line",
		           P_HEAD
		           "\thull -1 -1   0 -1   1 -1   1 1   -1 1\n"
		           "end\n",
		           6);

		expectFail("a hull with nine vertices",
		           P_HEAD
		           "\thull 0 0  1 0  2 0  3 0  4 0  5 0  6 0  7 0  8 0\n"
		           "end\n",
		           5);

		expectFail("a hull with an odd number of coordinates",
		           P_HEAD
		           "\thull -1 -1  1 -1  1\n"
		           "end\n",
		           5);

		expectFail("a part with two hulls",
		           P_HEAD P_HULL
		           "\thull -1 -1  1 -1  1 1  -1 1\n"
		           "end\n",
		           6);

		expectFail("a part with no hull at all",
		           P_HEAD
		           "end\n",
		           5);
	}

	// ---------------------------------------------------------------------------
	// 4. Fields that must be present, and numbers that must be numbers.
	// ---------------------------------------------------------------------------
	{
		expectFail("a part with no sprite",
		           "part p\n"
		           "\tsize 1 1\n"
		           "\tmass 10\n"
		           P_HULL
		           "end\n",
		           5);

		expectFail("a part with no mass",
		           "part p\n"
		           "\tsprite s\n"
		           "\tsize 1 1\n"
		           P_HULL
		           "end\n",
		           5);

		expectFail("a part with zero size",
		           "part p\n"
		           "\tsprite s\n"
		           "\tsize 0 1\n"
		           "\tmass 10\n"
		           P_HULL
		           "end\n",
		           6);

		expectFail("negative fuel",
		           P_HEAD
		           "\tfuel -1\n"
		           P_HULL
		           "end\n",
		           7);

		// A negative thrust would drag the rocket backward under its own engine, and it
		// would do so QUIETLY: partIsEngine is `thrust_vac > 0.0f`, so a negative value
		// fails that test the same way zero does, which means it also slips past the
		// "thrust but no engine node" and "thrust but no isp" checks further down — those
		// only fire when thrust_vac is POSITIVE. P_HEAD is lines 1-4, so thrust is line 5,
		// the hull is 6, and `end` — where validation runs — is 7.
		expectFail("negative thrust",
		           P_HEAD
		           "\tthrust -50000\n"
		           P_HULL
		           "end\n",
		           7);

		// The positive control: an ordinary positive thrust, with the isp and engine node
		// it needs to be valid, still parses. Without this, "negative thrust is refused"
		// could pass by refusing every part that so much as mentions thrust.
		{
			PartTable t;
			PartParseError e;
			CHECK_TRUE("a part with a positive thrust parses",
			           parseText(&t, P_HEAD
			                     "\tthrust 50000\n"
			                     "\tisp 250 280\n"
			                     "\tnode bottom 0 -0.5\n"
			                     "\tengine bottom\n"
			                     P_HULL
			                     "end\n", &e));
			if (t.count == 1)
				CHECK_NEAR_F("...and keeps the newtons it was given",
				             t.part[0].thrust_vac, 50000.0f, 0.001f);
		}

		// 5.3. Negative is the one value that reads as though a limit had been set
		// while making partCanBreak false — i.e. it would produce an indestructible
		// part that LOOKS breakable in the file. Caught in partValidate, so the line
		// reported is the part's `end`, same as negative fuel above.
		expectFail("negative strength",
		           P_HEAD
		           "\tstrength -1\n"
		           P_HULL
		           "end\n",
		           7);

		expectFail("strength with two values",
		           "part p\n"
		           "\tstrength 10 20\n",
		           2);

		// The most dangerous input in the file, because strtod would happily return
		// 400 and leave "kg" behind.
		expectFail("a number with a unit stuck on the end",
		           "part p\n"
		           "\tsprite s\n"
		           "\tsize 1 1\n"
		           "\tmass 400kg\n",
		           4);

		expectFail("a value that is not a number at all",
		           "part p\n"
		           "\tsprite s\n"
		           "\tsize wide tall\n",
		           3);

		expectFail("a field with too many values",
		           "part p\n"
		           "\tmass 10 20\n",
		           2);
	}

	// ---------------------------------------------------------------------------
	// 5. Engines: thrust and its node are one fact, and half of it is a bug.
	// ---------------------------------------------------------------------------
	{
		expectFail("thrust with no engine node",
		           P_HEAD
		           "\tthrust 1000\n"
		           "\tisp 250 280\n"
		           P_HULL
		           "end\n",
		           8);

		expectFail("an engine node with no thrust",
		           P_HEAD
		           "\tnode bottom 0 -0.5\n"
		           "\tengine bottom\n"
		           P_HULL
		           "end\n",
		           8);

		expectFail("thrust with no isp",
		           P_HEAD
		           "\tthrust 1000\n"
		           "\tnode bottom 0 -0.5\n"
		           "\tengine bottom\n"
		           P_HULL
		           "end\n",
		           9);

		// The node has to exist ABOVE the engine line, and the error has to name the
		// engine's line — not the part's — or in a forty-part file the message points
		// at the wrong place.
		expectFail("an engine naming a node that does not exist",
		           P_HEAD
		           "\tengine bottom\n"
		           P_HULL
		           "end\n",
		           5);

		expectFail("an engine naming a node defined below it",
		           P_HEAD
		           "\tengine bottom\n"
		           "\tnode bottom 0 -0.5\n"
		           P_HULL
		           "end\n",
		           5);

		expectFail("two nodes with the same name",
		           P_HEAD
		           "\tnode top 0 0.5\n"
		           "\tnode top 0 -0.5\n"
		           P_HULL
		           "end\n",
		           6);
	}

	// ---------------------------------------------------------------------------
	// 6. Block structure.
	// ---------------------------------------------------------------------------
	{
		expectFail("a key outside any part block",
		           "mass 10\n",
		           1);

		expectFail("a part that is never closed",
		           P_HEAD P_HULL,
		           1);

		expectFail("a second part opened before the first closed",
		           P_HEAD P_HULL
		           "part q\n",
		           6);

		expectFail("two parts with the same id",
		           P_HEAD P_HULL "end\n"
		           P_HEAD P_HULL "end\n",
		           7);

		expectFail("an unknown key",
		           P_HEAD
		           "\tcolour red\n",
		           5);

		expectFail("end with an argument",
		           P_HEAD P_HULL
		           "end now\n",
		           6);

		expectFail("part with no id",
		           "part\n",
		           1);

		expectFail("an empty file",
		           "",
		           0);

		expectFail("a file of nothing but comments",
		           "# nothing here\n# or here\n",
		           0);
	}

	// ---------------------------------------------------------------------------
	// 6b. 5.2: `separate`, which is both the impulse and the decoupler flag.
	// ---------------------------------------------------------------------------
	{
		PartTable t;
		PartParseError e;

		CHECK_TRUE("a part with a separation impulse parses",
		           parseText(&t, P_HEAD "\tseparate 4000\n" P_HULL "end\n", &e));
		if (t.count == 1) {
			CHECK_NEAR_F("...and keeps the newton-seconds it was given",
			             t.part[0].sep_impulse, 4000.0f, 0.001f);
			CHECK_TRUE("...and is a decoupler because of them",
			           partIsDecoupler(&t.part[0]));
			CHECK_TRUE("...without becoming an engine", !partIsEngine(&t.part[0]));
			CHECK_TRUE("...or a tank", !partIsTank(&t.part[0]));
		}

		// The DEFAULT matters as much as the value: every part written before 5.2 has to
		// still be a part that does not separate, with no edit to the data file.
		CHECK_TRUE("a part with no separate line parses",
		           parseText(&t, P_HEAD P_HULL "end\n", &e));
		if (t.count == 1) {
			CHECK_NEAR_F("...and has no separation impulse",
			             t.part[0].sep_impulse, 0.0f, 0.0f);
			CHECK_TRUE("...so it is not a decoupler", !partIsDecoupler(&t.part[0]));
		}

		// A negative impulse would fire the two stages INTO each other, which Box2D
		// resolves as an explosion rather than as an error. P_HEAD is lines 1-4, so
		// `separate` is line 5, the hull is 6 and `end` — where validation runs — is 7.
		expectFail("a negative separation impulse",
		           P_HEAD "\tseparate -100\n" P_HULL "end\n", 7);
		expectFail("separate with no number",
		           P_HEAD "\tseparate\n" P_HULL "end\n", 5);
		expectFail("separate with two numbers",
		           P_HEAD "\tseparate 1 2\n" P_HULL "end\n", 5);
	}

	// ---------------------------------------------------------------------------
	// 6c. 5.5: `gimbal`, which is stated in DEGREES and stored in RADIANS, and
	// `rcs`, which is both the force per nozzle and the RCS-block flag.
	// ---------------------------------------------------------------------------
	{
		PartTable t;
		PartParseError e;

		// A gimbal needs thrust to mean anything, so the valid case has to carry an
		// engine with it: thrust, isp and an engine node, or partValidate rejects it
		// for a reason that has nothing to do with the gimbal.
		#define P_ENGINE "\tthrust 1000\n\tisp 200 250\n\tnode bottom 0 -0.5\n\tengine bottom\n"

		CHECK_TRUE("an engine with a gimbal range parses",
		           parseText(&t, P_HEAD P_ENGINE "\tgimbal 5\n" P_HULL "end\n", &e));
		if (t.count == 1) {
			// THE CONVERSION IS THE POINT. 5 degrees is 0.0872665 rad; a table that
			// still holds 5.0 here would gimbal an engine by 286 degrees the first
			// time a command reached it.
			CHECK_NEAR_F("...and it was converted from degrees to radians",
			             t.part[0].gimbal_range, 0.0872665f, 1e-5f);
			CHECK_TRUE("...so the part can gimbal", partCanGimbal(&t.part[0]));
		}

		// The default, as with every other field added after Phase 4: an engine
		// written before 5.5 is a FIXED engine and flies exactly as it did.
		CHECK_TRUE("an engine with no gimbal line parses",
		           parseText(&t, P_HEAD P_ENGINE P_HULL "end\n", &e));
		if (t.count == 1) {
			CHECK_NEAR_F("...and its gimbal range is zero",
			             t.part[0].gimbal_range, 0.0f, 0.0f);
			CHECK_TRUE("...so it cannot gimbal", !partCanGimbal(&t.part[0]));
		}

		// A gimbal on something with no thrust is the silent-failure case part.c
		// exists to refuse: it reads as though the craft can steer and does nothing
		// at all, in flight, only when the player needs it. P_HEAD is lines 1-4, so
		// `gimbal` is 5, the hull is 6, and `end` — where validation runs — is 7.
		expectFail("a gimbal on a part with no thrust",
		           P_HEAD "\tgimbal 5\n" P_HULL "end\n", 7);
		expectFail("a negative gimbal range",
		           P_HEAD P_ENGINE "\tgimbal -5\n" P_HULL "end\n", 11);
		expectFail("gimbal with no number",
		           P_HEAD "\tgimbal\n" P_HULL "end\n", 5);
		expectFail("gimbal with two numbers",
		           P_HEAD "\tgimbal 1 2\n" P_HULL "end\n", 5);

		CHECK_TRUE("a part with an rcs force parses",
		           parseText(&t, P_HEAD "\trcs 500\n" P_HULL "end\n", &e));
		if (t.count == 1) {
			CHECK_NEAR_F("...and keeps the newtons per nozzle it was given",
			             t.part[0].rcs_force, 500.0f, 0.001f);
			CHECK_TRUE("...and is an RCS block because of them",
			           partIsRcs(&t.part[0]));
			CHECK_TRUE("...without becoming an engine", !partIsEngine(&t.part[0]));
			CHECK_TRUE("...or a tank", !partIsTank(&t.part[0]));
			CHECK_TRUE("...or a decoupler", !partIsDecoupler(&t.part[0]));
		}

		CHECK_TRUE("a part with no rcs line parses",
		           parseText(&t, P_HEAD P_HULL "end\n", &e));
		if (t.count == 1) {
			CHECK_NEAR_F("...and has no rcs force", t.part[0].rcs_force, 0.0f, 0.0f);
			CHECK_TRUE("...so it is not an RCS block", !partIsRcs(&t.part[0]));
		}

		// Negative would make a thruster suck: it would fire the craft the opposite
		// way from the one sim/rcs.c solved for, which looks like an inverted stick
		// rather than like bad data.
		expectFail("a negative rcs force",
		           P_HEAD "\trcs -500\n" P_HULL "end\n", 7);
		expectFail("rcs with no number",
		           P_HEAD "\trcs\n" P_HULL "end\n", 5);
		expectFail("rcs with two numbers",
		           P_HEAD "\trcs 1 2\n" P_HULL "end\n", 5);

		#undef P_ENGINE
	}

	// ---------------------------------------------------------------------------
	// 7. The format's own limits — every one an error, never a truncation.
	// ---------------------------------------------------------------------------
	{
		PartTable t;
		PartParseError e;

		expectFail("an id longer than the format allows",
		           "part aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa\n",
		           1);

		// Nine nodes, one more than PART_NODE_MAX. P_HEAD is 4 lines, so the ninth
		// node is line 13.
		char many[1024];
		int w = snprintf(many, sizeof many, "%s", P_HEAD);
		for (int i = 0; i < 9; i++)
			w += snprintf(many + w, sizeof many - (size_t)w, "\tnode n%d 0 %d\n", i, i);
		snprintf(many + w, sizeof many - (size_t)w, "%send\n", P_HULL);

		CHECK_TRUE("rejected: more nodes than a part can have",
		           !parseText(&t, many, &e));
		CHECK_EQ_INT("rejected: more nodes than a part can have, on the ninth",
		             e.line, 13);
	}
}
