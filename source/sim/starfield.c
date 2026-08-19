#include "sim/starfield.h"

#include <math.h>

// The same linear congruential generator the Phase 1 spike used for its stars, kept
// deliberately: a sky whose layout changes between builds cannot be compared against a
// screenshot from the last one.
static inline unsigned lcg(unsigned *s)
{
	*s = *s * 1103515245u + 12345u;
	return *s >> 16;
}

void starfieldGenerate(Star *out, int count, int dim, unsigned seed)
{
	// A handful of star colours. Real stars are not white, and a sky of identical
	// white dots reads as noise rather than as a sky. The weighting is deliberate:
	// most entries are white or near-white, so the tints are an accent.
	static const unsigned char palette[6][3] = {
		{ 255, 255, 255 },   // white
		{ 255, 255, 255 },
		{ 255, 252, 240 },   // warm white
		{ 214, 226, 255 },   // blue-white
		{ 255, 226, 190 },   // pale orange
		{ 190, 214, 255 },   // blue
	};

	unsigned s = seed;

	for (int i = 0; i < count; i++) {
		out[i].x = (float)((double)(lcg(&s) % (unsigned)(dim * 16)) / 16.0);
		out[i].y = (float)((double)(lcg(&s) % (unsigned)(dim * 16)) / 16.0);

		// Radius 0.9 to 2.2 px. Below ~0.9 a star lands entirely inside one texel and
		// bilinear filtering smears it into a grey smudge instead of a point; above
		// ~2.2 it stops reading as a star and starts reading as a smudge on the panel.
		out[i].radius = (float)(0.9 + (double)(lcg(&s) % 131u) * (1.3 / 130.0));

		// Brightness is squared so that dim stars outnumber bright ones — a uniform
		// distribution gives a flat, artificial-looking field.
		const double u = (double)(lcg(&s) % 1000u) / 999.0;
		out[i].brightness = (float)(0.18 + 0.82 * u * u);

		const unsigned char *c = palette[lcg(&s) % 6u];
		out[i].r = c[0];
		out[i].g = c[1];
		out[i].b = c[2];
	}
}

void starfieldBakeStars(unsigned char *rgba, int dim, const Star *stars, int count)
{
	if (dim <= 0)
		return;

	for (int i = 0; i < dim * dim; i++) {
		rgba[i * 4 + 0] = STAR_SKY_R;
		rgba[i * 4 + 1] = STAR_SKY_G;
		rgba[i * 4 + 2] = STAR_SKY_B;
		rgba[i * 4 + 3] = 255;   // opaque: this layer replaces the clear
	}

	for (int i = 0; i < count; i++) {
		const double cx = (double)stars[i].x;
		const double cy = (double)stars[i].y;
		const double r  = (double)stars[i].radius;
		const double b  = (double)stars[i].brightness;

		if (r <= 0.0 || b <= 0.0)
			continue;

		// Walk the star's bounding box in UNWRAPPED coordinates and wrap only when
		// indexing. That is what makes the tile toroidal: a star at x = 0.5 paints its
		// left half into column dim-1 instead of losing it off the edge.
		const int lo_x = (int)floor(cx - r);
		const int hi_x = (int)ceil(cx + r);
		const int lo_y = (int)floor(cy - r);
		const int hi_y = (int)ceil(cy + r);

		for (int y = lo_y; y <= hi_y; y++) {
			for (int x = lo_x; x <= hi_x; x++) {
				// Texel centres, not corners — a star at an exact texel corner should
				// light its four neighbours equally rather than one of them fully.
				const double dx = ((double)x + 0.5) - cx;
				const double dy = ((double)y + 0.5) - cy;
				const double d2 = (dx * dx + dy * dy) / (r * r);
				if (d2 >= 1.0)
					continue;

				// (1 - d^2)^2: zero value AND zero slope at the rim, so a star fades out
				// instead of ending on a visible circle.
				const double k = (1.0 - d2) * (1.0 - d2);
				const double amount = b * k;

				int wx = x % dim; if (wx < 0) wx += dim;
				int wy = y % dim; if (wy < 0) wy += dim;
				unsigned char *t = &rgba[(wy * dim + wx) * 4];

				// Additive over the sky, saturating. Two overlapping stars make one
				// brighter star, which is what they would look like.
				const double ch[3] = {
					(double)t[0] + amount * (double)stars[i].r,
					(double)t[1] + amount * (double)stars[i].g,
					(double)t[2] + amount * (double)stars[i].b,
				};
				for (int c = 0; c < 3; c++)
					t[c] = (unsigned char)(ch[c] > 255.0 ? 255.0 : ch[c] + 0.5);
			}
		}
	}
}

void starfieldBake(unsigned char *rgba, int dim, int count, unsigned seed)
{
	Star stars[STAR_COUNT];

	if (count > STAR_COUNT)
		count = STAR_COUNT;

	starfieldGenerate(stars, count, dim, seed);
	starfieldBakeStars(rgba, dim, stars, count);
}

// One run of the screen between two tile boundaries: where it sits on screen, and which
// slice of the tile it samples.
typedef struct {
	double p0, p1;   // screen pixels
	double t0, t1;   // tile-relative, 0..1
} Seg;

// Splits one screen axis at the tile boundaries.
//
// The screen spans [wrap, wrap + screen] in tile space, and every multiple of
// STAR_TILE_DIM inside that range is a cut. With wrap < 256 and a 400 px screen the span
// is at most 655.99 px, which crosses at most two boundaries — 3 segments. 240 px of
// height spans at most 495.99, one boundary, 2 segments. Hence STAR_MAX_QUADS = 6.
static int splitAxis(double wrap, int screen, Seg *out, int max)
{
	const double T = (double)STAR_TILE_DIM;
	const double end = wrap + (double)screen;

	int n = 0;
	double t = wrap;

	// The epsilon stops an exact boundary hit (wrap + screen landing on a multiple of
	// the tile) from emitting a final zero-width quad, which would be six vertices of
	// nothing and, worse, a degenerate triangle.
	while (t < end - 1e-9) {
		const double tile = floor(t / T);
		double next = (tile + 1.0) * T;
		if (next > end)
			next = end;

		if (n >= max)
			return -1;

		out[n].p0 = t - wrap;
		out[n].p1 = next - wrap;
		out[n].t0 = (t - tile * T) / T;
		out[n].t1 = (next - tile * T) / T;
		n++;

		t = next;
	}

	return n;
}

int starfieldBuild(wvec2 camera, int screen_w, int screen_h,
                   StarVertex *out, int max_verts, StarViewInfo *info)
{
	const double T = (double)STAR_TILE_DIM;

	// Fixed metres per pixel — see the header. The division happens in double because
	// `camera` is an interplanetary coordinate: at 3.9e9 m the scroll is 487,500 px,
	// and only after the wrap does it become a number a float could hold.
	const double sx = camera.x / STAR_PARALLAX_M_PER_PX;
	const double sy = camera.y / STAR_PARALLAX_M_PER_PX;

	double wx = fmod(sx, T); if (wx < 0.0) wx += T;
	double wy = fmod(sy, T); if (wy < 0.0) wy += T;

	if (info) {
		info->quads    = 0;
		info->cols     = 0;
		info->rows     = 0;
		info->scroll_x = sx;
		info->scroll_y = sy;
		info->wrap_x   = wx;
		info->wrap_y   = wy;
	}

	Seg cols[8], rows[8];
	const int nc = splitAxis(wx, screen_w, cols, 8);
	const int nr = splitAxis(wy, screen_h, rows, 8);
	if (nc <= 0 || nr <= 0)
		return 0;

	if (nc * nr * 6 > max_verts)
		return 0;

	int n = 0;
	for (int r = 0; r < nr; r++) {
		for (int c = 0; c < nc; c++) {
			// y increases UP, so the row's p0 edge is the quad's bottom and takes the
			// smaller v — the same pairing the atmosphere band uses.
			const float x0 = (float)cols[c].p0, x1 = (float)cols[c].p1;
			const float y0 = (float)rows[r].p0, y1 = (float)rows[r].p1;
			const float u0 = (float)cols[c].t0, u1 = (float)cols[c].t1;
			const float v0 = (float)rows[r].t0, v1 = (float)rows[r].t1;

			const StarVertex quad[6] = {
				{ x0, y0, u0, v0 },
				{ x1, y0, u1, v0 },
				{ x1, y1, u1, v1 },
				{ x0, y0, u0, v0 },
				{ x1, y1, u1, v1 },
				{ x0, y1, u0, v1 },
			};

			for (int i = 0; i < 6; i++)
				out[n++] = quad[i];
		}
	}

	if (info) {
		info->quads = nc * nr;
		info->cols  = nc;
		info->rows  = nr;
	}

	return n;
}
