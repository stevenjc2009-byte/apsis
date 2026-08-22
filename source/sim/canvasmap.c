// APSIS — build editor canvas coordinate mapping (see canvasmap.h).
//
#include "sim/canvasmap.h"

// Pure arithmetic, no 3DS headers: the host test harness compiles this file
// unmodified alongside the console build, which is what makes the editor's
// coordinate pair unit-testable on the PC instead of only observable on hardware.

void canvasTouchToCraft(float screen_w, float screen_h, float ppm,
                        float origin_y, float tx, float ty,
                        float *mx, float *my)
{
	const float cx = tx;              // canvas pixels, left origin
	const float cy = screen_h - ty;   // canvas pixels, BOTTOM origin — the y flip
	*mx = (cx - screen_w * 0.5f) / ppm;
	*my = (cy - origin_y) / ppm;
}

void canvasCraftToScreen(float screen_w, float ppm, float origin_y,
                         float mx, float my, float *sx, float *sy)
{
	*sx = screen_w * 0.5f + mx * ppm;
	*sy = origin_y + my * ppm;
}

float canvasCamPosY(float screen_h, float ppm, float origin_y)
{
	return (screen_h * 0.5f - origin_y) / ppm;
}

// ---------------------------------------------------------------------------
// GESTURES (P4) — the live-view forms.  See canvasmap.h for why these exist and
// why the reduction to the functions above must be exact, not approximate.
// ---------------------------------------------------------------------------

void canvasTouchToCraftAt(float screen_h, float ppm, float ox, float oy,
                          float tx, float ty, float *mx, float *my)
{
	const float cy = screen_h - ty;   // touch y -> BOTTOM-origin canvas y, once
	*mx = (tx - ox) / ppm;
	*my = (cy - oy) / ppm;
}

void canvasCraftToScreenAt(float ppm, float ox, float oy,
                           float mx, float my, float *sx, float *sy)
{
	*sx = ox + mx * ppm;
	*sy = oy + my * ppm;
}
