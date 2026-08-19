#include "gfx/screen.h"

#include <stdio.h>

#include "debug/metrics.h"

#define DISPLAY_TRANSFER_FLAGS                                                     \
	(GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
	 GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |                                  \
	 GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |                                  \
	 GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

static C3D_RenderTarget *s_top;
static C3D_RenderTarget *s_bottom;   // 7.1 — NULL unless a scene asked for it
static PrintConsole      s_console;

// C20 (7.5). Frames of bottom-screen redraw still owed. Two per change, because the panel
// has two framebuffers — the header has the full argument. It starts at 2 rather than 0 so
// that a scene which never marks anything dirty still gets its first picture up.
#define BOTTOM_REDRAW_FRAMES 2

static int      s_bottomDirty = BOTTOM_REDRAW_FRAMES;
static unsigned s_bottomSkips;

void screenMarkBottomDirty(void) { s_bottomDirty = BOTTOM_REDRAW_FRAMES; }
bool screenBottomDirty(void)     { return s_bottom && s_bottomDirty > 0; }
unsigned screenBottomSkips(void) { return s_bottomSkips; }

C3D_RenderTarget *screenTop(void)    { return s_top; }
C3D_RenderTarget *screenBottom(void) { return s_bottom; }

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
		// console to say so on.
		gfxSetDoubleBuffering(GFX_BOTTOM, false);
		return false;
	}

	C3D_RenderTargetSetOutput(s_bottom, GFX_BOTTOM, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);
	return true;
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
	C3D_Fini();
	gfxExit();
}
