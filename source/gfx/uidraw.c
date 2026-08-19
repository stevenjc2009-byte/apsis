#include "gfx/uidraw.h"

#include "gfx/atlas.h"

// One quad, six vertices, already in GPU space (origin bottom left). Everything in this
// file funnels through here so the winding and the vertex order exist in exactly one
// place — the trajectory's back-face incident in Phase 6.2 was a winding written twice.
static int quad(float x0, float y0, float x1, float y1,
                float u0, float v0, float u1, float v1,
                u32 col, Vertex *out, int max)
{
	if (max < 6)
		return 0;

	out[0].x = x0; out[0].y = y0; out[0].u = u0; out[0].v = v0; out[0].colour = col;
	out[1].x = x1; out[1].y = y0; out[1].u = u1; out[1].v = v0; out[1].colour = col;
	out[2].x = x1; out[2].y = y1; out[2].u = u1; out[2].v = v1; out[2].colour = col;

	out[3].x = x0; out[3].y = y0; out[3].u = u0; out[3].v = v0; out[3].colour = col;
	out[4].x = x1; out[4].y = y1; out[4].u = u1; out[4].v = v1; out[4].colour = col;
	out[5].x = x0; out[5].y = y1; out[5].u = u0; out[5].v = v1; out[5].colour = col;

	return 6;
}

// The flip. A layout rect's TOP edge is the GPU's larger y, so the two swap — which is
// also why `atlasCellUV`'s v0/v1 come out the way they do below: the atlas convention is
// that a quad's BOTTOM edge takes the larger v, and after the flip the bottom edge is
// y0.
static void toGpu(const UiRect *r, int screen_h, float *x0, float *y0, float *x1, float *y1)
{
	*x0 = r->x;
	*x1 = r->x + r->w;
	*y1 = (float)screen_h - r->y;              // the layout's top
	*y0 = (float)screen_h - (r->y + r->h);     // the layout's bottom
}

int uiDrawRect(const UiRect *r, int screen_h,
               float cr, float cg, float cb, float ca,
               Vertex *out, int max)
{
	float u0, v0, u1, v1;
	atlasCellUV(ATLAS_WHITE, &u0, &v0, &u1, &v1);

	float x0, y0, x1, y1;
	toGpu(r, screen_h, &x0, &y0, &x1, &y1);

	return quad(x0, y0, x1, y1, u0, v0, u1, v1,
	            vertexPackRGBA(cr, cg, cb, ca), out, max);
}

int uiDrawOutline(const UiRect *r, float thick, int screen_h,
                  float cr, float cg, float cb, float ca,
                  Vertex *out, int max)
{
	if (thick <= 0.0f || r->w <= 0.0f || r->h <= 0.0f)
		return 0;

	// Clamped so a thick outline on a small cell degenerates to a filled cell rather
	// than to two bars crossing over each other and double-blending down the middle.
	float t = thick;
	if (t * 2.0f > r->w) t = r->w * 0.5f;
	if (t * 2.0f > r->h) t = r->h * 0.5f;

	// Top and bottom span the full width; the sides are inset by `t` so no pixel is
	// covered twice. Double coverage would show at the corners as four brighter squares
	// on anything drawn with alpha, which is every highlight in this UI.
	const UiRect bars[4] = {
		{ r->x,               r->y,               r->w,          t          },
		{ r->x,               r->y + r->h - t,    r->w,          t          },
		{ r->x,               r->y + t,           t,             r->h - 2*t },
		{ r->x + r->w - t,    r->y + t,           t,             r->h - 2*t },
	};

	int n = 0;
	for (int i = 0; i < 4; i++) {
		if (bars[i].w <= 0.0f || bars[i].h <= 0.0f)
			continue;
		const int wrote = uiDrawRect(&bars[i], screen_h, cr, cg, cb, ca, out + n, max - n);
		if (!wrote)
			return n;
		n += wrote;
	}
	return n;
}

int uiDrawSprite(const UiRect *r, float pad, int sprite, int screen_h,
                 float cr, float cg, float cb, float ca,
                 Vertex *out, int max)
{
	const float availW = r->w - 2.0f * pad;
	const float availH = r->h - 2.0f * pad;
	if (availW <= 0.0f || availH <= 0.0f)
		return 0;

	// The part's true proportions, in metres. Only the RATIO is used — a palette icon is
	// not to scale, and a 12 m tank next to a 1 m RCS block drawn to scale would be a
	// palette with one visible entry.
	float wm, hm;
	atlasSpriteSize(sprite, &wm, &hm);
	if (wm <= 0.0f || hm <= 0.0f)
		return 0;

	float w = availW;
	float h = w * (hm / wm);
	if (h > availH) {
		h = availH;
		w = h * (wm / hm);
	}

	const UiRect fit = {
		r->x + (r->w - w) * 0.5f,
		r->y + (r->h - h) * 0.5f,
		w, h,
	};

	float u0, v0, u1, v1;
	atlasSpriteUV(sprite, &u0, &v0, &u1, &v1);

	float x0, y0, x1, y1;
	toGpu(&fit, screen_h, &x0, &y0, &x1, &y1);

	return quad(x0, y0, x1, y1, u0, v0, u1, v1,
	            vertexPackRGBA(cr, cg, cb, ca), out, max);
}
