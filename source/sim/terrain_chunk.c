#include "sim/terrain_chunk.h"

#include <math.h>
#include <stddef.h>

#define TWO_PI 6.28318530717958647693

static inline int wrapIndex(int i, int n)
{
	i %= n;
	return (i < 0) ? i + n : i;
}

void terrainCacheInit(TerrainCache *c, const Terrain *t, int base_chunks)
{
	// Round down to a power of two. See the header: non-nesting levels crack.
	int p = 1;
	while ((p << 1) > 0 && (p << 1) <= base_chunks)
		p <<= 1;
	if (p < 1)
		p = 1;

	c->terrain     = t;
	c->base_chunks = p;

	c->max_level = 0;
	while (c->max_level + 1 < TCHUNK_LEVELS && (p >> (c->max_level + 1)) >= 1)
		c->max_level++;

	for (int i = 0; i < TCHUNK_SLOTS; i++) {
		c->slots[i].valid = false;
		c->slots[i].used  = 0;
		c->slots[i].level = -1;
		c->slots[i].index = -1;
	}

	c->frame     = 0;
	c->clock     = 0;
	c->gen_total = 0;
	c->gen_frame = 0;
	c->hit_frame = 0;
	c->evictions = 0;
}

// Only the per-frame statistics live here. Eviction deliberately does NOT depend on
// this being called — see the `clock` comment in the header.
void terrainCacheBeginFrame(TerrainCache *c)
{
	c->frame++;
	c->gen_frame = 0;
	c->hit_frame = 0;
}

int terrainChunksAtLevel(const TerrainCache *c, int level)
{
	if (level < 0) level = 0;
	if (level > c->max_level) level = c->max_level;
	return c->base_chunks >> level;
}

double terrainChunkSpan(const TerrainCache *c, int level)
{
	return TWO_PI / (double)terrainChunksAtLevel(c, level);
}

// Generates a chunk into a slot. This is the only place terrainHeight() is called from
// the render path, which is what makes "no generation spike" a checkable claim rather
// than a hope.
static void generate(TerrainCache *c, TerrainChunk *s, int level, int index)
{
	const int    n    = terrainChunksAtLevel(c, level);
	const double span = TWO_PI / (double)n;

	s->level  = level;
	s->index  = index;
	s->angle0 = span * (double)index;
	s->angle1 = span * (double)(index + 1);

	// The step uses SAMPLES-1 intervals so the last sample lands on angle1 and is shared
	// with the next chunk's first sample. Dividing by SAMPLES instead would leave one
	// interval of ground unsampled at every boundary — a hairline crack that only shows
	// up when the camera is close.
	//
	// The last sample is taken from angle1 DIRECTLY rather than from angle0 + step*64.
	// The two are equal in real arithmetic but not in floating point, and the whole
	// point of the shared edge is that the two chunks evaluate the SAME double. One ULP
	// of angle is about 1e-11 m of ground here, which would never be visible — but a
	// property that is exact can be tested exactly, and one that is nearly exact can
	// only be tested against a tolerance somebody has to keep justifying.
	const double step = span / (double)(TCHUNK_SAMPLES - 1);
	for (int i = 0; i < TCHUNK_SAMPLES - 1; i++)
		s->heights[i] = terrainHeight(c->terrain, s->angle0 + step * (double)i);
	s->heights[TCHUNK_SAMPLES - 1] = terrainHeight(c->terrain, s->angle1);

	s->valid = true;
	s->used  = ++c->clock;

	c->gen_total++;
	c->gen_frame++;
}

const TerrainChunk *terrainCacheGet(TerrainCache *c, int level, int index)
{
	if (level < 0) level = 0;
	if (level > c->max_level) level = c->max_level;
	index = wrapIndex(index, terrainChunksAtLevel(c, level));

	TerrainChunk *lru   = &c->slots[0];
	TerrainChunk *empty = NULL;

	for (int i = 0; i < TCHUNK_SLOTS; i++) {
		TerrainChunk *s = &c->slots[i];

		if (s->valid && s->level == level && s->index == index) {
			s->used = ++c->clock;
			c->hit_frame++;
			return s;
		}

		if (!s->valid) {
			if (!empty)
				empty = s;
		} else if (s->used < lru->used || !lru->valid) {
			lru = s;
		}
	}

	TerrainChunk *victim = empty ? empty : lru;
	if (victim->valid)
		c->evictions++;

	generate(c, victim, level, index);
	return victim;
}

int terrainCacheArc(TerrainCache *c, int level, double a0, double a1,
                    const TerrainChunk **out, int max_out, int *truncated)
{
	if (truncated)
		*truncated = 0;

	if (level < 0) level = 0;
	if (level > c->max_level) level = c->max_level;

	const int    n    = terrainChunksAtLevel(c, level);
	const double span = TWO_PI / (double)n;

	if (a1 < a0) {
		const double t = a0;
		a0 = a1;
		a1 = t;
	}

	// An arc wider than the whole planet asks for the same chunk more than once, which
	// is wasted work rather than a bug — clamp it to exactly one revolution.
	if (a1 - a0 > TWO_PI)
		a1 = a0 + TWO_PI;

	const int i0 = (int)floor(a0 / span);
	const int i1 = (int)floor(a1 / span);

	int written = 0;
	for (int i = i0; i <= i1; i++) {
		if (written >= max_out) {
			if (truncated)
				(*truncated)++;
			continue;
		}
		out[written++] = terrainCacheGet(c, level, wrapIndex(i, n));
	}

	return written;
}
