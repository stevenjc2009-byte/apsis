// The self-updater behind the title screen's UPDATE entry (Phase 13).
//
// There is no update channel for homebrew — Nintendo's own serves only signed retail
// titles — so this is the whole mechanism, built from parts: ask GitHub what the newest
// release is, compare it against the version compiled into this binary, and if GitHub is
// ahead, stream the new .cia straight into the AM service and relaunch into it.
//
// Ported from the model-kit project's source/updater.c, which is where every decision
// below was first made and proven. Three of them are worth knowing before reading
// updater.c, because each one is a silent failure if it is undone.
//
// First, the console cannot verify github.com on its own. Its root certificate store
// predates every CA in use today, so a plain HTTPS request fails with a TLS error that
// no amount of retrying will fix. The fix is romfs:/cacert.pem, the Mozilla bundle,
// handed to libcurl explicitly. That file is the only reason APSIS has a RomFs at all —
// see the Makefile's ROMFS line and cia/apsis.rsf's RomFs block, which exist for it and
// nothing else.
//
// Second, the check asks github.com/.../releases/latest and reads the tag out of the
// 302 it answers with, rather than asking api.github.com. The API allows sixty
// unauthenticated requests an hour per IP address, shared with everything else on the
// same connection, so a check made through it can fail for reasons that have nothing to
// do with this console and then start working an hour later on its own. The API is kept
// as a fallback, not as the route.
//
// Third, the work runs on its own thread. 3DS wifi is slow enough that a synchronous
// fetch would lock the front end for the better part of a minute, which reads as a
// crash. The title screen polls updaterState() and paints; the worker does the waiting.
//
// The version this binary believes it is lives in sim/version.h, not here — comparison
// is the part of this that can be wrong quietly, so it sits in the only directory the
// host test harness compiles.

#pragma once

#include <3ds.h>
#include <stdbool.h>

// Where to ask. Kept here rather than buried in the .c so that forking the repo is a
// one-line change.
#define APSIS_REPO_OWNER "stevenjc2009-byte"
#define APSIS_REPO_NAME  "apsis"

// Every APSIS release names its CIA the same thing, unlike the model-kit project's
// versioned modelkit<version>.cia, so the download URL can be built from the tag alone
// and there is a fixed name to fall back on.
#define APSIS_CIA_ASSET "apsis.cia"

// Where the updater has got to. The title screen draws from this and nothing else.
typedef enum {
	UPDATE_IDLE,         ///< Nothing has been asked for yet.
	UPDATE_CHECKING,     ///< Talking to GitHub.
	UPDATE_UP_TO_DATE,   ///< Asked, and this build is already the newest.
	UPDATE_AVAILABLE,    ///< A newer release exists; waiting on the player.
	UPDATE_DOWNLOADING,  ///< Streaming the .cia into the install handle.
	UPDATE_INSTALLING,   ///< Download finished, AM is committing the title.
	UPDATE_DONE,         ///< Installed. The app should relaunch itself now.
	UPDATE_FAILED,       ///< Gave up. updaterMessage() says why.
} UpdateState;

// Brings up the services the updater needs — sockets, AM, and the RomFs the certificate
// bundle lives in. Called once from main, before the scene loop. Returns false if any of
// them refused, in which case the menu entry reports itself unavailable rather than the
// game failing to boot.
//
// On a bare .3dsx amInit() fails, because installing a title needs elevated services a
// homebrew-launcher process does not have. That is expected, not a bug, and it is the
// case the greyed-out entry exists for.
bool updaterInit(void);
void updaterExit(void);

// False when updaterInit could not get its services up.
bool updaterAvailable(void);

// Starts the version check on the worker thread and returns immediately. Ignored unless
// the updater is idle or settled from a previous attempt.
void updaterStartCheck(void);

// Starts the download and install, also on the worker thread. Only meaningful once a
// check has reported UPDATE_AVAILABLE; ignored otherwise.
void updaterStartInstall(void);

// Where things are. Cheap; call every frame.
UpdateState updaterState(void);

// True while the worker owns the job and the player must not be offered a way out — a
// cancelled download would leave a half-written title behind.
bool updaterBusy(void);

// One line of plain English for the screen — the failure reason when the state is
// UPDATE_FAILED, a description of what is happening otherwise.
const char *updaterMessage(void);

// Percent of the download completed, or -1 when that is not a meaningful question yet.
// The bar is drawn only when this is >= 0.
int updaterProgress(void);

// The newest release tag GitHub reported, valid from UPDATE_AVAILABLE onward. Empty
// string before that.
const char *updaterLatestVersion(void);

// Points the chainloader back at this title, which after a successful install is the new
// build. Only meaningful on UPDATE_DONE.
//
// It returns immediately — the jump happens when the app exits — so the caller must fall
// out of its main loop right after calling this. If the system declines the jump the
// player simply lands on the HOME menu, and tapping the icon starts the new version
// anyway, so there is no failure path to handle.
void updaterRelaunch(void);
