// APSIS — Phase 4.2. The generated atlas manifest, cross-checked against the part table.
//
// WHY THIS FILE EXISTS
//
// data/parts.txt is read by two entirely separate parsers: source/sim/part.c, which is C
// and ships, and the small reader inside tools/gen_atlas.py, which is Python and only
// runs on this machine. The whole benefit of generating the atlas FROM the part file is
// that a sprite is guaranteed to be the size of the part it belongs to — and that
// guarantee is worth nothing unless something checks the two parsers actually agreed.
//
// So: parse the real data/parts.txt with the real C parser, then assert against the
// generated source/gen/atlas_uv.h that every part has a sprite, that the sprite is
// exactly `size * ATLAS_TEXELS_PER_METRE` texels, and that no two sprites overlap or
// stray outside the region atlas.c blits into.
//
// If someone edits parts.txt and forgets to re-run the generator, this goes red. That is
// the entire job: the failure it prevents is a rocket drawn at the wrong size, or drawn
// with half of another part's artwork on it, and neither of those looks like a data
// problem when you are staring at it on a handheld.
//
// It cannot check the PIXELS — those only exist on the 3DS, and the artwork was checked
// by looking at gfx/parts.png. What it checks is the geometry the pixels are placed
// with, which is where the silent errors are.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "gen/atlas_uv.h"
#include "sim/part.h"
#include "test.h"

// Mirrors of source/gfx/atlas.h. That header includes <citro3d.h> and cannot be compiled
// on the host, so the four constants it would supply are restated here and asserted
// against the generated manifest below. source/gfx/atlas.c static-asserts the same pairs
// the other way round on the device, so a change to the atlas layout cannot pass both.
#define HOST_ATLAS_W      1024
#define HOST_ATLAS_H      256
#define HOST_ATLAS_CELL   32
#define HOST_ATLAS_COLS   4
// P18 moved the star tile right by 256 so the parts region could take the reserve strip.
// This mirror has to move with it or the "parts region fits before the star tile" check
// below silently passes on a layout the device would static-assert against.
#define HOST_ATLAS_STAR_X 768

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

static int spriteIndex(const char *name)
{
	for (int i = 0; i < ATLAS_SPRITE_COUNT; i++)
		if (strcmp(atlas_sprites[i].name, name) == 0)
			return i;
	return -1;
}

void test_atlas_uv(void);

void test_atlas_uv(void)
{
	printf("\n-- generated part atlas manifest (4.2) --\n");

	// ---- the manifest agrees with the atlas it is placed in -------------------------
	CHECK_EQ_INT("manifest atlas width matches atlas.h", ATLAS_GEN_W, HOST_ATLAS_W);
	CHECK_EQ_INT("manifest atlas height matches atlas.h", ATLAS_GEN_H, HOST_ATLAS_H);
	CHECK_TRUE("the parts region starts past the generated cells",
	           ATLAS_PARTS_X >= HOST_ATLAS_COLS * HOST_ATLAS_CELL);
	CHECK_TRUE("the parts region ends before the star tile",
	           ATLAS_PARTS_X + ATLAS_PARTS_W <= HOST_ATLAS_STAR_X);
	CHECK_TRUE("the blob height is a whole number of PICA200 8-texel tiles",
	           ATLAS_PARTS_BLOB_H % 8 == 0);
	CHECK_TRUE("the blob fits inside the parts region",
	           ATLAS_PARTS_BLOB_H > 0 && ATLAS_PARTS_BLOB_H <= ATLAS_PARTS_H);
	CHECK_TRUE("the manifest has at least one sprite", ATLAS_SPRITE_COUNT > 0);

	// ---- the blob on disk is the size the manifest claims ---------------------------
	// atlasInit refuses to boot if bin2s reports a different size, so a stale blob is
	// caught on the device too. Catching it here is what stops it reaching the device.
	{
		size_t len = 0;
		char *blob = readWholeFile("data/parts_atlas.bin", &len);
		CHECK_TRUE("data/parts_atlas.bin exists", blob != NULL);
		if (blob) {
			CHECK_EQ_INT("data/parts_atlas.bin is exactly ATLAS_PARTS_BLOB_BYTES",
			             (long long)len, (long long)ATLAS_PARTS_BLOB_BYTES);
			free(blob);
		}
	}

	// ---- every sprite sits inside the region, and none of them overlap --------------
	{
		int sized = 0, in_x = 0, in_y = 0;
		for (int i = 0; i < ATLAS_SPRITE_COUNT; i++) {
			const AtlasSprite *s = &atlas_sprites[i];
			if (s->w > 0 && s->h > 0)
				sized++;
			if (s->x >= ATLAS_PARTS_X &&
			    s->x + s->w <= ATLAS_PARTS_X + ATLAS_PARTS_W)
				in_x++;
			// Deliberately against BLOB_H, not PARTS_H: only the blob's rows are
			// actually uploaded, so a sprite below them would sample the memset-zero
			// remainder of the atlas and draw as nothing.
			if (s->y >= ATLAS_PARTS_Y &&
			    s->y + s->h <= ATLAS_PARTS_Y + ATLAS_PARTS_BLOB_H)
				in_y++;
		}
		CHECK_EQ_INT("every sprite has a real size", sized, ATLAS_SPRITE_COUNT);
		CHECK_EQ_INT("every sprite is inside the parts region horizontally",
		             in_x, ATLAS_SPRITE_COUNT);
		CHECK_EQ_INT("every sprite is inside the rows the blob carries",
		             in_y, ATLAS_SPRITE_COUNT);
	}
	{
		int overlaps = 0, touching = 0;
		for (int i = 0; i < ATLAS_SPRITE_COUNT; i++) {
			for (int j = i + 1; j < ATLAS_SPRITE_COUNT; j++) {
				const AtlasSprite *a = &atlas_sprites[i];
				const AtlasSprite *b = &atlas_sprites[j];
				const int sepX = (a->x + a->w <= b->x) || (b->x + b->w <= a->x);
				const int sepY = (a->y + a->h <= b->y) || (b->y + b->h <= a->y);
				if (!sepX && !sepY)
					overlaps++;
				// The generator leaves a 1-texel gap so a magnified bilinear tap at
				// a sprite's edge cannot reach its neighbour. Adjacency with no gap
				// is not an overlap, but it is the bug that LOOKS like one on screen.
				else if (!sepY && (a->x + a->w == b->x || b->x + b->w == a->x))
					touching++;
			}
		}
		CHECK_EQ_INT("no two sprites overlap", overlaps, 0);
		CHECK_EQ_INT("no two sprites are edge-to-edge with no gap", touching, 0);
	}

	// ---- and now the point: the C parser and the Python one agree -------------------
	{
		size_t len = 0;
		char *text = readWholeFile("data/parts.txt", &len);
		CHECK_TRUE("data/parts.txt is readable from the test", text != NULL);
		if (!text)
			return;

		static PartTable table;
		PartParseError err;
		const bool ok = partTableParse(&table, text, len, &err);
		if (!ok)
			printf("      parse error, line %d: %s\n", err.line, err.msg);
		CHECK_TRUE("the shipping part file still parses", ok);
		free(text);
		if (!ok)
			return;

		int matched = 0, exact_w = 0, exact_h = 0, round_trip = 0;
		for (int i = 0; i < table.count; i++) {
			const Part *p = &table.part[i];
			const int   s = spriteIndex(p->sprite);

			if (s < 0) {
				printf("      part '%s' names sprite '%s', which the manifest does "
				       "not have — re-run tools/gen_atlas.py\n",
				       p->id, p->sprite);
				continue;
			}
			matched++;

			// The load-bearing assertion. A sprite that is not exactly the part's
			// size in texels means the artwork and the collision hull are describing
			// different objects, which shows up in flight as a rocket that visibly
			// does not touch what it collides with.
			const int want_w = (int)(p->width  * (float)ATLAS_TEXELS_PER_METRE + 0.5f);
			const int want_h = (int)(p->height * (float)ATLAS_TEXELS_PER_METRE + 0.5f);
			if (atlas_sprites[s].w != want_w || atlas_sprites[s].h != want_h)
				printf("      part '%s' is %.3f x %.3f m -> %d x %d texels, but the "
				       "manifest has %d x %d\n", p->id, (double)p->width,
				       (double)p->height, want_w, want_h,
				       atlas_sprites[s].w, atlas_sprites[s].h);
			if (atlas_sprites[s].w == want_w)
				exact_w++;
			if (atlas_sprites[s].h == want_h)
				exact_h++;

			// And the size the renderer will actually draw the quad at: the
			// manifest's texels converted back to metres. Whole texels in, exact
			// metres out — if this drifts, the generator rounded something it was
			// supposed to reject.
			const float back_w =
				(float)atlas_sprites[s].w / (float)ATLAS_TEXELS_PER_METRE;
			const float back_h =
				(float)atlas_sprites[s].h / (float)ATLAS_TEXELS_PER_METRE;
			if (back_w == p->width && back_h == p->height)
				round_trip++;
		}

		CHECK_EQ_INT("every part's sprite exists in the manifest", matched, table.count);
		CHECK_EQ_INT("every sprite is the part's width at 8 texels per metre",
		             exact_w, table.count);
		CHECK_EQ_INT("every sprite is the part's height at 8 texels per metre",
		             exact_h, table.count);
		CHECK_EQ_INT("every sprite converts back to the part's exact size in metres",
		             round_trip, table.count);

		// The other direction: an orphan sprite means a part was deleted from
		// parts.txt and the atlas is still carrying its artwork, wasting texels.
		CHECK_EQ_INT("the manifest has exactly as many sprites as there are parts",
		             ATLAS_SPRITE_COUNT, table.count);
	}
}
