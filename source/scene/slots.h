// APSIS — the four world slots. 13.x.
//
// A WORLD is one named save: a craft design and (once flown) a persistent flight state.
// There are four, at sdmc:/apsis/worlds/w1..w4/, each directory holding craft.txt,
// world.sav and name.txt. The ACTIVE slot is what scene/craftstore.c and scene/
// worldstore.c read and write; the title screen picks it before either scene runs.
//
// One-time migration: a pre-slots install kept one craft.txt and one world.sat directly
// under sdmc:/apsis. The first call to slotsAny() moves them into w1 rather than letting
// a player's existing rocket vanish behind the new layout.

#pragma once

#include <stdbool.h>
#include <stddef.h>

#define SLOT_COUNT 4

// Point both stores at `slot` (0-based). Called by the title before handing control to
// the editor or the flight scene; the default after boot is slot 0.
void slotsSetActive(int slot);
int  slotsActive(void);

// True if the slot has been USED — named, flown, or saved into. A slot the player named
// and then left without saving a craft is still theirs and still shows its name.
// Opens and closes the files without reading them, so it is cheap enough for a draw loop.
bool slotsExists(int slot);

// The slot's display name into `out` ("" when unnamed). `len` is out's size.
void slotsName(int slot, char *out, size_t len);

// Create the slot's directory and write its name. False if the directory could not be
// made or the name not written.
bool slotsCreate(int slot, const char *name);

// Ensure sdmc:/apsis, its worlds/ parent and the ACTIVE slot's directory all exist
// (mkdir on 3DS is single-level, so every level needs its own call). Slow-path only:
// slot creation, legacy migration and the stores' fopen-failure retries.
void slotsEnsureDir(int slot);

// Remove everything the slot owns: craft, flight state, name. The directory itself is
// left (an empty directory costs nothing and rmdir on 3DS is fussier than it is worth).
bool slotsDelete(int slot);

// The legacy one-save layout moved into slot 0, if it exists and slot 0 is empty.
// Called once from the title's init; harmless every time after that.
void slotsMigrateLegacy(void);
