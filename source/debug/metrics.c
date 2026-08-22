#include "debug/metrics.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include <citro3d.h>

#include "gfx/screen.h"

// Frames between console refreshes. The console is a glyph blit into VRAM; doing it
// 60 times a second would measurably distort the very numbers being read.
#define METRICS_WINDOW 30

// Gates the fragmentation probe in metricsMemory's largest-block figure (9.4). The
// probe works by actually calling linearAlloc/linearFree, which is itself a
// perturbation of the heap it is measuring, so this is a single switch to turn it
// off if it is ever found to cost anything on hardware.
#define METRICS_FRAG_PROBE 1

// The probe is rate-limited to firing this rarely (in frames), not on every
// METRICS_WINDOW refresh, for the same reason: it allocates, so the less often it
// runs, the less it is part of the story it is telling.
#define FRAG_PROBE_INTERVAL_FRAMES 60

// Top-left row of the readout on the bottom-screen console (40x30 cells).
#define METRICS_ROW 3

// Rolling work-time graph: one column per frame, newest on the right.
//
// The whole readout is kept inside rows 3..18 and columns 2..34, and HIST_COLS is
// 30 rather than 36 so the graph ends by column 32.
//
// The reason this box exists is NOT that the emulator crops the screen — that was
// the wrong diagnosis on 2026-08-18. The screenshots were cropped because
// tools/capture.ps1 ran DPI-unaware on a 125%-scaled display; the emulator was
// showing all 30 rows the whole time. The capture is fixed and the full console is
// now visible.
//
// The box is kept anyway, because it is right on its own merits: this is a
// handheld, the reader is looking at a 3.0-inch 320x240 panel, and a readout that
// needs the bottom third of the screen to be legible is a bad readout. Sixteen
// dense rows is plenty. Do not spread it back out.
#define SPARK_ROW  12
#define HIST_COLS  30
#define HIST_ROWS  3

// The vsync period. A frame whose wall time lands near double this missed a vsync
// and the player saw a stutter, which is the failure this whole project is designed
// to avoid; the threshold sits between the two so noise cannot trip it.
#define FRAME_MS   16.71f
#define DROP_MS    25.0f

// Design target from PLAN.md: leave 3.7 ms of the 16.71 ms frame spare, because the
// dips come from the p99 frame, not the mean.
#define BUDGET_MS  13.0f

// Rows are flushed to the SD card at this interval so a killed run still leaves
// usable data.
#define LOG_FLUSH_FRAMES 60

// A GPU time that has not changed in this many refreshes is assumed to be an
// emulator constant rather than a measurement.
#define GPU_STUCK_LIMIT 6

static u64 s_lastTick;

// Accumulated over the current window.
static u32 s_frames;
static u64 s_windowTicks;
static u64 s_windowWorkTicks;
static float s_worstMs;
static float s_worstWorkMs;

// Per-frame, reset by metricsBeginFrame.
static unsigned s_draws;
static unsigned s_verts;
static unsigned s_pixels;
static u64      s_waitTicks;

// Per-layer verts/pixels, accumulated across the WHOLE refresh window rather than
// reset every frame like s_verts/s_pixels above — a single frame is too noisy to
// attribute overdraw to, so these are summed for METRICS_WINDOW frames and then
// turned into a mean at the same point the rest of the readout latches.
static unsigned s_layerPixelsWindow[MET_LAYER_COUNT];
static unsigned s_layerVertsWindow[MET_LAYER_COUNT];

// Latched at each refresh — the mean pixels/verts per frame that
// metricsLayerPixels()/metricsLayerVerts() hand back.
static unsigned s_layerPixelsShown[MET_LAYER_COUNT];
static unsigned s_layerVertsShown[MET_LAYER_COUNT];

static const char *const s_layerNames[MET_LAYER_COUNT] = {
	[MET_LAYER_STARS]   = "stars",
	[MET_LAYER_ATMO]    = "atmo",
	[MET_LAYER_TERRAIN] = "terrain",
	[MET_LAYER_MAP]     = "map",
	[MET_LAYER_TRAJ]    = "traj",
	[MET_LAYER_PARTS]   = "parts",
	[MET_LAYER_PLUMES]  = "plumes",
	[MET_LAYER_HEAT]    = "heat",
	[MET_LAYER_UI]      = "ui",
	[MET_LAYER_OTHER]   = "other",
};

// Latched at each refresh — what metricsPrint actually shows.
static float    s_fps;
static float    s_meanMs;
static float    s_workMs;
static float    s_shownWorstWorkMs;
static float    s_shownWorstMs;
static float    s_cpuMs;
static float    s_gpuMs;
static float    s_cmdPct;
static u32      s_linearFree;
static u32      s_vramFree;
static unsigned s_shownDraws;
static unsigned s_shownVerts;
static float    s_overdraw;

// 9.4 memory audit. The two *Total figures are the CAPACITIES the "used" numbers are
// subtracted from — envGetLinearHeapSize() and OS_VRAM_SIZE — held as statics only so the
// CSV can print what it measured against. See metricsSampleMemory for the two wrong
// versions this replaced.
static u32  s_linearBaselineFree;
static u32  s_vramBaselineFree;
static u32  s_linearUsed;
static u32  s_linearPeak;
static u32  s_vramUsed;
static u32  s_vramPeak;

// Fragmentation proxy (largest block linearAlloc can currently hand back) and the
// frame budget that rate-limits the probe that finds it. Kept even when
// METRICS_FRAG_PROBE is 0 so metricsMemory() always has a defined (zero) value to
// report rather than an uninitialised one.
static u32 s_largestLinearBlock;
#if METRICS_FRAG_PROBE
static u32 s_fragProbeCounter;
#endif

// GPU-timer trust tracking.
static float s_gpuPrev;
static u32   s_gpuStuck;
static bool  s_gpuSuspect;
static bool  s_haveGpuPrev;

static bool s_dirty;

// Rolling history of per-frame work time, oldest at s_histHead.
static float s_hist[HIST_COLS];
static int   s_histHead;

// Whole-session tallies. Unlike everything above these are never reset, because the
// question "did it ever stutter" is a session question, not a 30-frame one.
static u32 s_totalFrames;
static u32 s_dropped;

static FILE *s_log;
static u32   s_logRows;

// The per-layer overdraw CSV (9.3). This is verification apparatus for a single
// audit pass, not something a shipping build should carry, so it only exists at all
// under APSIS_OVERDRAW_PROBE — in the plain build there is no symbol here.
#ifdef APSIS_OVERDRAW_PROBE
static FILE *s_overdrawLog;
#endif

#ifdef APSIS_MEMRED_PROBE
// 9.4's red check. Every other proof that the memory audit works is arithmetic — free plus
// used equals total, which would hold just as neatly if linearSpaceFree() were a constant.
// This makes the meter GO RED on demand: it takes a known 1 MiB out of the linear heap and
// nothing else changes, so linear_used must read exactly MEMRED_BYTES more than the plain
// build's figure for the same run. If it does not move, the audit is measuring a constant
// and every number in it is worthless.
#define MEMRED_BYTES (1024u * 1024u)
static void *s_memRedBlock;
#endif

void metricsInit(void)
{
#ifdef APSIS_MEMRED_PROBE
	if (!s_memRedBlock)
		s_memRedBlock = linearAlloc(MEMRED_BYTES);
#endif
	s_lastTick        = svcGetSystemTick();
	s_frames          = 0;
	s_windowTicks     = 0;
	s_windowWorkTicks = 0;
	s_worstMs         = 0.0f;
	s_worstWorkMs     = 0.0f;
	s_waitTicks   = 0;
	s_totalFrames = 0;
	s_dropped     = 0;
	s_histHead    = 0;
	memset(s_hist, 0, sizeof(s_hist));
	s_gpuStuck    = 0;
	s_gpuSuspect  = false;
	s_haveGpuPrev = false;
	s_dirty       = false;

	memset(s_layerPixelsWindow, 0, sizeof(s_layerPixelsWindow));
	memset(s_layerVertsWindow,  0, sizeof(s_layerVertsWindow));
	memset(s_layerPixelsShown,  0, sizeof(s_layerPixelsShown));
	memset(s_layerVertsShown,   0, sizeof(s_layerVertsShown));

	// Only the PEAKS are cleared here, and only because a peak is a per-session figure.
	// There is nothing to arm: "used" is total-minus-free, read fresh every refresh
	// against a capacity the OS reports, so a scene switch cannot corrupt it.
	s_linearUsed         = 0;
	s_linearPeak         = 0;
	s_vramUsed           = 0;
	s_vramPeak           = 0;
	s_largestLinearBlock = 0;
#if METRICS_FRAG_PROBE
	s_fragProbeCounter   = 0;
#endif
}

void metricsBeginFrame(void)
{
	s_draws     = 0;
	s_verts     = 0;
	s_pixels    = 0;
	s_waitTicks = 0;
}

void metricsNoteWait(u64 ticks)
{
	s_waitTicks += ticks;
}

void metricsCountDrawLayer(MetricsLayer layer, unsigned verts, unsigned pixels)
{
	// A bad enum value (e.g. a stray cast) is filed as "other" rather than indexing
	// out of the layer arrays — the whole point of this instrument is to never be
	// the thing that crashes the frame it is measuring.
	if (layer >= MET_LAYER_COUNT)
		layer = MET_LAYER_OTHER;

	s_draws++;
	s_verts  += verts;
	s_pixels += pixels;

	s_layerVertsWindow[layer]  += verts;
	s_layerPixelsWindow[layer] += pixels;
}

// Thin wrapper kept for every pre-existing call site (editor.c, spike.c, world.c):
// it attributes to MET_LAYER_OTHER so nothing has to change at the call sites and
// the totals it feeds (s_draws/s_verts/s_pixels, and the top-line overdraw factor)
// keep working exactly as before.
void metricsCountDraw(unsigned verts, unsigned pixels)
{
	metricsCountDrawLayer(MET_LAYER_OTHER, verts, pixels);
}

unsigned metricsLayerPixels(MetricsLayer layer)
{
	if (layer >= MET_LAYER_COUNT)
		return 0;
	return s_layerPixelsShown[layer];
}

unsigned metricsLayerVerts(MetricsLayer layer)
{
	if (layer >= MET_LAYER_COUNT)
		return 0;
	return s_layerVertsShown[layer];
}

// The latched window means, handed to draw sites outside the console. Read-only
// views over exactly what metricsPrint prints — no second accumulation to keep
// in step, so the overlay and the readout can never disagree.
float metricsFps(void)     { return s_fps; }
float metricsFrameMs(void) { return s_meanMs; }
float metricsWorkMs(void)  { return s_workMs; }

const char *metricsLayerName(MetricsLayer layer)
{
	if (layer >= MET_LAYER_COUNT)
		return "?";
	return s_layerNames[layer];
}

#if METRICS_FRAG_PROBE
// Binary-searches for the largest block linearAlloc can actually hand back right
// now, in at most 12 probes. This is a real allocation each try (freed immediately),
// which is itself a perturbation of the heap being measured — that is why the caller
// rate-limits this to once every FRAG_PROBE_INTERVAL_FRAMES rather than every
// refresh, and why the search is capped at 12 tries instead of run to exact bytes.
static u32 probeLargestLinearBlock(u32 free)
{
	if (free == 0)
		return 0;

	u32 lo = 0, hi = free, best = 0;
	for (int tries = 0; tries < 12 && lo <= hi; tries++) {
		const u32 mid = lo + (hi - lo) / 2;
		if (mid == 0)
			break;

		void *p = linearAlloc(mid);
		if (p) {
			linearFree(p);
			best = mid;
			lo = mid + 1;
		} else if (mid == 0) {
			break;
		} else {
			hi = mid - 1;
		}
	}
	return best;
}
#endif

// Samples linear-heap and VRAM usage for the 9.4 memory audit. Called once per
// refresh window, the same cadence as every other latched figure in this file.
//
// "Used" is TOTAL MINUS FREE, against the real capacities — envGetLinearHeapSize() and
// OS_VRAM_SIZE — not a subtraction against a sampled baseline. Two measured failures got
// it here, both of which reported a confident zero:
//
//   1. Baseline taken at the first refresh. By then C3D, the atlas and every VBO had
//      already been allocated, so "used" meant "grown since init" and a game that
//      allocates up front and nothing afterwards grows by nothing. Run B2, 3,810 frames:
//      linear_used 0, linear_peak 0, vram_used 0, vram_peak 0.
//   2. Baseline taken at the very top of main(), before screenInit. Worse: libctru's
//      linear allocator has no free list until the first linearAlloc, so linearSpaceFree()
//      returns 0 there. Measured, Run Mem3: lin_origin 0, vram_origin 0, against a
//      linear_free of 30,974,720 — every "used" clamped back to zero by the guard.
//
// The lesson is the one in the loop rule: a zero that agrees with the hoped-for answer is
// exactly the reading that has to be red-checked. The raw `linear_free` / `vram_free`
// columns stay in the CSV so a future zero can be told apart from a broken origin in one
// glance.
static void metricsSampleMemory(void)
{
	const u32 curLinearFree = linearSpaceFree();
	const u32 curVramFree   = vramSpaceFree();
	const u32 linearTotal   = envGetLinearHeapSize();

	s_linearUsed = (curLinearFree <= linearTotal) ? (linearTotal - curLinearFree) : 0;
	if (s_linearUsed > s_linearPeak)
		s_linearPeak = s_linearUsed;

	s_vramUsed = (curVramFree <= (u32)OS_VRAM_SIZE)
	           ? ((u32)OS_VRAM_SIZE - curVramFree) : 0;
	if (s_vramUsed > s_vramPeak)
		s_vramPeak = s_vramUsed;

	// Kept so the CSV can state what the subtraction was against.
	s_linearBaselineFree = linearTotal;
	s_vramBaselineFree   = (u32)OS_VRAM_SIZE;

	s_linearFree = curLinearFree;
	s_vramFree   = curVramFree;

#if METRICS_FRAG_PROBE
	s_fragProbeCounter += s_frames;
	if (s_fragProbeCounter >= FRAG_PROBE_INTERVAL_FRAMES) {
		s_fragProbeCounter = 0;
		s_largestLinearBlock = probeLargestLinearBlock(curLinearFree);
	}
#endif
}

#ifdef APSIS_OVERDRAW_PROBE
// One row per refresh window: frame number, then each layer's mean pixels/frame
// (metricsLayerName order), then a total column. Opened lazily so a build that
// links this in but never calls metricsEndFrame enough to reach a refresh does not
// leave a header-only file behind for no reason.
static void overdrawLogWrite(void)
{
	if (!s_overdrawLog) {
		mkdir("sdmc:/apsis", 0777);
		s_overdrawLog = fopen("sdmc:/apsis/overdraw.csv", "w");
		if (!s_overdrawLog)
			return;

		fprintf(s_overdrawLog, "frame");
		for (int layer = 0; layer < MET_LAYER_COUNT; layer++)
			fprintf(s_overdrawLog, ",%s", metricsLayerName((MetricsLayer)layer));
		fprintf(s_overdrawLog, ",total\n");
	}

	fprintf(s_overdrawLog, "%lu", (unsigned long)s_totalFrames);
	unsigned total = 0;
	for (int layer = 0; layer < MET_LAYER_COUNT; layer++) {
		fprintf(s_overdrawLog, ",%u", s_layerPixelsShown[layer]);
		total += s_layerPixelsShown[layer];
	}
	fprintf(s_overdrawLog, ",%u\n", total);

	// This is an audit run, not a long play session — flushing every row costs
	// nothing worth caring about and means a killed run does not lose its tail.
	fflush(s_overdrawLog);
}
#endif

void metricsEndFrame(void)
{
	const u64 now = svcGetSystemTick();
	const u64 dt  = now - s_lastTick;
	s_lastTick = now;

	// Everything the frame did that was not waiting for the display.
	const u64 workTicks = (dt > s_waitTicks) ? (dt - s_waitTicks) : 0;

	const double ms     = (double)dt / CPU_TICKS_PER_MSEC;
	const double workMs = (double)workTicks / CPU_TICKS_PER_MSEC;
	if (ms > (double)s_worstMs)
		s_worstMs = (float)ms;
	if (workMs > (double)s_worstWorkMs)
		s_worstWorkMs = (float)workMs;

	s_windowTicks     += dt;
	s_windowWorkTicks += workTicks;
	s_frames++;

	s_totalFrames++;
	if (ms > (double)DROP_MS)
		s_dropped++;

	s_hist[s_histHead] = (float)workMs;
	s_histHead = (s_histHead + 1) % HIST_COLS;

	if (s_log) {
		// The five memory columns only change on a refresh tick (metricsMemory's
		// samples are latched below, once every METRICS_WINDOW frames), so most rows
		// repeat the same five numbers. That is correct, not a bug: it keeps every
		// row the same shape so nothing that parses this file by column position
		// breaks, and a spreadsheet can still plot memory against any other column
		// without a join.
		fprintf(s_log,
		        "%lu,%.3f,%.3f,%.3f,%.3f,%.3f,%u,%u,%u,"
		        "%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu,%lu\n",
		        (unsigned long)s_totalFrames, ms, workMs,
		        (double)s_waitTicks / CPU_TICKS_PER_MSEC,
		        (double)C3D_GetProcessingTime(), (double)C3D_GetDrawingTime(),
		        s_draws, s_verts, s_pixels,
		        (unsigned long)s_linearUsed, (unsigned long)s_linearPeak,
		        (unsigned long)s_vramUsed, (unsigned long)s_vramPeak,
		        (unsigned long)s_largestLinearBlock,
		        // 9.4. The RAW free figures as well as the derived ones. The derived
		        // columns are a subtraction against an origin, and a subtraction that
		        // comes out zero cannot tell "nothing is allocated" apart from "the
		        // origin is wrong" — which is exactly the failure the first attempt at
		        // this audit hit. With the raw numbers in the file the two are one
		        // glance apart.
		        (unsigned long)s_linearFree, (unsigned long)s_vramFree,
		        // And the capacities themselves, so the file states what the subtraction
		        // was against instead of asking the reader to trust it.
		        (unsigned long)s_linearBaselineFree,
		        (unsigned long)s_vramBaselineFree);
		if (++s_logRows >= LOG_FLUSH_FRAMES) {
			s_logRows = 0;
			fflush(s_log);
		}
	}

	if (s_frames < METRICS_WINDOW)
		return;

	const double totalMs = (double)s_windowTicks / CPU_TICKS_PER_MSEC;

	const double totalWorkMs = (double)s_windowWorkTicks / CPU_TICKS_PER_MSEC;

	s_fps              = (float)(1000.0 * (double)s_frames / totalMs);
	s_meanMs           = (float)(totalMs / (double)s_frames);
	s_workMs           = (float)(totalWorkMs / (double)s_frames);
	s_shownWorstMs     = s_worstMs;
	s_shownWorstWorkMs = s_worstWorkMs;

	s_cpuMs      = C3D_GetProcessingTime();
	s_gpuMs      = C3D_GetDrawingTime();
	s_cmdPct     = C3D_GetCmdBufUsage() * 100.0f;
	s_linearFree = linearSpaceFree();

	s_shownDraws = s_draws;
	s_shownVerts = s_verts;
	s_overdraw   = (float)s_pixels / (float)(APSIS_TOP_W * APSIS_TOP_H);

	// Turn this window's per-layer accumulation into a mean-per-frame and reset it
	// for the next window, the same treatment s_meanMs etc. get above.
	for (int layer = 0; layer < MET_LAYER_COUNT; layer++) {
		s_layerPixelsShown[layer] = s_layerPixelsWindow[layer] / s_frames;
		s_layerVertsShown[layer]  = s_layerVertsWindow[layer]  / s_frames;
		s_layerPixelsWindow[layer] = 0;
		s_layerVertsWindow[layer]  = 0;
	}
#ifdef APSIS_OVERDRAW_PROBE
	overdrawLogWrite();
#endif

	metricsSampleMemory();

	// Bit-identical comparison is deliberate: the question is not "is the GPU time
	// about the same", it is "is this a real measurement or a hardcoded constant".
	if (s_haveGpuPrev && s_gpuMs == s_gpuPrev) {
		if (++s_gpuStuck >= GPU_STUCK_LIMIT)
			s_gpuSuspect = true;
	} else {
		s_gpuStuck   = 0;
		s_gpuSuspect = false;
	}
	s_gpuPrev     = s_gpuMs;
	s_haveGpuPrev = true;

	s_frames          = 0;
	s_windowTicks     = 0;
	s_windowWorkTicks = 0;
	s_worstMs         = 0.0f;
	s_worstWorkMs     = 0.0f;
	s_dirty           = true;
}

// The graph is the point of 0.5: an average hides the one frame in three hundred
// that stutters, and that frame is the only one the player notices. Newest column on
// the right, scaled 0..16.71 ms, coloured green under the 13 ms target, yellow in the
// reserve, red once the frame is gone.
static void drawSpark(void)
{
	printf("\x1b[%d;2H work ms 0-16.71 last %2d frames", SPARK_ROW - 1,
	       HIST_COLS);

	for (int row = 0; row < HIST_ROWS; row++) {
		// Top row is the highest band, so it lights up last.
		const int band = HIST_ROWS - row;

		printf("\x1b[%d;3H", SPARK_ROW + row);

		int cur = -1;
		for (int c = 0; c < HIST_COLS; c++) {
			const float v = s_hist[(s_histHead + c) % HIST_COLS];

			int cells = (int)((v / FRAME_MS) * (float)HIST_ROWS + 0.999f);
			if (cells > HIST_ROWS)
				cells = HIST_ROWS;

			if (cells < band) {
				putchar(' ');
				continue;
			}

			const int colour = (v > FRAME_MS)  ? 31    // red   — frame missed
			                 : (v > BUDGET_MS) ? 33    // yellow — into the reserve
			                                   : 32;   // green  — inside target
			if (colour != cur) {
				printf("\x1b[%dm", colour);
				cur = colour;
			}
			putchar('#');
		}
		printf("\x1b[0m");
	}
}

void metricsPrint(void)
{
	if (!s_dirty)
		return;
	s_dirty = false;

	const int r = METRICS_ROW;

	printf("\x1b[%d;2H fps  %6.2f  frame %6.2f ms", r + 0,
	       (double)s_fps, (double)s_meanMs);
	printf("\x1b[%d;2H work %6.2f  worst %6.2f ms", r + 1,
	       (double)s_workMs, (double)s_shownWorstWorkMs);
	printf("\x1b[%d;2H budget 13.00 of 16.71 %-5s", r + 2,
	       (s_shownWorstWorkMs > 16.71f)  ? "OVER"
	       : (s_shownWorstWorkMs > 13.0f) ? "TIGHT"
	                                      : "ok");
	// cmdlist and gpu share a row, as do cmdbuf and linear: two rows were the
	// price of getting the graph and the help text back inside the visible box.
	printf("\x1b[%d;2H cmdlist %5.2f gpu %5.2f %-6s", r + 3, (double)s_cpuMs,
	       (double)s_gpuMs, s_gpuSuspect ? "CONST?" : "      ");
	// 9.4. These two rows carry the memory audit, and they do it by REPLACING the single
	// "linear free" figure rather than by claiming a new row: there is no free row left.
	// Rows 3..10 are this readout, row 11 is drawSpark's caption, 12..14 are the graph
	// itself, and 15..30 belong to the scene's own HUD, which is full. The quantity that
	// was there — linear FREE — is the least useful of the four now available, because the
	// 64 MB budget is a statement about peak USED; free is still one subtraction away in
	// the CSV, which carries all five figures every frame.
	//
	// `f` is the fragmentation proxy: largest allocatable linear block over free. It sits
	// at 1.00 on a clean heap and falls as the heap breaks up, so a soak that ends at 0.4
	// has fragmented even if `lin` never moved. VRAM PEAK is the one figure that does not
	// fit here and lives in the CSV alone.
	printf("\x1b[%d;2H cmdbuf%4.1f%% lin%4luK pk%4luK f%.2f", r + 4, (double)s_cmdPct,
	       (unsigned long)(s_linearUsed / 1024u),
	       (unsigned long)(s_linearPeak / 1024u),
	       (s_linearFree > 0u)
	           ? (double)s_largestLinearBlock / (double)s_linearFree
	           : 0.0);
	printf("\x1b[%d;2H draws %5u verts %6u vram%4luK", r + 5, s_shownDraws,
	       s_shownVerts, (unsigned long)(s_vramUsed / 1024u));
	printf("\x1b[%d;2H overdraw %5.2f x top screen", r + 6,
	       (double)s_overdraw);
	printf("\x1b[%d;2H dropped %5lu of %7lu %s", r + 7,
	       (unsigned long)s_dropped, (unsigned long)s_totalFrames,
	       s_log ? "CSV" : "   ");

	drawSpark();
}

void metricsMemory(unsigned *linear_used, unsigned *linear_peak,
                    unsigned *vram_used, unsigned *vram_peak,
                    unsigned *largest_linear_block)
{
	if (linear_used)
		*linear_used = s_linearUsed;
	if (linear_peak)
		*linear_peak = s_linearPeak;
	if (vram_used)
		*vram_used = s_vramUsed;
	if (vram_peak)
		*vram_peak = s_vramPeak;
	if (largest_linear_block)
		*largest_linear_block = s_largestLinearBlock;
}

bool metricsLogOpen(const char *path)
{
	if (s_log)
		return true;

	// The directory is created unconditionally; an existing one is not an error.
	mkdir("sdmc:/apsis", 0777);

	s_log = fopen(path, "w");
	if (!s_log)
		return false;

	// The five memory columns are appended at the end rather than interleaved, so
	// anything that already parses this file by position (column index, not name)
	// keeps working unchanged.
	fprintf(s_log, "frame,wall_ms,work_ms,wait_ms,cmdlist_ms,gpu_ms,"
	               "draws,verts,pixels,"
	               "linear_used,linear_peak,vram_used,vram_peak,frag_block,"
	               "linear_free,vram_free,lin_total,vram_total\n");
	fflush(s_log);
	s_logRows = 0;
	return true;
}

bool metricsLogging(void)
{
	return s_log != NULL;
}

void metricsLogClose(void)
{
	if (s_log) {
		fclose(s_log);
		s_log = NULL;
	}

#ifdef APSIS_OVERDRAW_PROBE
	// The overdraw CSV shares frames.csv's lifetime rather than getting its own
	// close call, since both exist only for the duration of one audit run. Checked
	// independently of s_log above so it still closes even if overdraw.csv was the
	// only log open.
	if (s_overdrawLog) {
		fclose(s_overdrawLog);
		s_overdrawLog = NULL;
	}
#endif
}

void metricsBurn(float ms)
{
	const u64 target = (u64)((double)ms * CPU_TICKS_PER_MSEC);
	const u64 start  = svcGetSystemTick();

	// svcGetSystemTick is an opaque call, so this cannot be optimised away.
	while (svcGetSystemTick() - start < target)
		;
}
