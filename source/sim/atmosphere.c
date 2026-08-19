#include "sim/atmosphere.h"

#include <math.h>

void atmosphereInit(Atmosphere *a, double radius, double height, double scale_height,
                    unsigned char r, unsigned char g, unsigned char b)
{
	a->radius       = radius;
	a->height       = height;
	a->scale_height = scale_height;
	a->rho0         = ATMO_DEFAULT_RHO0;   // 8.1 — Earth's, unless the caller overrides it
	a->colour[0]    = r;
	a->colour[1]    = g;
	a->colour[2]    = b;
}

double atmosphereDensity(const Atmosphere *a, double altitude)
{
	if (altitude <= 0.0)      return 1.0;
	if (altitude >= a->height) return 0.0;
	if (a->scale_height <= 0.0) return 0.0;

	// Shifted and renormalised so the curve hits exactly 0 at the top of atmosphere.
	// A bare exp(-alt/hs) is ~0.007 at the top for a 5-scale-height atmosphere, and 2/255
	// of alpha across a screen-wide quad is a visible line, not a rounding error.
	const double top = exp(-a->height / a->scale_height);
	const double den = 1.0 - top;
	if (den <= 0.0)
		return 0.0;

	return (exp(-altitude / a->scale_height) - top) / den;
}

void atmosphereBakeGradient(const Atmosphere *a, unsigned char *rgba, int rows)
{
	if (rows < 2)
		return;

	for (int i = 0; i < rows; i++) {
		// i/(rows-1), NOT (i+0.5)/rows. The endpoints have to be exact: row 0 IS the
		// ground and the last row IS the top of atmosphere. Spacing the samples at texel
		// centres across the full 0..1 range instead put row 0 at 781 m of altitude,
		// where the density is 0.924 — so the densest sky the game could ever show was
		// 236/255 alpha and never reached the colour it was designed around.
		//
		// The cost is that the renderer must address texel CENTRES: v = 0 samples the
		// centre of row 0 and v = 1 the centre of the last row. That is exactly the
		// half-texel inset atlasCellUV already applies.
		const double alt = ((double)i / (double)(rows - 1)) * a->height;
		const double d   = atmosphereDensity(a, alt);

		rgba[i * 4 + 0] = a->colour[0];
		rgba[i * 4 + 1] = a->colour[1];
		rgba[i * 4 + 2] = a->colour[2];
		rgba[i * 4 + 3] = (unsigned char)(d * 255.0 + 0.5);
	}
}

int atmosphereBuildBand(const Atmosphere *a, double camera_radius, double ground_radius,
                        double mpp, int screen_w, int screen_h,
                        AtmoVertex *out, AtmoBandInfo *info)
{
	AtmoBandInfo local;
	if (!info)
		info = &local;

	info->visible        = false;
	info->camera_outside = false;
	info->band_lo        = 0.0;
	info->band_hi        = 0.0;
	info->band_px        = 0.0;
	info->overdraw       = 0.0;
	info->v_lo           = 0.0;
	info->v_hi           = 0.0;

	if (mpp <= 0.0 || screen_w <= 0 || screen_h <= 0 || a->height <= 0.0)
		return 0;

	const double alt_cam = camera_radius - a->radius;

	// --- C11, first half: skipped entirely when the camera is outside ---
	if (alt_cam >= a->height) {
		info->camera_outside = true;
		return 0;
	}

	const double half_w_m = 0.5 * (double)screen_w * mpp;
	const double half_h_m = 0.5 * (double)screen_h * mpp;

	// --- C11, second half: clip to the visible band ---
	// Top: the top of atmosphere, a fixed radius.
	double hi = (a->radius + a->height) - camera_radius;

	// Bottom: the ground at its LOWEST point across the screen width, not the point
	// directly below the camera. The ground curves away towards both edges, and clipping
	// at the near point leaves an unpainted wedge in each bottom corner.
	//
	// `ground_radius` is the lowest SURFACE radius actually on screen, which the caller
	// reads off the terrain strip it has just built. The first version used the planet's
	// global minimum radius from the height envelope instead, and that is useless exactly
	// where the game spends most of its time: standing on the ground at 0.25 m/px, the
	// envelope claims the ground might be 8.2 km down, so the band covered the whole
	// screen and C11 clipped nothing at all.
	double lo;
	const double rm2 = ground_radius * ground_radius - half_w_m * half_w_m;
	if (rm2 > 0.0)
		lo = sqrt(rm2) - camera_radius;
	else
		lo = -half_h_m;   // the screen is wider than the planet: the ground leaves the sides

	if (hi >  half_h_m) hi =  half_h_m;
	if (lo < -half_h_m) lo = -half_h_m;

	if (hi <= lo)
		return 0;   // the band is entirely off screen

	info->visible  = true;
	info->band_lo  = lo;
	info->band_hi  = hi;
	info->band_px  = (hi - lo) / mpp;
	info->overdraw = info->band_px / (double)screen_h;

	// The gradient is addressed by ALTITUDE, not by position in the quad, so clipping the
	// band moves the UVs with it instead of stretching the ramp to fit.
	double v_lo = (lo + alt_cam) / a->height;
	double v_hi = (hi + alt_cam) / a->height;
	if (v_lo < 0.0) v_lo = 0.0;
	if (v_lo > 1.0) v_lo = 1.0;
	if (v_hi < 0.0) v_hi = 0.0;
	if (v_hi > 1.0) v_hi = 1.0;
	info->v_lo = v_lo;
	info->v_hi = v_hi;

	if (!out)
		return 4;

	// Triangle-strip order: bottom-left, bottom-right, top-left, top-right.
	//
	// UVs are CELL-RELATIVE, 0..1, and the renderer maps them into the atlas cell with
	// atlasCellUV. This file knows nothing about citro3d or where the gradient landed in
	// the atlas — that is what lets the whole thing be tested on the host. U is 0.5
	// throughout because the gradient is a single column: every texel in a row is
	// identical, so sampling the middle avoids the cell's edge inset entirely.
	const float xl = (float)(-half_w_m);
	const float xr = (float)( half_w_m);
	const float yb = (float)lo;
	const float yt = (float)hi;

	out[0].pos = v2(xl, yb); out[0].u = 0.5f; out[0].v = (float)v_lo;
	out[1].pos = v2(xr, yb); out[1].u = 0.5f; out[1].v = (float)v_lo;
	out[2].pos = v2(xl, yt); out[2].u = 0.5f; out[2].v = (float)v_hi;
	out[3].pos = v2(xr, yt); out[3].u = 0.5f; out[3].v = (float)v_hi;

	return 4;
}
