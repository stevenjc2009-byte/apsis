// APSIS — the instrument.
//
// This project's entire thesis is a frame-time budget: 16.71 ms at 59.83 Hz on one
// 268 MHz ARM11 core, with a design target of 13.0 ms so that the p99 frame still
// makes vsync. Every performance claim in the plan is a guess until this file
// exists, which is why it is built before any gameplay.
//
// Usage per frame:
//     metricsBeginFrame();
//     ... draw, each draw site calling metricsCountDraw() ...
//     metricsEndFrame();      // after C3D_FrameEnd — that is when C3D's timers update
//     metricsPrint();         // cheap; only touches the console on a refresh tick
//
// ⚠ GPU milliseconds are only real on hardware. Azahar does not emulate the PICA200
// drawing timer and returns a constant, so metricsPrint flags a GPU figure that has
// not moved while the workload has. Never quote an emulator GPU number.
//
// C3D_GetProcessingTime() covers only what happens between C3D_FrameBegin and
// C3D_FrameEnd. Measured 2026-08-17 in Azahar: 0.02 ms with one draw call, 0.16 ms
// with nine, 8.03 ms with an 8 ms busy-wait inside the frame. It is a real CPU
// figure, but a partial one — anything done outside the render frame (physics,
// input, save I/O) is invisible to it, which is why "work" below exists.

#pragma once

#include <3ds.h>
#include <stdbool.h>

void metricsInit(void);

// Clears the per-frame draw-call / vertex / fill counters.
void metricsBeginFrame(void);

// Reports how many ticks the frame spent blocked in C3D_FrameBegin waiting for
// vsync. Called by screen.c, which is the only place that knows where the block is.
//
// This is what makes the "work" figure honest. Wall frame time is pinned to 16.71 ms
// by vsync whatever we do, so it cannot show headroom; work = wall - wait is the
// number the 13.0 ms design target is actually about.
void metricsNoteWait(u64 ticks);

// Which screen layer a draw belongs to. This is what makes the overdraw factor
// (culling ledger item C21) attributable instead of a single mystery number: 9.3
// asks to "drive the overdraw factor down layer by layer", which is only possible
// once each draw says which layer it is.
typedef enum {
	MET_LAYER_STARS,
	MET_LAYER_ATMO,
	MET_LAYER_TERRAIN,
	MET_LAYER_MAP,
	MET_LAYER_TRAJ,
	MET_LAYER_PARTS,
	MET_LAYER_PLUMES,
	MET_LAYER_HEAT,
	MET_LAYER_UI,
	MET_LAYER_OTHER,
	MET_LAYER_COUNT
} MetricsLayer;

// Every draw site reports itself. `pixels` is the estimated covered fragment count
// for the primitive — it feeds the overdraw factor (culling ledger item C21), which
// is the number that matters on this GPU because citro2d has no depth buffer and
// alpha fill, not part count, is what kills the frame.
//
// This is the attributed form: it also files the draw under `layer` so the overdraw
// factor can be broken down per layer instead of lumped into one total.
void metricsCountDrawLayer(MetricsLayer layer, unsigned verts, unsigned pixels);

// Unattributed draw counting, kept for every call site that predates layer
// attribution (editor.c, spike.c, world.c). It is a thin wrapper over
// metricsCountDrawLayer() that files everything under MET_LAYER_OTHER, so existing
// callers keep compiling and keep counting exactly as before — they just show up in
// the "other" bucket until someone moves them to the attributed call.
void metricsCountDraw(unsigned verts, unsigned pixels);

// Mean pixels/verts per frame for one layer, averaged over the same refresh window
// (METRICS_WINDOW frames) as the rest of the readout — a single frame is too noisy
// to attribute overdraw to, the same reason the top-level figures are windowed.
unsigned metricsLayerPixels(MetricsLayer layer);
unsigned metricsLayerVerts(MetricsLayer layer);

// The three top-line figures of the readout — fps, mean wall frame ms and mean
// work ms — for draw sites that want the numbers WITHOUT the bottom-screen
// console (the in-flight overlay). They are the same latched window means
// metricsPrint shows, refreshed once per METRICS_WINDOW frames: a per-frame
// figure would both flicker unreadably and make the instrument cost part of
// what it measures.
float metricsFps(void);
float metricsFrameMs(void);
float metricsWorkMs(void);

// Lower-case layer name for console/CSV headers, e.g. "terrain".
const char *metricsLayerName(MetricsLayer layer);

// Samples the wall clock and C3D's timers. Call after C3D_FrameEnd.
void metricsEndFrame(void);

// Renders the readout to the bottom-screen console. Rate-limited internally so the
// instrument does not become the thing it is measuring.
void metricsPrint(void);

// Busy-waits for `ms` of real time. Verification apparatus only — it exists so that
// "CPU ms rises under load" can be proven rather than assumed.
void metricsBurn(float ms);

// 9.4's memory audit: peak linear heap and peak VRAM, against the Old-3DS 64 MB /
// 6 MB budgets, plus a fragmentation proxy. All figures are bytes; any pointer may
// be NULL for the ones the caller does not need.
//
// linearSpaceFree()/vramSpaceFree() only ever report FREE space, and free alone
// cannot show a leak — a heap that grows and shrinks back to the same free figure
// every frame looks identical to one that never allocated anything. So the first
// sample taken after init is kept as the baseline total, and everything after that
// is reported as used = baseline_free - free, with peak = the session maximum of
// that. Peak used, not free, is the number the 64 MB / 6 MB budgets are actually
// about — a budget is exceeded by what got allocated, not by what is left over.
//
// `largest_linear_block` is the fragmentation proxy: the biggest single block that
// linearAlloc can actually hand back right now, found by probing (see metrics.c,
// gated behind METRICS_FRAG_PROBE). largest_linear_block / linear free is the ratio
// that matters — a session that ends at 0.4 has fragmented even though free space
// itself never dropped.
void metricsMemory(unsigned *linear_used, unsigned *linear_peak,
                    unsigned *vram_used, unsigned *vram_peak,
                    unsigned *largest_linear_block);

// Per-frame CSV on the SD card. This is what lets two builds be compared with a
// number instead of an opinion: a spreadsheet of every frame, not a on-screen
// average that hides the tail.
//
// Rows never touch the SD card from the render path: each frame memcpy's one
// formatted row into an in-memory ring, and a worker thread — created per
// flush, craftstore.c's save-worker pattern — writes it out roughly every 10 s
// of samples. A run killed outright therefore leaves at most ~10 s of rows
// behind; metricsLogClose joins any in-flight flush and drains the ring before
// closing, so a clean exit loses nothing. The CSV format is byte-identical to
// the pre-worker logger's (tools/frame_stats.py parses it by column).
bool metricsLogOpen(const char *path);
void metricsLogClose(void);
bool metricsLogging(void);
