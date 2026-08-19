// APSIS — the world on the SD card. Phase 8.6.
//
// sim/worldsave.h is the FORMAT — a `WorldSave` (plus the `Craft` it travels with) to text and
// back, with no file anywhere near it, so every way a save can be malformed is tested on the
// PC. This is scene/craftstore.h's twenty lines, again, for the bigger struct: the fopen, the
// path, and the buffer the text lives in on the way past.
//
// It sits in scene/ rather than sim/ for craftstore.h's reason: `Makefile.host` compiles all of
// `source/sim/*.c` and nothing in `source/scene/`, and a module whose whole content is `sdmc:/`
// I/O cannot be host-tested — it would only ever prove that the PC has a filesystem. Keeping it
// out of sim/ keeps the host suite honest about what it covers.
//
// WHERE THE BUFFER LIVES
//
// `WORLDSAVE_MAX_BYTES` is about 46 KB (sim/worldsave.h derives the exact figure) and the 3DS
// main thread gets a 32 KB stack — a local array here would not fit on it even once, let alone
// alongside whatever scene/world.c already has live above it. It is a file-scope static — .bss,
// sized once, costed once, and shared by the save and the load because they never run on the
// same frame.
//
// WHY THIS IS SAVE/LOAD/EXISTS/DELETE AND NOT CRAFTSTORE'S FOUR
//
// Same one-slot, one-path shape as craftstore.h, for the same reason: no named saves, no world
// list, no overwrite prompt. The one addition is `worldStoreDelete` — starting a fresh world
// needs a way to discard the old one that is not "save an empty one over it", because an empty
// `WorldSave` is itself a valid, loadable world (see worldSaveClear) and would be indistinguishable
// from a genuine empty run on the next boot.
//
// WHY THE ASYNC HALF IS SAVE-ONLY
//
// craftstore.h has a Begin/Poll pair for BOTH directions, because the craft editor can trigger a
// load mid-session and a 50 ms hitch there is the bug 7.4c was written to fix. The world has no
// such moment: scene/world.c calls `worldStoreLoad` exactly once, inside `worldInit`, before the
// first frame exists — so there is no frame for a load to hitch, and no reason to give it a
// worker thread it would never race against. Saves are the only operation that happens mid-flight
// (the player pressing save while flying), so saves are the only ones that got the Begin/Poll
// treatment.
//
// SYNCHRONISATION, THREAD PRIORITY, AND WHY A ZERO-TIMEOUT JOIN IS WRONG
//
// All identical to craftstore.c's worker and explained there at length, not repeated here: the
// flag the worker raises last, behind a `__dsb()`, and the blocking `threadJoin` that follows
// once that flag is up rather than a poll-with-timeout on the join itself. Read
// scene/craftstore.c's 7.4c comment block for the device measurement that shows why the
// zero-timeout version silently reaps the wrong operation.

#pragma once

#include <stdbool.h>

#include "sim/craft.h"
#include "sim/part.h"
#include "sim/worldsave.h"

// The one save slot. Named .sav rather than craftstore's .txt only because the player is not
// meant to open and hand-edit a world in progress the way a craft design invites; it is still
// plain text underneath.
#define WORLDSTORE_PATH "sdmc:/apsis/world.sav"

// Serialise `w` and `c` and write them. Returns false if the pair did not fit the format, if the
// directory or file could not be opened, or if the write came up short — in which case the file
// on the card is left as whatever fwrite managed, which is why the load side validates rather
// than trusts.
bool worldStoreSave(const WorldSave *w, const Craft *c);

// Read the slot back into `w` and `c`. Returns false if there is no file, if it is bigger than
// the format's maximum, or if it does not parse. On any failure `w` is left ZEROED (worldSaveClear's
// shape) and `c` is left EMPTY — worldSaveParse already guarantees this for every failure that
// happens INSIDE it, and this function relies on that rather than re-deriving it; the one case
// worldSaveParse never sees (no file, or a truncated one that ioRead itself rejects) is handled
// here the same way, by hand, so the guarantee holds on every path out of this function too.
bool worldStoreLoad(WorldSave *w, Craft *c, const PartTable *table);

// True if the slot exists and can be opened for reading. Cheap enough to call from a draw
// function; it opens and closes the file without reading it.
bool worldStoreExists(void);

// Remove the slot. Used to start a fresh world: an empty `WorldSave` is itself a valid save (see
// worldSaveClear), so "start fresh" cannot mean "save an empty one" — that would leave a file on
// the card indistinguishable from a genuinely-empty run that was saved on purpose. Deleting is
// the only unambiguous way to say "there is no world here". Not an error to call this when the
// slot does not already exist; the end state is what the caller wants either way.
void worldStoreDelete(void);

// ---------------------------------------------------------------------------
// 8.6 — saving off the frame; see the header for why loading is not here too
// ---------------------------------------------------------------------------

// What worldStorePoll has to say. OK and FAILED are each returned EXACTLY ONCE, on the frame the
// worker is reaped; every other frame is IDLE. That is what lets the caller drive a one-shot
// confirmation off the return value without keeping a second copy of the state.
typedef enum {
	WORLDSTORE_IDLE = 0,   // nothing in flight, or the worker is still going
	WORLDSTORE_OK,         // the save finished and succeeded
	WORLDSTORE_FAILED      // the save finished and did not
} WorldStoreResult;

// Serialise `w` and `c` NOW — on the calling thread, before the worker exists — because the
// world and the craft it embeds are both still live and being mutated by the flight in progress,
// exactly as craftStoreBeginSave must serialise the craft before handing off. A worker reading
// either while the flight loop is writing them would save a world that never existed on any
// frame.
//
// False means it never started: either the pair did not fit the format buffer, or a save was
// already in flight, or the thread could not be created. A false here is final and there is no
// completion coming, so the caller should report the failure immediately.
bool worldStoreBeginSave(const WorldSave *w, const Craft *c);

// Call once a frame. Reaps the worker when it is done. There is no output parameter here — unlike
// craftStorePoll, which parses a load result into the caller's `Craft`, this poll only ever
// reaps a SAVE, and a save has nothing left to hand back beyond whether it worked.
WorldStoreResult worldStorePoll(void);

// True between a Begin and the Poll that reaps it. The caller must refuse a second Begin while
// this is true — the two share one buffer.
bool worldStoreBusy(void);

// Block until nothing is in flight. For the scene teardown path only: the worker writes into a
// static in this file and calls into libctru's filesystem, and letting the process exit out from
// under it is how a save file ends up half-written.
void worldStoreWait(void);
