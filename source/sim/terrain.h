// APSIS — radial heightmap (Phase 3.1).
//
// A planet's surface in APSIS is one function: height(angle). There is no mesh, no
// stored terrain, no world file. Given an angle around the planet's centre you get a
// height in metres above the reference radius, and that is the entire world.
//
// This is Spaceflight Simulator's own approach and it is the reason a planet costs
// nothing to have. A 3DS cannot hold a heightfield for a 2000 km circumference at any
// useful resolution, but it can evaluate a handful of noise terms per vertex — and it
// only ever needs the vertices for the arc that is actually on screen (constraint C4,
// implemented in 3.2).
//
// THE THREE TERMS, stacked in this order:
//
//   1. PLAINS MASK — one very low-frequency Perlin band, smoothstepped into plateaus.
//      It does not add height; it decides HOW ROUGH the next term is allowed to be.
//      This is what gives a planet flat maria you can land on next to broken
//      highlands you cannot, instead of uniform noise everywhere.
//   2. fBm — stacked octaves of periodic 1D Perlin noise, amplitude scaled by the
//      plains mask. This is the general shape of the ground.
//   3. CRATERS — a fixed, seed-derived set of analytic bowls with raised rims, added
//      on top. Craters are placed, not noised, because a crater has structure that
//      noise cannot produce: a flat-ish floor, a rim that stands ABOVE the surrounding
//      datum, and a hard outer edge.
//
// PERIODICITY IS NOT OPTIONAL. The domain is a circle, so height(0) and height(2*PI)
// are the same physical point. Every octave therefore uses an INTEGER lattice
// frequency and wraps its lattice index modulo that frequency, which makes the seam
// exact rather than nearly-exact. A "nearly" here would show up as a permanent cliff
// at one fixed longitude — the kind of bug that is obvious in a screenshot and
// invisible in code review.
//
// PRECISION. The angle comes in as a double because it is a world quantity, but the
// height goes out as a float. Heights are single-digit kilometres against a radius of
// hundreds of kilometres, so the two do not belong in the same type: the caller adds
// the float height to the double radius (terrainRadiusAt does exactly that) and the
// subtraction never happens. See sim/wvec2.h for the same split at the vector level.
//
// RESOLUTION. The finest feature this can express is one lattice cell of the top
// octave: circumference / (noise_freq << (noise_octaves - 1)) metres. terrainInit's
// defaults put that at a few kilometres on a 300 km planet. That is a silhouette
// generator, not a landing-site generator, and the number is worth knowing before
// anyone expects boulders out of it.

#pragma once

#define TERRAIN_MAX_CRATERS 64

// One analytic crater. Angles and widths are in radians so a crater is the same
// object whatever the planet's radius; only `depth` is metric.
typedef struct {
	float angle;   // centre, [0, 2*PI)
	float width;   // angular scale — the bowl crosses datum at |angle - centre| = width
	float depth;   // metres from datum down to the floor, positive
} TerrainCrater;

typedef struct {
	double   radius;         // reference ("sea level") radius, metres
	unsigned seed;

	// --- fBm ---
	float    noise_amp;      // metres; peak amplitude where the plains mask is 1.0
	int      noise_freq;     // lattice cells around the planet in the lowest octave
	int      noise_octaves;
	float    noise_persist;  // amplitude multiplier per octave

	// --- plains mask ---
	int      plains_freq;    // lattice cells around the planet; must be low
	float    plains_floor;   // roughness multiplier in the flattest regions, 0..1

	// --- craters ---
	int           crater_count;
	TerrainCrater craters[TERRAIN_MAX_CRATERS];

	// --- derived at init, not configuration ---
	float    noise_norm;     // 1 / sum of octave amplitudes, so fBm stays inside amp
	float    max_depth;      // deepest single crater, for the height envelope
} Terrain;

// Builds a planet. Everything is derived from `seed`, so the same seed gives the same
// planet on the 3DS and on the host — which is what makes this testable at all.
void terrainInit(Terrain *t, double radius, unsigned seed);

// Height above the reference radius, metres. Any angle: negative, or past 2*PI.
float terrainHeight(const Terrain *t, double angle);

// The same thing as an absolute radius. This is the ONLY place the float height and
// the double radius are allowed to meet.
double terrainRadiusAt(const Terrain *t, double angle);

// The envelope every sample is guaranteed to sit inside. Horizon culling (3.3) needs
// a bounding radius for the whole planet and cannot afford to sample for it.
//
// These are conservative on purpose. terrainMaxHeight assumes the worst case that the
// fBm peak, the mask and a crater rim all line up; terrainMinHeight additionally
// allows TWO craters to overlap, since stratified placement makes three impossible.
// tests/test_terrain.c sweeps 200,000 samples against both, so if the assumption is
// ever wrong it fails loudly rather than clipping terrain out of view.
float terrainMaxHeight(const Terrain *t);
float terrainMinHeight(const Terrain *t);
