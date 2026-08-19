// APSIS — the build editor scene. Phase 7.1.
//
// THE THIRD SCENE, AND HOW IT IS REACHED
//
// Hold SELECT AND A while APSIS starts. main.c already chooses between the flight world,
// the Phase 1 spike (SELECT) and the Phase 5.1 weld bench (SELECT+X) with a chord read
// once before anything initialises, and this joins that set rather than becoming a
// mid-run mode switch. main.c states the reason and it has not changed: swapping scenes
// between frames would mean tearing down and rebuilding the atlas and the shader live.
// PLAN.md 10.3 is "Title screen and menus" and that is where the editor stops being
// reached by a chord.
//
// ⚠ THIS SCENE HAS NO TEXT CONSOLE.
//
// The bottom screen is the palette, which means it is a C3D render target, which means
// it is not a libctru console — the two own the same framebuffer and cannot share it.
// See gfx/screen.h's screenInitBottomTarget for the full argument and for why PLAN.md's
// own budget line ("GPU — bottom screen (UI), 1.5 ms, skipped entirely when unchanged")
// says the bottom screen was always meant to be drawn rather than printed.
//
// The practical consequence, stated plainly because it changes how this phase is
// verified: there is no on-screen readout in the editor. Frame cost still reaches
// sdmc:/apsis/frames.csv exactly as in every other scene, so the percentile tables are
// unaffected; what is gone is being able to read a counter off a screenshot. Anything
// the editor needs to prove has to be provable from the picture or from the CSV.
//
// WHAT 7.1 IS AND IS NOT
//
// It is the palette and the canvas ON SCREEN. It is not editing: nothing can be
// selected, dragged, placed, rotated or mirrored, because that is 7.2 and it needs the
// stylus. 7.1 draws the two surfaces and measures what they cost, which is the point —
// PLAN.md calls Phase 7 the highest performance risk in the project, and the first
// honest number is the cost of the empty editor.

#pragma once

#include <stdbool.h>

// Brings up the shader, the atlas, the part table, the vertex buffer and the bottom
// render target. False if any of those failed — the caller should not draw.
bool editorInit(void);

void editorUpdate(float dt);
void editorDraw(void);
void editorExit(void);

// How many parts the palette is showing. Read from data/parts.txt at init, not typed
// here: a part added to the data file appears in the palette without this file changing.
int editorPaletteCount(void);

// Vertices emitted on the last frame, top screen and bottom screen. There is no console
// in this scene to print them on; they exist so 7.1c can assert from the CSV that the
// two surfaces cost what the geometry says they should.
int editorCanvasVerts(void);
int editorPaletteVerts(void);

// 7.2. The craft being built, and what the last frame spent drawing it.
//
// `editorPlacedVerts` is 6 per part and `editorGhostVerts` is 6 or 0, so the pair is the
// cheapest possible statement of "the editing state reached the GPU" — which matters here
// more than elsewhere, because this scene has no console to print it on and the stylus
// that drives all of it cannot be driven from the desktop harness at all (H20). What can
// be asserted from outside has to be asserted from these.
int editorPartCount(void);
int editorPlacedVerts(void);
int editorGhostVerts(void);

// The selected slot, or -1. Rotate and mirror act on this and on everything below it.
int editorSelectedSlot(void);

// 7.3. The staging panel, exposed for the same reason as everything above it: this scene
// cannot print, so the only way to state what the panel is showing is from outside.
//
// `editorStagePresses` is the one that carries the feature — it is how many times the player
// will have to press the stage key in flight, and linking two rows is supposed to make it go
// down by one without the number of rows changing. That pair of numbers moving in exactly
// that way is what "the link toggle works" means.
int editorStageCount(void);      // rows in the derived list; 0 for an empty craft
int editorStageRow(void);        // the selected row, or -1
int editorStageVerts(void);      // what the panel cost on the last frame
int editorStagePresses(void);    // stageListActivationCount over the current craft

// 7.4b. The save/load confirmation bar: 6 vertices while it is up, 0 otherwise. It is the
// only way this scene can say that L or R was received at all — the colour says whether it
// worked, and the colour can only be read from a screenshot.
int editorToastVerts(void);

// 7.5 — the two halves of the editor's culling, made checkable from outside.
//
// `editorPaletteCells` is how many palette entries generated geometry on the last DRAWN
// frame — uiPaletteVisible's count, as the draw loop really used it. With the part table at
// four entries and four columns it is 4 and equal to editorPaletteCount(), and that equality
// is the point: the day a fifth part makes the palette taller than its panel, this is the
// number that must stop tracking the total, and it is already being read.
//
// `editorPaletteSkips` is C20 — frames since boot on which the bottom screen was not cleared,
// not drawn and not transferred, because nothing it is drawn from had changed. It is
// gfx/screen.h's counter, forwarded, because the editor is the only scene with a bottom
// render target and therefore the only scene where a skip means anything.
//
// Note what `editorPaletteVerts` does on a skipped frame: it reads 0, not its previous value.
// A skipped frame emitted no vertices and the counter says so.
int      editorPaletteCells(void);
unsigned editorPaletteSkips(void);
