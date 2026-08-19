// APSIS — the craft on the SD card. Phase 7.4b.
//
// sim/craftfile.h is the FORMAT — `Craft` to text and back, with no file anywhere near it, so
// every way a save can be malformed is tested on the PC. This is the twenty lines that format
// cannot be: the fopen, the path, and the buffer the text lives in on the way past.
//
// It sits in scene/ rather than sim/ for one reason: `Makefile.host` compiles all of
// `source/sim/*.c` and nothing in `source/scene/`, and a module whose whole content is
// `sdmc:/` I/O cannot be host-tested — it would only ever prove that the PC has a filesystem.
// Keeping it out of sim/ keeps the host suite honest about what it covers.
//
// WHERE THE BUFFER LIVES
//
// `CRAFTFILE_MAX_BYTES` is 12,352 bytes and the 3DS main thread gets a 32 KB stack. A local
// array here would be over a third of it, on a thread that is already several frames deep in
// scene code when the player presses save. It is a file-scope static — .bss, sized once,
// costed once, and shared by the save and the load because they never run on the same frame.
//
// WHAT IS DELIBERATELY NOT HERE
//
// **One slot, one path.** No named saves, no craft list, no overwrite prompt. PLAN.md 7.4 asks
// for save and load; the menu that would make several saves usable is 10.3's, and inventing it
// here would be inventing the UI it needs as well.
//
// **No autosave.** Writing the player's rocket over itself on an event they did not ask for is
// how a save file gets lost. Both directions are on a button press.
//
// 7.4c — WHY THERE ARE TWO WAYS TO DO THE SAME THING
//
// The first device measurement of the blocking save put `work_ms` at 75.350 on a frame that
// otherwise cost 0.494, and did it to the same millisecond on five consecutive presses. The
// probe (-DAPSIS_SAVE_PROBE, sdmc:/apsis/saveprobe.csv) said where it went:
//
//     save  serialise 0.253  mkdir 24.449  fopen 33.428  fwrite 0.067  fclose 16.659
//     load  parse     0.073  mkdir  0      fopen 24.730  fread  3.421  fclose 13.305
//
// Three things follow from those numbers and all three are in this file.
//
// **The mkdir was pure waste.** It ran on every save and always failed, because the directory
// has existed since the first frame of the run wrote frames.csv. It is now only attempted when
// fopen has already failed, which is the only case it was ever for — 24.4 ms off the save for
// nothing given up.
//
// **The rest cannot be shrunk, only moved.** fopen and fclose are single FS-service round trips;
// there is no chunk size to lower and no buffer to grow. 50 ms of them will not fit in a 16.71 ms
// frame however they are arranged, so PLAN.md's "amortised" has to mean a second thread.
//
// **The work is worth moving because the main thread is idle.** It spends 16.2 ms of every
// 16.71 ms frame blocked in gspWaitForVBlank (wait_ms in frames.csv), so a lower-priority worker
// gets the whole save for free without the frame ever noticing.
//
// So: `craftStoreSave`/`craftStoreLoad` still exist and still block, because scene/world.c calls
// the load once during worldInit — before the first frame, where there is no frame to hitch. The
// Begin/Poll pair below is what the editor uses, where a press happens mid-flight.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"
#include "sim/part.h"

// The one save slot. Named .txt because it is text and the player can open it.
#define CRAFTSTORE_PATH "sdmc:/apsis/craft.txt"

// Serialise `c` and write it. Returns false if it did not fit, if the directory or file could
// not be opened, or if the write came up short — in which case the file on the card is left
// as whatever fwrite managed, which is why the load side validates rather than trusts.
bool craftStoreSave(const Craft *c);

// Read the slot back into `c`. Returns false if there is no file, if it is bigger than the
// format's maximum, or if it does not parse — and in every one of those cases `c` is left
// EMPTY by craftFileParse, never half-built.
bool craftStoreLoad(Craft *c, const PartTable *table);

// True if the slot exists and can be opened for reading. Cheap enough to call from a draw
// function; it opens and closes the file without reading it.
bool craftStoreExists(void);

// ---------------------------------------------------------------------------
// 7.4c — the same two operations, off the frame
// ---------------------------------------------------------------------------

// What craftStorePoll has to say. OK and FAILED are each returned EXACTLY ONCE, on the frame the
// worker is reaped; every other frame is IDLE. That is what lets the caller drive a one-shot
// confirmation off the return value without keeping a second copy of the state.
typedef enum {
	CRAFTSTORE_IDLE = 0,   // nothing in flight, or the worker is still going
	CRAFTSTORE_OK,         // the operation finished and succeeded
	CRAFTSTORE_FAILED      // the operation finished and did not
} CraftStoreResult;

// Serialise `c` NOW — 0.25 ms, on the calling thread, because the craft is about to keep being
// edited and the worker cannot be left reading it — then hand the bytes to the worker.
//
// False means it never started: either the craft did not fit the format buffer, or an operation
// was already in flight, or the thread could not be created. A false here is final and there is
// no completion coming, so the caller should report the failure immediately.
bool craftStoreBeginSave(const Craft *c);

// Start reading the slot. Nothing is written to any Craft yet — the worker only fills the
// buffer, and the parse happens on the calling thread inside craftStorePoll, which is where it
// is safe to touch the craft the editor is drawing.
//
// False means it never started, same as above.
bool craftStoreBeginLoad(void);

// Call once a frame. Reaps the worker when it is done and, for a load, parses the buffer into
// `c` — which is why `c` and `table` are needed here and not at Begin time. Both may be NULL if
// the caller only ever saves.
//
// On a failed load `c` is left EMPTY, exactly as with the blocking craftStoreLoad.
CraftStoreResult craftStorePoll(Craft *c, const PartTable *table);

// True between a Begin and the Poll that reaps it. The caller must refuse a second Begin while
// this is true — the two share one buffer.
bool craftStoreBusy(void);

// Block until nothing is in flight. For the scene teardown path only: the worker writes into a
// static in this file and calls into libctru's filesystem, and letting the process exit out from
// under it is how a save file ends up half-written.
void craftStoreWait(void);
