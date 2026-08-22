// APSIS — build editor canvas coordinate mapping.
//
// WHY A FILE FOR ARITHMETIC THIS SMALL
//
// Because there are two of it, and they have to agree exactly. The draw pass asks
// "where do I put part N in GPU pixels" and the touch handler asks "what craft-space
// coordinate is this tap pointing at", and if those two disagree by even one pixel the
// player drags a tank and the selection box follows something else. Written twice —
// once in a draw loop, once in a tap handler — they WILL drift, and the symptom is a
// build editor that is subtly, intermittently wrong. One mapping, two questions, and
// canvasTouchToCraft is the exact inverse of canvasCraftToScreen by construction: the
// test suite asserts the round trip on a grid of sample points.
//
// COORDINATE SYSTEMS
//
//   * Touch / GPU pixels: top-left origin, +y DOWN — the 3DS touch panel's own
//     convention (touchPosition.px / .py) and the bottom-screen GPU layout.
//   * Canvas pixels: bottom-left origin, +y UP — the "logical canvas" where the
//     axes and grid are drawn.  The flip from touch to canvas happens once here,
//     at the boundary, so no other file needs to think about it.
//   * Craft space: metres, bottom-left origin, +y UP — the rigid-body layer's
//     native frame (sim/craft.h).  The datum (0,0) is the root part's position.
//
// The three functions here are the ONLY place these two flips happen.
//
// PARAMETERISED, NOT HARDCODED
//
// Every function takes its screen geometry and canvas calibration as arguments —
// (screen_w, screen_h, ppm, origin_y) between them — so the test suite can pin both
// the old 400-wide layout and the current 320-wide one.  The editor passes
// APSIS_BOT_W / APSIS_BOT_H / CANVAS_PPM / CANVAS_ORIGIN_Y; the constants stay in
// editor.c where they belong, and this module knows nothing about them.  Note only
// canvasTouchToCraft needs screen_h: the y flip happens entering canvas/craft space,
// and everything drawn back out targets a bottom-left-origin GPU frame that never
// asks about screen height.

#pragma once

// Bottom-screen touch pixel (top-left origin, +y DOWN) -> craft-space metres.
//
// The touch panel's y grows downwards (sim/uilayout.h explains why that convention
// is kept) and the canvas's grows upwards, so the flip is (screen_h - ty).  The
// horizontal centre of the screen maps to craft x = 0; the datum row (origin_y
// pixels from the bottom of the canvas) maps to craft y = 0.
void canvasTouchToCraft(float screen_w, float screen_h, float ppm,
                        float origin_y, float tx, float ty,
                        float *mx, float *my);

// Craft-space metres -> canvas GPU pixels (bottom-left origin, +y UP).
//
// The exact inverse of canvasTouchToCraft, and it has to stay exact: this is what
// puts the selection box around the part rather than next to it.
void canvasCraftToScreen(float screen_w, float ppm, float origin_y,
                         float mx, float my, float *sx, float *sy);

// The camera-position offset the editor feeds s_cam.pos.y.  partDrawBuild puts the
// camera at its own position; half the screen height minus the datum, converted to
// metres, makes craft (0,0) land on (screen_w/2, origin_y) — the same point the
// two mappings above agree on.  Returning this as a function makes that agreement
// testable.
float canvasCamPosY(float screen_h, float ppm, float origin_y);
