// APSIS — terrain arc chunking and cache (Phase 3.2, constraint C4).
//
// terrainHeight() is cheap but not free, and a terrain strip wants hundreds of samples.
// Evaluating them every frame would mean paying for ground that has not moved since the
// last frame — which is most of it, every frame, forever. So the planet is cut into
// angular chunks, each chunk is generated once, and the cache hands the same heights
// back until the chunk falls off the edge of the screen and is evicted.
//
// This is constraint C4: only the visible arc exists. The other 359 degrees are not
// generated, not stored, and not drawn.
//
// LEVELS
// ------
// A chunk is identified by (level, index). Level 0 chunks are the finest; each step up
// doubles the angular span and halves the number of chunks around the planet, so level
// L has `base_chunks >> L` chunks. `base_chunks` must be a power of two, which is what
// makes the levels nest exactly: one level-L chunk covers precisely the arc of 2^L
// level-0 chunks, with no boundary that exists at one level and not another.
//
// Every level stores the same number of samples, so a coarse chunk is a coarse chunk —
// this is the mechanism the angular LOD in 3.3 will drive. **3.2 itself only ever asks
// for level 0.** The level is in the key from the start because retro-fitting it would
// mean rewriting the cache, not because anything selects it yet.
//
// SAMPLE COUNT AND THE SHARED EDGE
// --------------------------------
// A chunk stores TCHUNK_SAMPLES heights spanning its arc INCLUSIVELY: the first sample
// sits exactly on the chunk's start angle and the last exactly on its end angle. That
// duplicates one sample with each neighbour, which is the point — a strip built from a
// chunk closes against the next chunk exactly, with no need to peek at the neighbour and
// no hairline gap at every chunk boundary.
//
// EVICTION
// --------
// Linear scan of the slots for a match, then evict the least-recently-used. A hash into
// a direct-mapped slot would be O(1) instead of O(slots), but two chunks that collide in
// a direct-mapped table thrash forever and the symptom — terrain regenerating every
// frame at one particular camera angle — is miserable to find. The scan is 32 integer
// compares per lookup and a handful of lookups per frame; it does not show up.

#pragma once

#include <stdbool.h>

#include "sim/terrain.h"

// 64 intervals + the shared closing sample. 64 keeps a chunk's vertex count a power of
// two, which matters when the strip builder in 3.3 starts decimating by 2.
#define TCHUNK_SAMPLES 65
#define TCHUNK_SLOTS   32
#define TCHUNK_LEVELS  16

typedef struct {
	int      level;
	int      index;
	double   angle0;                    // inclusive
	double   angle1;                    // inclusive — heights[TCHUNK_SAMPLES-1] is here
	float    heights[TCHUNK_SAMPLES];   // metres above the terrain's reference radius
	unsigned used;                      // access counter at last hit, for LRU
	bool     valid;
} TerrainChunk;

typedef struct {
	const Terrain *terrain;
	int            base_chunks;   // chunks around the planet at level 0; power of two
	int            max_level;     // highest level with at least one chunk

	TerrainChunk   slots[TCHUNK_SLOTS];
	unsigned       frame;

	// LRU is keyed on an ACCESS counter, not on the frame number. Stamping slots with
	// the frame was the first attempt and it is subtly broken: every chunk touched
	// within one frame gets an identical stamp, so a frame that misses on several
	// chunks in a row finds them all tied for least-recently-used and evicts the SAME
	// slot every time. Each miss then throws away the chunk the previous miss just
	// generated, and the arc comes back with several pointers to one slot.
	//
	// Caught by tests/test_terrain_chunk.c section 4 asking for a seam-crossing arc and
	// getting chunk 4095 where 4094 should have been. It only bit when the frame
	// counter never advanced, which is exactly the case a caller who forgets
	// terrainCacheBeginFrame() would hit — so the fix is to stop depending on them
	// calling it, not to document that they must.
	unsigned       clock;

	// Instrumentation. "Never regenerated per frame" is a claim, and a claim needs a
	// number behind it — these feed the bottom-screen readout and the CSV.
	unsigned gen_total;
	unsigned gen_frame;    // generated this frame
	unsigned hit_frame;    // served from cache this frame
	unsigned evictions;
} TerrainCache;

// `base_chunks` is rounded DOWN to a power of two if it is not one already, because a
// non-power-of-two would make the levels stop nesting and produce boundary cracks that
// only appear at certain zooms.
void terrainCacheInit(TerrainCache *c, const Terrain *t, int base_chunks);

// Resets the per-frame counters and advances the LRU clock. Call once per frame before
// any lookup, or the LRU cannot tell this frame's chunks from last frame's.
void terrainCacheBeginFrame(TerrainCache *c);

int    terrainChunksAtLevel(const TerrainCache *c, int level);
double terrainChunkSpan(const TerrainCache *c, int level);

// Fetches one chunk, generating it only if it is not already resident. Never returns
// NULL for a valid (level, index).
const TerrainChunk *terrainCacheGet(TerrainCache *c, int level, int index);

// The query the renderer actually makes: every chunk covering the angular arc
// [a0, a1] at `level`. `a1` may run past 2*PI to express an arc that crosses the seam.
// Returns how many chunks were written to `out`, capped at `max_out`.
//
// Writing fewer than the arc needs is a visible hole in the ground, so the shortfall is
// counted in `truncated` rather than silently dropped — a cap that is being hit is a
// tuning bug, and one that is hit silently is a tuning bug nobody finds.
int terrainCacheArc(TerrainCache *c, int level, double a0, double a1,
                    const TerrainChunk **out, int max_out, int *truncated);
