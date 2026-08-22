// APSIS — the title screen (Phase 10.3, reworked 13.x).
//
// WHAT IT IS
//
// The TOP screen is the title card: the wordmark, the subtitle, and the credit —
// created by Claude, and Steve. The BOTTOM screen is the menu: three touch buttons —
// PLAY, OPTIONS, QUIT — on the screen that has the touch panel. The D-pad and A still
// drive the menu for a hand already holding the console, and because the desktop
// harness can press buttons but cannot hold a stylus (H20).
//
// OPTIONS opens the panel (the old UPDATE panel, kept whole): version info and the
// updater's check/install/restart controls. PLAY goes to the VAB; it becomes the
// world-slot flow — pick or name one of four worlds, then into the VAB — as its own
// step. Until then FLY is not on the menu and the flight scene is reached only through
// the boot chords or sdmc:/apsis/scene.txt, exactly as every measurement harness uses.
//
// Taking the bottom target costs the console: main.c's debug printout has nowhere to
// sit from the title onward, which scene/editor.c already accepted as the price of its
// own UI. gfx/screen.h's screenInitBottomTarget is idempotent, so a title that follows
// an editor visit reuses the target that visit created.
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
	TITLE_QUIT,       // leave APSIS
	TITLE_RELAUNCH    // leave APSIS into the build the updater just installed
} TitleChoice;

bool titleInit(void);
void titleExit(void);

// One frame of menu logic. Reads the pad itself (main.c has already called
// hidScanInput), moves the highlight, and latches a choice on A.
void titleUpdate(float dt);

void titleDraw(void);

// TITLE_NONE until the player commits. main.c polls this and leaves the loop the
// frame it changes.
//
// TITLE_RELAUNCH means the updater has installed a newer build and already pointed the
// chainloader at this title, so main.c must tear down and RETURN — not loop back to the
// title, and not quit to the HOME menu by any other route. The jump happens as the
// process exits; anything that keeps the process alive keeps the player on the old
// build. See net/updater.h's updaterRelaunch.
TitleChoice titleChoice(void);

// THE UPDATE PANEL OWNS THE PAD WHILE IT IS OPEN.
//
// The panel is a mode of this scene rather than a scene of its own, because everything
// it needs — the atlas, the font sheet, the VBO, the star field — is already up here,
// and a fifth scene would have to build all four again to draw six lines of text.
//
// True while it is open, which main.c uses for one thing: START must not quit APSIS out
// from under a download. See titleUpdate.
bool titleUpdatePanelOpen(void);
