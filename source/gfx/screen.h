// APSIS — screen and C3D lifecycle.
//
// Top screen  : a C3D render target. This is the game.
// Bottom screen: a libctru text console. This is the instrument (Phase 0.4/0.5)
//                and later the UI surface.
//
// APSIS is 2D ONLY — stereoscopic 3D is switched off deliberately and permanently.
// It roughly doubles top-screen rendering cost and buys nothing in a flat 2D game.
// Settled with steve 2026-08-17; see PLAN.md.

#pragma once

#include <3ds.h>
#include <citro3d.h>

#define APSIS_TOP_W   400
#define APSIS_TOP_H   240
#define APSIS_BOT_W   320
#define APSIS_BOT_H   240

// Palette (see BRANDING.md). C3D clear colour is 0xRRGGBBAA.
#define APSIS_COL_VOID       0x060A14FF
#define APSIS_COL_VOID_HAZE  0x0E1526FF

// Brings up gfx, C3D, the top render target and the bottom console.
// Returns false if C3D refused to initialise.
bool screenInit(void);

// Begins a frame and clears the top target. Call once per frame.
void screenBeginFrame(void);

// Ends the frame.
//
// ⚠ THE BLACK-SCREEN TRAP. When only ONE screen is a C3D render target, the other
// screen never gets its buffers swapped by C3D_FrameEnd and goes black — including
// the console you are relying on to debug. Inherited from the Model Kit project,
// where it cost real time. Our case is the mirror of theirs: the TOP is our only
// C3D target, so the BOTTOM is the one at risk. Handled in screenInit with
// gfxSetDoubleBuffering(GFX_BOTTOM, false), which makes the console render straight
// to the displayed buffer and removes the dependency on C3D's swap entirely.
void screenEndFrame(void);

void screenExit(void);

// The top render target, for code that needs to bind it directly.
C3D_RenderTarget *screenTop(void);

// THE ONE VERTEX SHADER. Every scene binds this and no scene owns one.
//
// Valid from screenInit to screenExit. Scenes must NOT call shaderProgramFree on it —
// a scene that frees its shader and lets the next scene bind a different one is exactly
// the use-after-free that crashed a real Old 3DS on v1.0.0; screen.c has the dump.
//
// The projection uniform lives on it, so a scene wanting the location asks for
// shaderInstanceGetUniformLocation(screenShader()->vertexShader, "projection").
shaderProgram_s *screenShader(void);

// ---------------------------------------------------------------------------
// THE BOTTOM SCREEN AS A RENDER TARGET (Phase 7.1)
//
// Opt-in, and it REPLACES THE TEXT CONSOLE. The two cannot coexist: the console draws
// characters straight into GFX_BOTTOM's framebuffer, and a C3D render target owns that
// same framebuffer. Whichever wrote last wins, which in practice means a palette with
// half a metrics overlay stamped through it.
//
// It is opt-in rather than always-on because the console IS the instrument for every
// scene that has one (Phase 0.4/0.5, and every HUD row main.c prints). Only the build
// editor gives it up, and it gives it up because PLAN.md's own frame budget has a line
// for "GPU — bottom screen (UI), 1.5 ms, skipped entirely when unchanged" — a text
// console costs no GPU time and cannot be "skipped when unchanged", so the budget is
// written against a drawn UI. C20 in Phase 7.5 is the skip.
//
// WHAT IS LOST, SAID PLAINLY: in a scene that calls this there is no on-screen debug
// readout at all. Frame cost still reaches sdmc:/apsis/frames.csv through
// debug/metrics.h, which is where every percentile in the vault came from anyway, so
// measurement survives; what does not survive is glancing at a number mid-run.
//
// A caller that brings this up must not printf afterwards. Text written into a
// framebuffer that C3D is rendering into is not a diagnostic, it is corruption.
//
// Returns false if the target could not be created, in which case the console is left
// exactly as it was and the caller should fail its init rather than draw blind.
bool screenInitBottomTarget(void);

// The symmetric undo: give the bottom screen back to the text console before a scene
// whose bottom IS a console (flight telemetry) takes over. Deletes the render target,
// single-buffers again, restores the console's pixel format and re-runs consoleInit so
// its cached framebuffer pointer matches reality — without that re-cache every printf
// lands in memory nobody scans out, which is the noise/garbage class of glitch.
// Idempotent: with no bottom target it does nothing, so callers may call it freely.
void screenExitBottomTarget(void);

// NULL until screenInitBottomTarget has succeeded.
C3D_RenderTarget *screenBottom(void);

// Point subsequent draw calls at one screen or the other, within a frame already begun
// by screenBeginFrame. screenBeginFrame leaves the TOP selected, so a scene that never
// touches the bottom needs neither of these.
void screenDrawOnTop(void);

// FALSE means "do not draw the bottom screen this frame" — see C20 below. A caller that
// ignores the return value and draws anyway is not wrong, it just wastes the frame it was
// being handed back; a caller that draws WITHOUT calling this at all is wrong, because the
// target has not been cleared and it would be compositing onto the previous frame.
bool screenDrawOnBottom(void);

// ---------------------------------------------------------------------------
// C20 — THE BOTTOM-SCREEN DIRTY SKIP (Phase 7.5)
//
// PLAN.md's frame budget line is "GPU — bottom screen (UI), 1.5 ms, skipped entirely when
// unchanged", and this is the "skipped entirely". On a frame where the bottom screen would
// come out identical to the one already on the panel there is no clear, no geometry, no
// draw call and no display transfer — the panel simply keeps showing what it is showing.
//
// THE SCENE DECIDES, NOT THIS FILE. Only the scene knows what its UI is a function of; a
// generic "did any vertex change" test here would mean generating the vertices to compare
// them, which is the cost the skip exists to avoid. So the contract is: a scene calls
// screenMarkBottomDirty() during its update, BEFORE screenBeginFrame, whenever the state
// its bottom screen is drawn from has moved. Missing a call shows a stale panel; making a
// spurious one costs one redraw. The first is a bug and the second is not, which is why
// the flag starts set and every unknown is resolved towards drawing.
//
// WHY A DIRTY FRAME DRAWS TWICE, AND NOT ONCE.
//
// GFX_BOTTOM is double-buffered (screenInitBottomTarget turns that back on, and its comment
// says why single-buffering a C3D target tears). So the panel has TWO framebuffers, and one
// redraw only fills the one it is transferred into. If citro3d swaps a screen whose target
// was not drawn on this frame — and whether it does is an implementation detail of
// C3D_FrameEnd, not a documented guarantee — a single redraw would be followed by the panel
// flipping back to the OTHER buffer, i.e. to the pre-change picture, and the UI would strobe
// between old and new at 30 Hz.
//
// Marking dirty therefore schedules TWO consecutive drawn frames, so both buffers hold the
// new picture and the answer is the same either way: if citro3d skips unused screens the
// panel holds the last transfer, and if it swaps them regardless it alternates between two
// buffers that now agree. The cost of being robust to both is one extra bottom-screen draw
// per CHANGE, on a screen that changes on a keypress and not on a clock.
void screenMarkBottomDirty(void);

// Whether the bottom screen is scheduled to be drawn this frame. For a caller that wants to
// skip building its UI state as well as its vertices; screenDrawOnBottom returns the same
// answer, so a caller that only wants to skip drawing does not need this.
bool screenBottomDirty(void);

// How many frames have skipped the bottom screen since boot. C20's proof: the editor has no
// console to print it on, but frames.csv's draw and vertex columns move the moment this
// starts counting, and a scene can still assert against it from a probe build.
unsigned screenBottomSkips(void);
