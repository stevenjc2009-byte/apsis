#include "gfx/screen.h"

#include <stdio.h>

#include "debug/metrics.h"
#include "sprite_shbin.h"

#define DISPLAY_TRANSFER_FLAGS                                                     \
	(GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
	 GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |                                  \
	 GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |                                  \
	 GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

static C3D_RenderTarget *s_top;
static C3D_RenderTarget *s_bottom;   // 7.1 — NULL unless a scene asked for it
static PrintConsole      s_console;

// ONE VERTEX SHADER FOR THE WHOLE PROCESS, and it is a crash fix, not a tidy-up.
//
// Every scene used to parse sprite.shbin into its own DVLB and own shaderProgram_s, and
// free both on exit. libctru's shaderProgramFree frees program->vertexShader and DOES NOT
// clear the field — disassembled out of the shipped v1.0.0 binary at 0x139d80, there is no
// store of zero anywhere in that function. citro3d meanwhile keeps its own pointer to the
// last program bound (__C3D_Context.program) and nothing clears that either. So the moment
// a scene exited, citro3d was holding a pointer to a shaderProgram_s whose vertexShader
// pointed at freed heap, and the NEXT scene's first C3D_BindProgram walked
// oldProg->vertexShader->dvle straight through it to compare output maps.
//
// MEASURED, on a real Old 3DS, in crash_dump_00000026.dmp: data abort, dfsr 0x05
// (translation fault), FAR 0x00000009, pc 0x00134D5C — the instruction `ldr ip, [ip, #8]`
// inside C3D_BindProgram with ip = 1, a value left in the recycled block by whatever was
// allocated after the free. titleDraw and main sit under it on the stack, so it died on
// the first frame drawn after returning to the title screen. A New 2DS XL ran the same
// build fine: the read is of recycled heap and the two consoles lay their heaps out
// differently, so it is survivable on one and fatal on the other. That is also why Azahar
// never caught it — the same key sequence there returns to the title without complaint.
//
// One program for everyone fixes it at the root: with a single address, C3D_BindProgram's
// `oldProg != program` test is never true after the first bind and the compare path that
// does the walking is never entered. All four scenes were parsing the identical
// sprite.shbin anyway, so this also deletes three redundant DVLBs.
//
// NULLING THE POINTER AFTER THE FREE IS NOT A FIX, and the disassembly is why: the only
// null check in that path is `cmp oldProg, #0` at 0x00134d2c, which guards the program
// pointer and not the instance behind it. 0x00134d54 does `ldr ip, [lr]` unguarded. A
// nulled vertexShader would simply move the same crash from address 9 to address 0.
static DVLB_s         *s_shaderDvlb;
static shaderProgram_s s_shaderProgram;

// C20 (7.5). Frames of bottom-screen redraw still owed. Two per change, because the panel
// has two framebuffers — the header has the full argument. It starts at 2 rather than 0 so
// that a scene which never marks anything dirty still gets its first picture up.
#define BOTTOM_REDRAW_FRAMES 2

static int      s_bottomDirty = BOTTOM_REDRAW_FRAMES;
static unsigned s_bottomSkips;

void screenMarkBottomDirty(void) { s_bottomDirty = BOTTOM_REDRAW_FRAMES; }
unsigned screenBottomSkips(void) { return s_bottomSkips; }

C3D_RenderTarget *screenTop(void)    { return s_top; }
C3D_RenderTarget *screenBottom(void) { return s_bottom; }

shaderProgram_s *screenShader(void) { return &s_shaderProgram; }

bool screenInit(void)
{
	gfxInitDefault();

	// 2D only. Never turn this on — see the header.
	gfxSet3D(false);

	if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE))
		return false;

	s_top = C3D_RenderTargetCreate(APSIS_TOP_H, APSIS_TOP_W, GPU_RB_RGBA8,
	                               GPU_RB_DEPTH24_STENCIL8);
	if (!s_top)
		return false;

	C3D_RenderTargetSetOutput(s_top, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

	// Built once here and torn down once in screenExit, so that it outlives every scene
	// that binds it. See the s_shaderProgram comment for the crash this is fixing.
	s_shaderDvlb = DVLB_ParseFile((u32 *)sprite_shbin, sprite_shbin_size);
	if (!s_shaderDvlb)
		return false;

	shaderProgramInit(&s_shaderProgram);
	if (shaderProgramSetVsh(&s_shaderProgram, &s_shaderDvlb->DVLE[0]) < 0)
		return false;

	// The bottom screen is a text console, not a C3D target. Because of that it
	// would never be swapped by C3D_FrameEnd; single-buffering it removes the
	// dependency. This is the black-screen fix — see screenEndFrame's comment.
	gfxSetDoubleBuffering(GFX_BOTTOM, false);
	consoleInit(GFX_BOTTOM, &s_console);

	return true;
}

// 7.1. Turn the bottom screen from a text console into a second C3D target. See the
// header for why this is opt-in and what it costs the caller.
bool screenInitBottomTarget(void)
{
	if (s_bottom)
		return true;

	// The console's last frame is still on the panel and would sit under the UI as
	// garbage. Clearing it now, while the console still owns the framebuffer, is the
	// only moment that can be done with a printf.
	printf("\x1b[2J");
	gfxFlushBuffers();
	gfxSwapBuffers();

	// Undo screenInit's black-screen workaround. That call single-buffered the bottom
	// screen precisely BECAUSE it was not a C3D target and would therefore never be
	// swapped by C3D_FrameEnd. Now that it is one, single buffering would have the GPU
	// rendering into the buffer the display is scanning out — tearing, and on a real
	// panel a visibly torn UI rather than a torn game frame, which is worse because the
	// UI is what the player is reading.
	gfxSetDoubleBuffering(GFX_BOTTOM, true);

	// The console left the bottom screen in RGB565. DISPLAY_TRANSFER_FLAGS writes RGB8,
	// so without this the display transfer lays 3-byte pixels into a 2-byte-per-pixel
	// framebuffer: measured 2026-08-19, the palette came out as horizontally stretched
	// green/magenta interference (scratchpad/shots71c/t016_none.png) rather than as
	// anything recognisable. gfxInitDefault's own default for both screens is BGR8; this
	// only puts back what consoleInit changed.
	gfxSetScreenFormat(GFX_BOTTOM, GSP_BGR8_OES);
	gfxFlushBuffers();
	gfxSwapBuffers();

	s_bottom = C3D_RenderTargetCreate(APSIS_BOT_H, APSIS_BOT_W, GPU_RB_RGBA8,
	                                  GPU_RB_DEPTH24_STENCIL8);
	if (!s_bottom) {
		// Put it back the way it was, so a caller that fails its init still has a
		// console to say so on. P24 added the FORMAT to that restore: the switch to BGR8
		// above happens before the create, and undoing only the double buffering left the
		// console printing 3-byte pixels into the 2-byte framebuffer it expects — the same
		// green/magenta interference the comment above measured, except now over the error
		// message explaining why the game would not start. The header promises the console
		// is left exactly as it was; this is the half of that promise that was missing.
		gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES);
		gfxSetDoubleBuffering(GFX_BOTTOM, false);
		gfxFlushBuffers();
		return false;
	}

	C3D_RenderTargetSetOutput(s_bottom, GFX_BOTTOM, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);

	// P24 — THE FIRST FRAME ON A BRAND-NEW TARGET IS ALWAYS OWED. s_bottomDirty is a
	// file-scope static and was set once, at process load, so its initialiser only ever
	// bought the guarantee the block at its declaration claims — "a scene which never marks
	// anything dirty still gets its first picture up" — for the FIRST scene of the process.
	// main.c's `while (scene >= 0)` re-enters scenes, and screenExitBottomTarget destroys
	// the target on the way out, so a second visit gets a freshly created target holding
	// nothing at all, with the counter sitting whatever it had decayed to on the last visit,
	// which is 0 for any scene that had been idle for two frames. screenBeginFrame then
	// refuses to clear or select it and the panel keeps showing the console's contents
	// through a format that is no longer the console's.
	//
	// Masked, today, by the title screen: title.c:768 marks dirty during its own update, so
	// every route back into the builder or a flight happens to arrive with frames still
	// owed. That is luck, and it is luck that lives in a different file from the promise.
	//
	// Set HERE rather than in the callers because this is the moment the guarantee is about:
	// the pixels behind this pointer are undefined until something draws them, and that is
	// true of the target regardless of which scene asked for it.
	s_bottomDirty = BOTTOM_REDRAW_FRAMES;
	return true;
}

// The mirror of screenInitBottomTarget, in reverse order: target first, then format,
// then buffering, then the console — because consoleInit must run LAST to cache the
// framebuffer that is current once everything else has stood down. Measured parent of
// the flight-bottom noise: with the editor's target still live, C3D_FrameEnd kept
// transferring its last frame (editor remnants on the right half) while printf wrote
// telemetry into a buffer no panel ever showed (the confetti on the left half).
void screenExitBottomTarget(void)
{
	if (!s_bottom)
		return;

	C3D_RenderTargetDelete(s_bottom);
	s_bottom = NULL;

	// consoleInit left the bottom in RGB565 (see screenInitBottomTarget's comment about
	// putting BGR8 back); that is the format the console expects, so it goes back too.
	gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES);
	gfxSetDoubleBuffering(GFX_BOTTOM, false);

	// Re-cache the framebuffer pointer and reset cursor/colour state. Single-buffered
	// again, there is exactly one bottom buffer, so this pointer cannot go stale until
	// some future scene takes the screen over once more.
	consoleInit(GFX_BOTTOM, &s_console);
	printf("\x1b[2J");   // the target's last frame may still be in the buffer
	gfxFlushBuffers();
}

void screenDrawOnTop(void) { C3D_FrameDrawOn(s_top); }

// C20. False here is what makes the skip a skip: the target is never selected, so citro3d
// never marks it used, so C3D_FrameEnd has no display transfer to queue for it. Refusing to
// select an UNCLEARED target is the other half — a caller that drew anyway would be drawing
// on top of the picture already there.
bool screenDrawOnBottom(void)
{
	if (!s_bottom || s_bottomDirty <= 0)
		return false;
	C3D_FrameDrawOn(s_bottom);
	return true;
}

void screenBeginFrame(void)
{
	// C3D_FRAME_SYNCDRAW blocks here until the display is ready. That wait is the
	// frame's idle headroom, not work, so it is timed and handed to the instrument
	// to subtract — otherwise every frame reads as a flat 16.71 ms and the budget
	// becomes unmeasurable.
	const u64 waitStart = svcGetSystemTick();
	C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
	metricsNoteWait(svcGetSystemTick() - waitStart);

	C3D_RenderTargetClear(s_top, C3D_CLEAR_ALL, APSIS_COL_VOID, 0);

	// 7.1. Cleared here rather than by the scene so that the clear happens once, at a
	// known point, before anything is drawn on either screen. It is also the hook C20
	// (7.5) will have to break: "skipped entirely when unchanged" means NOT clearing and
	// NOT redrawing, and a clear buried in a scene's draw would be a second place to
	// remember that.
	//
	// 7.5 broke it, exactly there. The clear is a full-screen GPU memory fill of the bottom
	// target — 320 x 240 x 4 bytes — and it is the single largest thing the skip removes,
	// bigger than the palette's own hundred and fifty vertices. Skipping it is also what
	// makes the skip SAFE rather than merely cheap: a cleared-but-not-redrawn target would
	// transfer a screen of flat haze over the palette.
	if (s_bottom && s_bottomDirty > 0)
		C3D_RenderTargetClear(s_bottom, C3D_CLEAR_ALL, APSIS_COL_VOID_HAZE, 0);

	C3D_FrameDrawOn(s_top);
}

void screenEndFrame(void)
{
	C3D_FrameEnd(0);

	// C20. Counted down HERE and not in screenBeginFrame, because the mark comes from the
	// scene's update, which runs before the frame begins — decrementing at the start would
	// spend one of the two owed redraws on the frame that asked for them.
	//
	// Only counted while there is a bottom target at all: in the flight scene the bottom
	// screen is a text console and there is nothing to skip, so a skip counter ticking there
	// would be reporting a saving that was never made.
	if (s_bottom) {
		if (s_bottomDirty > 0)
			s_bottomDirty--;
		else
			s_bottomSkips++;
	}
}

void screenExit(void)
{
	if (s_bottom) {
		C3D_RenderTargetDelete(s_bottom);
		s_bottom = NULL;
	}
	if (s_top) {
		C3D_RenderTargetDelete(s_top);
		s_top = NULL;
	}

	// Freed here and nowhere else, AFTER the last scene has exited and BEFORE C3D_Fini —
	// the whole point of hoisting it out of the scenes is that nothing can bind it again
	// once it is gone. Process teardown follows immediately, so citro3d's stale
	// __C3D_Context.program pointer never gets a chance to be walked.
	shaderProgramFree(&s_shaderProgram);
	if (s_shaderDvlb) {
		DVLB_Free(s_shaderDvlb);
		s_shaderDvlb = NULL;
	}

	C3D_Fini();
	gfxExit();
}
