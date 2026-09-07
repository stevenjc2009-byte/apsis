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

#pragma once

#include <stdbool.h>

#include "sim/craft.h"
#include "sim/part.h"
#include "sim/worldsave.h"

// The one save slot. Named .sav rather than craftstore's .txt only because the player is not
// meant to open and hand-edit a world in progress the way a craft design invites; it is still
// plain text underneath.
//
// DEAD SINCE v1.1.0, AND THE PATH IT NAMES IS WRONG. Kept only so that anyone who finds it in
// an old diff or an old PLAN.md citation lands here rather than believing it. The four named
// worlds moved the file to `sdmc:/apsis/worlds/wN/world.sav`, built by `slotPath()` in
// worldstore.c from `slotsActive() + 1`; `grep -rn WORLDSTORE_PATH source/ tests/` finds
// nothing but this line. Do not reach for it — the real path depends on the active slot and
// cannot be a compile-time constant any more. `sdmc:/apsis/world.sav` today means only the
// LEGACY pre-slots file that scene/slots.c migrates across on first boot.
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

// P24, wave 7 — MOVE AN UNUSABLE SAVE ASIDE so the next save cannot flatten it.
//
// The bug this exists for: `worldStoreLoad` returns false for two situations that could not be
// more different — there is NO save, and there IS one but it cannot be used (truncated, corrupt,
// or describing a craft whose groups no longer compile). scene/world.c cannot tell them apart
// from one bool, so both fall through to `buildFreshWorld`, and `worldExit`'s unconditional save
// at the end of that session then writes a brand-new pad world straight over the file. One bad
// parse and the player's world is gone permanently, with nothing anywhere having reported a
// problem. Same family as the two remove-before-rename windows fixed in wave 6.
//
// Call this when a load failed AND `worldStoreExists()` said there was something there. The
// slot's `world.sav` becomes `world.sav.bad`, which does three things at once: the fresh
// session's save has an empty slot to land in, the original bytes survive on the card for
// anyone who wants to look at them, and `worldStoreExists()` stops claiming a world is present.
//
// Returns false if the move could not be made — which leaves the file exactly where it was, no
// worse than the old behaviour. Deliberately NOT a gate on saving: preserving aside is strictly
// better than refusing to save, because a bug in THIS function must never be able to stop saves
// working. Only ever one `.bad` per slot; a second unusable save replaces the first, because a
// growing pile of corpses on a 3DS SD card helps nobody.
bool worldStorePreserveUnusable(void);
