#include "sim/terrain.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define TWO_PI      6.28318530717958647693
#define INV_TWO_PI  0.15915494309189533577

// ---------------------------------------------------------------------------------
// Hashing
// ---------------------------------------------------------------------------------

// The "lowbias32" finalizer. Three shifts and two multiplies, no table, no state —
// which matters because the ARM11 has a 32-bit multiplier and no cache to spare for a
// permutation table. Quality is what a noise function needs: adjacent integers must
// produce completely unrelated outputs, or the terrain shows a visible drift.
static inline unsigned hashu(unsigned x)
{
	x ^= x >> 16;
	x *= 0x7feb352dU;
	x ^= x >> 15;
	x *= 0x846ca68bU;
	x ^= x >> 16;
	return x;
}

static inline unsigned hash2(unsigned seed, int i)
{
	return hashu((unsigned)i * 0x9e3779b9U + hashu(seed));
}

// 24 bits into a float's 24-bit mantissa, so every value is exact and the mapping is
// uniform. Taking the LOW bits instead would be wrong — the low bits of a multiply
// carry less avalanche than the high ones.
static inline float hashUnit(unsigned h)
{
	return (float)(h >> 8) * (1.0f / 16777216.0f);
}

// Gradient for 1D Perlin: a slope in [-1, 1].
static inline float hashGradient(unsigned seed, int i)
{
	return hashUnit(hash2(seed, i)) * 2.0f - 1.0f;
}

// ---------------------------------------------------------------------------------
// Periodic 1D Perlin
// ---------------------------------------------------------------------------------

// Quintic 6t^5 - 15t^4 + 10t^3. Its first AND second derivatives vanish at both ends,
// so octaves meet without a visible crease in the slope. The cheaper cubic
// (3t^2 - 2t^3) is only C1 and leaves a faint ridge at every lattice line — which on a
// silhouette viewed edge-on is exactly where the eye looks. The extra multiplies are
// affordable because terrain is generated per CHUNK and cached (3.2), not per frame.
static inline float fade(float t)
{
	return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f);
}

static inline int wrapIndex(int i, int n)
{
	i %= n;
	return (i < 0) ? i + n : i;
}

// One octave. `t01` is position around the circle in [0, 1); `freq` is the number of
// lattice cells in that circle, and wrapping the index modulo it is what makes the
// 0 / 2*PI seam exact rather than merely close.
//
// Output is scaled by 2 so a typical sample lands in about [-1, 1]. The hard bound is
// [-2, 2] (|lerp(g0*f, g1*(f-1))| <= max(f, 1-f) <= 1 before the scale), and the
// envelope functions use the hard bound because a cull that is occasionally wrong is
// worse than one that is always loose.
static float perlin1(unsigned seed, int freq, double t01)
{
	const double x  = t01 * (double)freq;
	const double fl = floor(x);
	const float  f  = (float)(x - fl);

	const int i0 = wrapIndex((int)fl, freq);
	const int i1 = (i0 + 1 == freq) ? 0 : i0 + 1;

	const float g0 = hashGradient(seed, i0);
	const float g1 = hashGradient(seed, i1);

	const float a = g0 * f;
	const float b = g1 * (f - 1.0f);
	const float u = fade(f);

	return (a + (b - a) * u) * 2.0f;
}

// ---------------------------------------------------------------------------------
// Crater profile
// ---------------------------------------------------------------------------------

// The Ricker wavelet, (u^2 - 1) * e^(-u^2), is a crater: a bowl at u = 0, back to
// datum at u = 1, a rim peaking at u = sqrt(2) at 13.5% of the depth, then decaying.
// One closed-form expression with no piecewise seams, which is the whole reason to
// use it — a bowl-plus-rim built from two joined pieces has a slope discontinuity
// exactly where the rim crest should be smooth, and that reads as a rendering fault.
#define CRATER_CUT  3.0f
#define CRATER_TAIL 0.00098771f   // (3^2 - 1) * e^(-3^2), subtracted so the cut is exact

static float craterProfile(float u, float depth)
{
	if (u >= CRATER_CUT)
		return 0.0f;

	const float u2 = u * u;
	return depth * ((u2 - 1.0f) * expf(-u2) - CRATER_TAIL);
}

// Signed angular difference wrapped into [-PI, PI].
static inline double wrapPiD(double a)
{
	while (a >  M_PI) a -= TWO_PI;
	while (a < -M_PI) a += TWO_PI;
	return a;
}

// ---------------------------------------------------------------------------------
// Build
// ---------------------------------------------------------------------------------

void terrainInit(Terrain *t, double radius, unsigned seed)
{
	t->radius = radius;
	t->seed   = seed;

	// Amplitude is a fraction of the radius rather than a fixed number of metres, so
	// the same defaults give a plausible planet at any scale in a 1:20 system.
	t->noise_amp     = (float)(radius * 0.006);
	t->noise_freq    = 3;
	t->noise_octaves = 8;
	t->noise_persist = 0.5f;

	t->plains_freq  = 5;
	t->plains_floor = 0.12f;

	t->crater_count = 28;

	// fBm normalisation: sum the octave amplitudes so the stack stays inside
	// noise_amp instead of growing with the octave count. Without this, adding an
	// octave for detail would also make the planet taller.
	float sum = 0.0f, amp = 1.0f;
	for (int i = 0; i < t->noise_octaves; i++) {
		sum += amp;
		amp *= t->noise_persist;
	}
	t->noise_norm = (sum > 0.0f) ? 1.0f / sum : 1.0f;

	// Craters, one per angular stratum. Uniform random angles would clump — and a
	// clump of overlapping craters is both ugly and the case that breaks the
	// two-overlap assumption the height envelope is built on.
	const float stratum = (float)TWO_PI / (float)t->crater_count;
	const float w_min   = 0.004f;   // radians
	const float w_max   = 0.050f;

	t->max_depth = 0.0f;

	for (int i = 0; i < t->crater_count; i++) {
		const unsigned h  = hash2(seed ^ 0xc0ffeeU, i);
		const float    ra = hashUnit(h);
		const float    rw = hashUnit(hashu(h));

		// Jitter inside the stratum, but leave a 10% guard band at each end so two
		// neighbours cannot end up on top of each other.
		t->craters[i].angle = ((float)i + 0.1f + ra * 0.8f) * stratum;

		// Log-distributed widths, cubed towards the small end: a few big basins and
		// many small pocks, which is what a real cratered surface looks like. A
		// uniform distribution gives a surface of identically-sized dents.
		const float e = rw * rw * rw;
		t->craters[i].width = w_min * powf(w_max / w_min, e);

		// Depth from the crater's own ground diameter, at the ~8% that real simple
		// craters run. This is why depth is derived here and not configured: it has
		// to scale with the planet, not be a number someone picked once.
		const float ground_diameter = (float)(2.0 * (double)t->craters[i].width * radius);
		t->craters[i].depth = ground_diameter * 0.08f;

		if (t->craters[i].depth > t->max_depth)
			t->max_depth = t->craters[i].depth;
	}
}

// ---------------------------------------------------------------------------------
// Evaluate
// ---------------------------------------------------------------------------------

float terrainHeight(const Terrain *t, double angle)
{
	// Into [0, 1) around the circle. floor() rather than fmod() because fmod keeps
	// the sign of its argument, so a negative angle would land outside the lattice.
	double t01 = angle * INV_TWO_PI;
	t01 -= floor(t01);

	// 1. Plains mask. Smoothstepped so the result is plateaus of flat and plateaus of
	//    rough with a short transition, rather than a roughness that varies smoothly
	//    everywhere and therefore reads as uniform.
	float mask = perlin1(t->seed ^ 0x51ed270bU, t->plains_freq, t01) * 0.5f + 0.5f;
	if (mask < 0.0f) mask = 0.0f;
	else if (mask > 1.0f) mask = 1.0f;
	mask = mask * mask * (3.0f - 2.0f * mask);

	const float rough = t->plains_floor + (1.0f - t->plains_floor) * mask;

	// 2. fBm.
	float fbm  = 0.0f;
	float amp  = 1.0f;
	int   freq = t->noise_freq;
	for (int i = 0; i < t->noise_octaves; i++) {
		fbm  += perlin1(t->seed + (unsigned)i * 0x2545f491U, freq, t01) * amp;
		amp  *= t->noise_persist;
		freq <<= 1;
	}

	float h = fbm * t->noise_norm * t->noise_amp * rough;

	// 3. Craters, on top of everything. The early reject is what keeps this from
	//    being 28 exponentials per vertex — outside three widths a crater contributes
	//    exactly zero by construction, so the test is not an approximation.
	const double a = t01 * TWO_PI;
	for (int i = 0; i < t->crater_count; i++) {
		const double d = wrapPiD(a - (double)t->craters[i].angle);
		const float  w = t->craters[i].width;
		const float  u = (float)(fabs(d) / (double)w);
		if (u >= CRATER_CUT)
			continue;
		h += craterProfile(u, t->craters[i].depth);
	}

	return h;
}

double terrainRadiusAt(const Terrain *t, double angle)
{
	return t->radius + (double)terrainHeight(t, angle);
}

float terrainMaxHeight(const Terrain *t)
{
	// fBm hard bound is 2x the nominal amplitude (see perlin1), and a crater rim adds
	// 13.5% of its depth above datum.
	return t->noise_amp * 2.0f + t->max_depth * 0.14f;
}

float terrainMinHeight(const Terrain *t)
{
	return -(t->noise_amp * 2.0f + t->max_depth * 2.0f);
}
