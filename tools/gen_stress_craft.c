// APSIS 7.6 — build the stress-test craft files on the HOST, through the editor's real
// placement path, and write them in the same format scene/craftstore.c reads.
//
// Nothing here invents an offset. Every part is placed by editorFindSnap + editorPlace —
// the two functions the stylus calls — so a craft this produces is a craft the player
// could have built, and the measurement is of a real editor state rather than of a file
// that happens to parse.
//
// Two files, because "150 parts" has two different worst cases in a canvas that does not
// zoom:
//   stress_stack.txt — 150 parts chained nose to tail, which is what a player dragging
//                      part after part actually ends up with. 300+ metres tall, so most of
//                      it is off-canvas and partDrawBuild's viewport reject (4.7) throws
//                      it away. This is the worst CPU case: every slot is still walked.
//   stress_dense.txt — 150 parts placed on the same few joins, so they occupy a handful of
//                      metres and every one of them is on screen at once. This is the worst
//                      GPU case, and it is reachable through the same placement path.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sim/craft.h"
#include "sim/craftfile.h"
#include "sim/part.h"
#include "sim/placement.h"

static PartTable g_table;
static Craft     g_craft;
static char      g_out[CRAFTFILE_MAX_BYTES];

static char *slurp(const char *path, size_t *len)
{
	FILE *f = fopen(path, "rb");
	if (!f) {
		fprintf(stderr, "cannot open %s\n", path);
		exit(1);
	}
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	char *buf = malloc((size_t)n + 1);
	fread(buf, 1, (size_t)n, f);
	buf[n] = '\0';
	fclose(f);
	*len = (size_t)n;
	return buf;
}

// Place one part with the ghost at `ghost`. Returns the new slot or -1.
static int place(const char *id, vec2 ghost)
{
	EditorSnap snap;
	if (!editorFindSnap(&g_craft, id, ghost, 0.0f, 4.0f, &snap))
		return -1;
	return editorPlace(&g_craft, id, &snap, 0.0f);
}

static void writeOut(const char *path)
{
	const int n = craftFileWrite(&g_craft, g_out, sizeof g_out);
	if (n < 0) {
		fprintf(stderr, "craftFileWrite refused the craft\n");
		exit(1);
	}
	FILE *f = fopen(path, "wb");
	if (!f) {
		fprintf(stderr, "cannot write %s\n", path);
		exit(1);
	}
	fwrite(g_out, 1, (size_t)n, f);
	fclose(f);

	vec2 lo, hi;
	craftBounds(&g_craft, &lo, &hi);
	printf("%-40s parts %3d  bytes %6d  bounds y %.2f..%.2f (%.2f m tall)  mass %.0f kg\n",
	       path, g_craft.count, n, (double)lo.y, (double)hi.y, (double)(hi.y - lo.y),
	       (double)craftWetMass(&g_craft));
}

int main(int argc, char **argv)
{
	if (argc < 4) {
		fprintf(stderr, "usage: gen_stress <parts.txt> <stack-out> <dense-out>\n");
		return 1;
	}

	size_t len = 0;
	char  *src = slurp(argv[1], &len);
	PartParseError perr;
	if (!partTableParse(&g_table, src, len, &perr)) {
		fprintf(stderr, "parts.txt line %d: %s\n", perr.line, perr.msg);
		return 1;
	}
	free(src);

	// ---- the tall stack -----------------------------------------------------------
	//
	// A repeating three-part unit — tank, decoupler, rcs block — so the craft exercises
	// every sprite in the atlas and every code path the stage list has (a decoupler every
	// three parts means 50 stages, which is well past the 7 rows the panel can show and is
	// deliberately so). An engine goes on the bottom, once, because that is where an engine
	// goes.
	craftInit(&g_craft, &g_table);
	if (craftSetRoot(&g_craft, "tank_small") < 0) {
		fprintf(stderr, "root refused\n");
		return 1;
	}
	{
		// Down from the root: the engine.
		if (place("engine_small", (vec2){ 0.0f, -2.75f }) < 0) {
			fprintf(stderr, "engine refused\n");
			return 1;
		}
		// Up from the top of the stack, one part at a time. The ghost is put a little
		// above the current top so the nearest node pair is always the top join.
		float top = 2.0f;   // the root tank's top node, craft space
		const char *cycle[3] = { "decoupler_small", "rcs_block", "tank_small" };
		const float half[3]  = { 0.25f, 0.25f, 2.0f };
		int i = 0;
		while (g_craft.count < 150) {
			const char *id = cycle[i % 3];
			const float h  = half[i % 3];
			const vec2 ghost = { 0.0f, top + h };
			if (place(id, ghost) < 0) {
				fprintf(stderr, "stack: %s refused at count %d\n", id, g_craft.count);
				return 1;
			}
			top += 2.0f * h;
			i++;
		}
	}
	writeOut(argv[2]);

	// ---- the dense cluster --------------------------------------------------------
	//
	// The same placement call, but the ghost never moves off the root's two joins, so every
	// part lands on one of them and the whole craft occupies the height of one tank plus one
	// part. editorFindSnap breaks ties towards the LOWER slot, so this is deterministic:
	// each new part goes on the same join as the last one.
	craftInit(&g_craft, &g_table);
	if (craftSetRoot(&g_craft, "tank_small") < 0) {
		fprintf(stderr, "root refused\n");
		return 1;
	}
	{
		int i = 0;
		while (g_craft.count < 150) {
			// Alternate the two joins of the root so the cluster is not one single point:
			// half the parts sit on the tank's top node and half on its bottom, which is
			// what a player repeatedly dropping parts onto the same tank would get.
			const vec2 ghost = (i % 2) ? (vec2){ 0.0f, 2.25f } : (vec2){ 0.0f, -2.25f };
			const char *id   = (i % 2) ? "rcs_block" : "decoupler_small";
			if (place(id, ghost) < 0) {
				fprintf(stderr, "dense: %s refused at count %d\n", id, g_craft.count);
				return 1;
			}
			i++;
		}
	}
	writeOut(argv[3]);

	return 0;
}
