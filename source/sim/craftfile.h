// APSIS — a craft on disk. Phase 7.4.
//
// PLAN.md 7.4 is *"Save / load craft to SD. Amortised or behind a loading screen — never a
// hitch."* This is the format half: `Craft` in, text out, text in, `Craft` out. The SD card
// itself is 7.4b's; nothing here touches a file, which is what lets the whole format be
// tested on the PC where a mangled round trip is a printed diff rather than a rocket that
// loads with its engine on backwards.
//
// WHY TEXT, AND NOT A STRUCT DUMP
//
// `fwrite(&craft, sizeof craft, 1, f)` is one line and it is wrong here. A `Craft` holds a
// `const PartTable *` — a pointer, meaningless in the next process — and `CraftPart.part` is
// an INDEX into that table, so a save written before a part was added to `data/parts.txt`
// would silently load as a different rocket rather than failing. Text names the part by its
// `id`, which is the thing data/parts.txt promises is stable ("unique key, referenced by
// saves and by the editor", sim/part.h:95).
//
// It also survives the struct changing. 7.3 added `CraftPart.stage_link` a few hours before
// this file was written; a binary format would have needed a version bump and a migration
// for that, and would have loaded old saves as garbage if anyone forgot. And a save the
// player can open in a text editor is a save they can fix, which on a handheld with no
// developer console is worth more than the bytes.
//
// The cost is size and parse time. A 96-part craft is about 8 KB of text against 2.7 KB of
// struct, and parsing is a strtod per number instead of a memcpy. 7.4c measures whether that
// costs a frame; PLAN.md's own line says it must not, and the fallback it names is a loading
// screen, not a binary format.
//
// WHAT IS WRITTEN, AND WHY THE OFFSET IS AMONG IT
//
// One line per part: the part id, the parent slot, the offset, the rotation, the group and
// the stage link. The OFFSET is written even though sim/craft.h derives it from attach nodes
// when a part is placed, because a `CraftPart` does not record WHICH nodes it was placed on —
// only where it ended up. Re-deriving would mean guessing the node pair from the geometry,
// which is the "two parts whose hulls happen to touch are not attached" mistake craft.h
// already refuses to make. So the file stores the answer, not the question.
//
// WHAT IS DELIBERATELY NOT HERE
//
// **No name, no thumbnail, no timestamp, no craft list.** PLAN.md asks for save and load,
// singular, and every one of those is a feature the menu work in 10.3 would define properly.
//
// **No fuel state, no position, no velocity.** A `Craft` is what the rocket IS, not what it
// is doing (sim/craft.h). Saving a flight in progress is a different feature and is not in
// Phase 7.

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "sim/craft.h"
#include "sim/part.h"

// The format tag and version, written as the first line and checked on the way back in. It
// is a version rather than a magic number alone because the first thing that will happen to
// this format is a field being added to it.
//
// And that is exactly what happened. VERSION 2 (P18) appends a seventh field to each part
// row — the flip bit, sim/craft.h — so a row is now:
//
//     part <id> <parent> <x> <y> <rot> <group> <stage_link> <flip>
//
// Version 1 rows are still READ, with flip taken as 0, which is what every part in every
// version 1 craft was. They are never written again: the first save after this build
// upgrades the file. An OLDER build handed a version 2 file refuses it by name rather than
// dropping the field, which is the behaviour version 1 already had and the reason the
// number is here at all.
#define CRAFTFILE_MAGIC   "apsis-craft"
#define CRAFTFILE_VERSION 2

// The biggest a serialised craft can be: CRAFT_PART_MAX parts at 128 bytes a line, plus the
// header, plus the terminating NUL. A line is "part " + a 24-byte id + a parent + four numbers
// + two small integers, which is about 90 bytes at the widest values `%.6f` can produce, so
// 128 is the round number above it rather than a guess.
//
// DERIVED from CRAFT_PART_MAX and no longer typed. It was the literal 12352 — 96 x 128 + 64 —
// until 7.6 raised that cap to 160 for the 150-part stress test, and a literal here would have
// meant a craft the editor can build and the format silently cannot hold. That is the one
// shape of bug that only ever shows up on a player's biggest rocket, i.e. the one they most
// mind losing.
//
// ⚠ At the current cap this is 20 KB. It does NOT belong on the stack — the 3DS main thread
// gets 32 KB. Callers on the device should hold it in .bss, and scene/craftstore.c does.
#define CRAFTFILE_MAX_BYTES (CRAFT_PART_MAX * 128 + 64)

// Where a parse gave up and why, in the same shape as sim/part.h's PartParseError, because a
// caller that already knows how to report one should not have to learn a second convention.
typedef struct {
	int  line;        // 1-based; 0 if the failure has no line (e.g. a null buffer)
	char msg[96];
} CraftFileError;

// Serialise `c` into `out`. Returns the number of bytes written, NOT counting the
// terminating NUL, or -1 if the craft did not fit in `cap` or an argument was null.
//
// -1 rather than a truncated write, for the same reason gfx/uidraw.h stops at `max` rather
// than emitting half a quad: a save file that is 90% of a rocket is worse than no save file,
// because it loads.
int craftFileWrite(const Craft *c, char *out, size_t cap);

// Parse `text` into `c`. `table` is the part table the ids are looked up in and is borrowed,
// exactly as craftInit borrows it — it must outlive the craft.
//
// Returns false and fills `err` on: a missing or wrong header, an unknown part id, a
// malformed line, too many parts, or a parent that breaks sim/craft.h's invariant that a
// part's parent is always a LOWER slot index than the part itself. That last one is not
// pedantry — it is what makes every tree walk in the project terminate without a visited
// set, so a file that violates it would hang the game rather than draw a strange rocket.
//
// ON FAILURE THE CRAFT IS LEFT EMPTY, not half-built. A partly-parsed craft would be a rocket
// the player did not design, and it would pass every subsequent validity check.
bool craftFileParse(Craft *c, const PartTable *table,
                    const char *text, size_t len, CraftFileError *err);
