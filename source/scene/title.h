// APSIS — the title screen (Phase 10.3).
//
// WHAT IT IS
//
// The first thing the game shows: the wordmark, the subtitle, and three choices —
// FLY, BUILD, QUIT. It owns the TOP screen only. That is deliberate and it is the
// whole reason this scene is cheap to add: gfx/screen.h says a C3D render target and
// the text console cannot share the bottom framebuffer, and scene/editor.c pays for
// that by having no console at all. The title has nothing to put on the bottom screen
// that is worth losing the console for, so it does not take it, and main.c keeps
// printing exactly as it does for the world scene.
//
// WHY IT REPLACES A CHORD AND NOT THE OVERRIDE FILE
//
// Before this, the build editor was reached by holding SELECT+A through boot (see
// main.c's header). That chord still works and so does sdmc:/apsis/scene.txt, because
// every measurement harness this project has — every Azahar run in the vault — picks
// its scene through that file, and a title screen that made those runs go through a
// menu would invalidate the way every number so far was obtained. So the rule is:
//
//   an explicit choice wins       scene.txt, or a SELECT chord held at boot
//   otherwise                     the title screen
//
// which means the title is what a PLAYER gets and the harness is untouched.
//
// RE-ENTRANT BY CONSTRUCTION. main.c runs scenes in a loop now: title -> world ->
// title -> editor -> ... . So titleInit/titleExit are called more than once per
// process and must leave nothing behind — same contract worldInit/worldExit already
// honour, which is why this scene creates and destroys its own shader, its own VBO
// and its own atlas/font references rather than assuming any of them are up.

#pragma once

#include <stdbool.h>

typedef enum {
	TITLE_NONE = 0,   // still on the menu
	TITLE_FLY,        // scene/world.c
	TITLE_BUILD,      // scene/editor.c
	TITLE_QUIT        // leave APSIS
} TitleChoice;

bool titleInit(void);
void titleExit(void);

// One frame of menu logic. Reads the pad itself (main.c has already called
// hidScanInput), moves the highlight, and latches a choice on A.
void titleUpdate(float dt);

void titleDraw(void);

// TITLE_NONE until the player commits. main.c polls this and leaves the loop the
// frame it changes.
TitleChoice titleChoice(void);
