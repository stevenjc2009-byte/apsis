// APSIS host tests — terrain arc chunking and cache (Phase 3.2, constraint C4).
//
// PLAN.md 3.2 states the verification directly: *"flying at max surface speed shows no
// generation spike in the CSV."* That is the test this file is built around, and it is
// run here on the host rather than waiting for hardware, because what it is really
// asserting is an algorithmic property — how many chunks a moving camera touches — and
// that number is the same on any machine.
//
// The supporting tests exist to make the flight test mean something. A cache that
// returned a stale chunk for every request would also show "no generation spike".

#include <stdio.h>

#include "test.h"

#include "sim/terrain_chunk.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define TWO_PI 6.28318530717958647693

// Earth at the 1:20 system scale, with surface gravity kept at 9.81 m/s^2:
//   mu = g * R^2 = 9.81 * 318550^2 = 9.956e11
//   v_surface_orbit = sqrt(mu / R) = 1768 m/s
// That is the fastest anything can move along this planet's surface without leaving it,
// which makes it the right number for a worst-case panning test.
#define PLANET_R   318550.0
#define SURFACE_V  1768.0
#define SEED       0x5f3759dfU

#define BASE_CHUNKS 4096

void test_terrain_chunk(void);

void test_terrain_chunk(void)
{
	printf("\n-- 3.2 terrain arc chunking + cache --\n");

	Terrain t;
	terrainInit(&t, PLANET_R, SEED);

	TerrainCache cache;
	terrainCacheInit(&cache, &t, BASE_CHUNKS);

	// ---------------------------------------------------------------------------
	// 1. Geometry of the chunk grid.
	// ---------------------------------------------------------------------------
	{
		CHECK_EQ_INT("level 0 has the requested chunk count",
		             terrainChunksAtLevel(&cache, 0), BASE_CHUNKS);
		CHECK_EQ_INT("each level up halves the chunk count",
		             terrainChunksAtLevel(&cache, 3), BASE_CHUNKS >> 3);

		CHECK_NEAR_D("level 0 chunk span is 2*PI / count",
		             terrainChunkSpan(&cache, 0), TWO_PI / (double)BASE_CHUNKS, 1e-15);

		TEST_LOG("      (level 0: %d chunks, %.6f rad = %.1f m of ground, %d samples "
		         "= %.1f m apart)\n",
		         BASE_CHUNKS, terrainChunkSpan(&cache, 0),
		         terrainChunkSpan(&cache, 0) * PLANET_R, TCHUNK_SAMPLES,
		         terrainChunkSpan(&cache, 0) * PLANET_R / (double)(TCHUNK_SAMPLES - 1));

		// A non-power-of-two request must be rounded down, or the levels stop nesting.
		TerrainCache odd;
		terrainCacheInit(&odd, &t, 3000);
		CHECK_EQ_INT("a non-power-of-two chunk count is rounded down",
		             terrainChunksAtLevel(&odd, 0), 2048);
	}

	// ---------------------------------------------------------------------------
	// 2. Levels nest exactly — a coarse chunk starts where a fine one does.
	// ---------------------------------------------------------------------------
	{
		const int L = 4;
		const int coarse_index = 37;
		const TerrainChunk *coarse = terrainCacheGet(&cache, L, coarse_index);
		const TerrainChunk *fine   = terrainCacheGet(&cache, 0, coarse_index << L);

		CHECK_TRUE("a level-4 chunk begins exactly where its first level-0 chunk does",
		           coarse->angle0 == fine->angle0);
		CHECK_NEAR_D("a level-4 chunk spans exactly 16 level-0 chunks",
		             coarse->angle1 - coarse->angle0,
		             (fine->angle1 - fine->angle0) * 16.0, 1e-15);
	}

	// ---------------------------------------------------------------------------
	// 3. The shared edge. This is the one that stops hairline cracks.
	// ---------------------------------------------------------------------------
	{
		int mismatches = 0;
		for (int i = 0; i < 64; i++) {
			// Fetched one at a time so neither is a stale pointer into an evicted slot
			// — 64 distinct chunks would not fit in TCHUNK_SLOTS at once.
			const TerrainChunk *a = terrainCacheGet(&cache, 0, i);
			const float a_last = a->heights[TCHUNK_SAMPLES - 1];
			const double a_end = a->angle1;

			const TerrainChunk *b = terrainCacheGet(&cache, 0, i + 1);
			if (b->angle0 != a_end || b->heights[0] != a_last)
				mismatches++;
		}
		// Bit-exact, not near: generate() takes the closing sample from angle1 directly
		// rather than from angle0 + step*64, so both chunks evaluate the same double.
		CHECK_EQ_INT("neighbouring chunks share their boundary sample exactly",
		             mismatches, 0);

		// And across the 2*PI seam, where the last chunk's angle1 is 2*PI and the first
		// chunk's angle0 is 0 — two different numbers for the same physical point.
		const TerrainChunk *last  = terrainCacheGet(&cache, 0, BASE_CHUNKS - 1);
		const float last_h = last->heights[TCHUNK_SAMPLES - 1];
		const TerrainChunk *first = terrainCacheGet(&cache, 0, 0);
		CHECK_NEAR_F("the chunk ring closes across the 2*PI seam",
		             last_h, first->heights[0], 1e-3f);
	}

	// ---------------------------------------------------------------------------
	// 4. The arc query.
	// ---------------------------------------------------------------------------
	{
		const TerrainChunk *out[64];
		int truncated = 0;
		const double span = terrainChunkSpan(&cache, 0);

		int n = terrainCacheArc(&cache, 0, span * 10.0, span * 13.5, out, 64, &truncated);
		CHECK_EQ_INT("an arc spanning 3.5 chunks returns 4", n, 4);
		CHECK_EQ_INT("nothing was truncated", truncated, 0);
		CHECK_EQ_INT("the arc starts at the right chunk", out[0]->index, 10);
		CHECK_EQ_INT("the arc ends at the right chunk", out[3]->index, 13);

		// Crossing the seam: an arc expressed past 2*PI must wrap round to chunk 0.
		n = terrainCacheArc(&cache, 0, TWO_PI - span * 1.5, TWO_PI + span * 1.5,
		                    out, 64, &truncated);
		CHECK_EQ_INT("a seam-crossing arc returns 4 chunks", n, 4);
		CHECK_EQ_INT("it wraps from the last chunk", out[0]->index, BASE_CHUNKS - 2);
		CHECK_EQ_INT("round to the first", out[3]->index, 1);

		// Truncation is reported, not swallowed. A cap being hit is a hole in the
		// ground; a cap being hit silently is a hole nobody finds.
		n = terrainCacheArc(&cache, 0, 0.0, span * 20.0, out, 5, &truncated);
		CHECK_EQ_INT("an over-long arc writes exactly max_out", n, 5);
		CHECK_EQ_INT("and reports how many it could not write", truncated, 16);
	}

	// ---------------------------------------------------------------------------
	// 5. THE PLAN'S TEST — flight at max surface speed.
	// ---------------------------------------------------------------------------
	{
		// Camera sees ~1.3 km of ground, which is a little over three level-0 chunks at
		// the closest zoom the game offers.
		const double view_arc = 0.004;
		const double d_theta  = (SURFACE_V / PLANET_R) / 60.0;   // radians per frame
		const int    frames   = 3600;                            // 60 seconds

		// A fresh cache, so the cold-start fill is inside the measurement rather than
		// hidden by the tests above.
		TerrainCache fly;
		terrainCacheInit(&fly, &t, BASE_CHUNKS);

		const TerrainChunk *out[64];
		double theta = 1.0;

		// worst_* covers frame 0 too, because the cold-start cost is worth printing.
		// warm_worst deliberately excludes it: frame 0 legitimately generates the whole
		// visible arc, and rolling it into the "no spike" assertion made that assertion
		// self-contradictory — it failed on a working cache, reporting "worst frame: 4
		// generations, on frame 0", which is the correct behaviour.
		unsigned worst_gen = 0, warm_worst = 0;
		int worst_frame = -1, warm_worst_frame = -1;
		unsigned total_gen = 0, total_hit = 0;
		int fewest_chunks = 1 << 30;
		int any_truncation = 0;

		for (int f = 0; f < frames; f++) {
			terrainCacheBeginFrame(&fly);

			int truncated = 0;
			const int n = terrainCacheArc(&fly, 0, theta - view_arc * 0.5,
			                              theta + view_arc * 0.5, out, 64, &truncated);
			// Accumulated and asserted once after the loop. Asserting inside would add
			// 3600 PASS lines to the output and bury everything else.
			if (n < fewest_chunks) fewest_chunks = n;
			any_truncation += truncated;

			if (fly.gen_frame > worst_gen) {
				worst_gen   = fly.gen_frame;
				worst_frame = f;
			}
			if (f > 0 && fly.gen_frame > warm_worst) {
				warm_worst       = fly.gen_frame;
				warm_worst_frame = f;
			}

			total_gen += fly.gen_frame;
			total_hit += fly.hit_frame;

			theta += d_theta;
		}

		const double crossed = (d_theta * (double)frames) / terrainChunkSpan(&fly, 0);

		CHECK_TRUE("every frame of the flight got terrain to draw", fewest_chunks >= 3);
		CHECK_EQ_INT("the arc never overflowed its buffer", any_truncation, 0);

		// The cold-start frame legitimately generates the whole visible arc — 4 chunks.
		// After that, a chunk boundary is crossed every 16.6 frames, so one generation
		// on those frames and none on the rest.
		CHECK_TRUE("no frame after the cold start generates more than one chunk",
		           warm_worst <= 1);
		CHECK_TRUE("the cache serves overwhelmingly more than it generates",
		           total_hit > total_gen * 20);

		// The control that would catch a cache serving stale data: the number of
		// generations has to track the ground actually flown over. Too few means chunks
		// are being reused when the camera has moved past them.
		CHECK_NEAR_D("generations track the ground actually crossed",
		             (double)total_gen, crossed, crossed * 0.1 + 5.0);

		TEST_LOG("      (%d frames at %.0f m/s: %u generated, %u served from cache, "
		         "%.1f chunks of ground crossed)\n",
		         frames, SURFACE_V, total_gen, total_hit, crossed);
		TEST_LOG("      (cold frame %d generated %u; worst warm frame %d generated %u; "
		         "mean %.3f/frame)\n",
		         worst_frame, worst_gen, warm_worst_frame, warm_worst,
		         (double)total_gen / (double)frames);
		TEST_LOG("      (evictions %u, of %d slots)\n", fly.evictions, TCHUNK_SLOTS);
	}

	// ---------------------------------------------------------------------------
	// 6. A stationary camera must generate NOTHING at all.
	// ---------------------------------------------------------------------------
	{
		TerrainCache still;
		terrainCacheInit(&still, &t, BASE_CHUNKS);

		const TerrainChunk *out[64];
		int truncated = 0;

		terrainCacheBeginFrame(&still);
		terrainCacheArc(&still, 0, 2.0, 2.004, out, 64, &truncated);
		const unsigned first_frame_gen = still.gen_frame;

		unsigned after = 0;
		for (int f = 0; f < 600; f++) {
			terrainCacheBeginFrame(&still);
			terrainCacheArc(&still, 0, 2.0, 2.004, out, 64, &truncated);
			after += still.gen_frame;
		}

		CHECK_TRUE("the first frame did generate the visible arc", first_frame_gen > 0);
		CHECK_EQ_INT("600 stationary frames generate nothing at all", (int)after, 0);
		TEST_LOG("      (cold frame generated %u chunks; 600 frames after it, %u)\n",
		         first_frame_gen, after);
	}

	// ---------------------------------------------------------------------------
	// 7. Eviction is LRU, and the cache is finite by design.
	// ---------------------------------------------------------------------------
	{
		TerrainCache ev;
		terrainCacheInit(&ev, &t, BASE_CHUNKS);

		// Fill every slot, touching chunk 0 last so it is the most recently used.
		terrainCacheBeginFrame(&ev);
		for (int i = TCHUNK_SLOTS - 1; i >= 0; i--)
			terrainCacheGet(&ev, 0, i);
		CHECK_EQ_INT("filling the cache generates exactly one chunk per slot",
		             (int)ev.gen_frame, TCHUNK_SLOTS);
		CHECK_EQ_INT("and evicts nothing", (int)ev.evictions, 0);

		// One more distinct chunk must evict the least recently used, which is the
		// highest index — it was requested first.
		terrainCacheBeginFrame(&ev);
		terrainCacheGet(&ev, 0, TCHUNK_SLOTS);
		CHECK_EQ_INT("one chunk too many evicts exactly one", (int)ev.evictions, 1);

		terrainCacheBeginFrame(&ev);
		terrainCacheGet(&ev, 0, 0);
		CHECK_EQ_INT("the most recently used chunk survived", (int)ev.gen_frame, 0);

		terrainCacheBeginFrame(&ev);
		terrainCacheGet(&ev, 0, TCHUNK_SLOTS - 1);
		CHECK_EQ_INT("the least recently used chunk was the one thrown out",
		             (int)ev.gen_frame, 1);
	}
}
