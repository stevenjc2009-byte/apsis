// APSIS — entry point.
//
// SCENES, AND WHO CHOOSES THEM (rewritten at Phase 10.3)
// ------------------------------------------------------
// Default: scene/title.c — the title screen. FLY goes to the world, BUILD goes to the
// editor, QUIT leaves. START in a scene reached from the title comes BACK to the title,
// which is why the whole of main()'s body is now a loop rather than a straight line.
//
// scene/world.c — the Phase 3 planet. Terrain, atmosphere, star field and the 3.6
// camera. This is the game.
//
// Hold SELECT AND X while APSIS starts: phys/weldbench.c — the Phase 5.1 measurement.
// Two crafts, one part and eighty, 600 physics steps each, printed as a ratio. No
// rendering and no input; it prints its answer and then sits there until START. It is
// checked FIRST, so SELECT+X never falls through to the spike.
//
// Hold SELECT AND A while APSIS starts: scene/editor.c — the Phase 7 build editor. It is
// checked after SELECT+X and before SELECT alone, so neither of the other two chords can
// fall through to it. ⚠ THIS SCENE HAS NO CONSOLE: its bottom screen is the part palette,
// which is a C3D render target, and a render target and a text console cannot share a
// framebuffer. Every printf in this file is therefore conditional on not being in it —
// see gfx/screen.h's screenInitBottomTarget.
//
// 10.3 did NOT delete this chord. It kept it, and gave it a second meaning: a scene
// entered by a chord (or by scene.txt) exits the PROCESS on START, exactly as it did
// before the title existed, because every Azahar measurement in the vault ends by
// pressing START and reading sdmc:/apsis/frames.csv. A build where that bounced back to
// a menu would never close the CSV, and every harness in tools/ would hang.
//
// Hold SELECT alone while APSIS starts: scene/spike.c — the Phase 1 synthetic worst frame.
// It is kept because it is the GO/NO-GO measurement (HARDWARE-TESTS.md H1) and the only
// scene whose numbers the vault quotes; a benchmark that gets deleted the moment real
// content arrives cannot be re-run to explain a regression.
//
// A file overrides the chord: sdmc:/apsis/scene.txt holding one of world/editor/spike/
// bench picks that scene and is deleted as it is read. It exists because the desktop
// harness cannot land a keypress before the ROM's first frame — the full argument, and
// the measurements behind it, are at SCENE_PATH below.
//
// A scene is still fully torn down before the next one is initialised — the atlas, the
// font sheet, the shader and the VBO all belong to the scene that brought them up. What
// 10.3 changed is that this can now happen more than once per process; what it did NOT
// change is that two scenes are never live at the same time.
//
// Controls, title scene:   up/down choose, A selects, START quits APSIS.
// Controls, world scene:   circle pad pans, L zooms in, R zooms out, START exits.
// Controls, spike scene:   B fires a staging burst, A/X burn CPU, START exits.

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <3ds.h>

#include "debug/metrics.h"
#include "audio/audio.h"
#include "gfx/screen.h"
#include "net/updater.h"
#include "phys/weldbench.h"
#include "scene/editor.h"
#include "scene/spike.h"
#include "scene/title.h"
#include "scene/world.h"
#include "system/n3ds.h"

#define BURN_MS      8.0f
#define OVER_BURN_MS 25.0f   // deliberately past 16.71 — this one must drop a frame

// Fixed step. Box2D is far happier with a constant dt than with a measured one, and
// a benchmark whose physics workload varies with its own frame time cannot be
// compared against itself.
#define PHYS_DT      (1.0f / 60.0f)

#define CSV_PATH "sdmc:/apsis/frames.csv"

// THE SCENE OVERRIDE FILE, and why it exists.
//
// The chord above is read once, on the ROM's first frame. On real hardware that is fine:
// the player is already holding the buttons while the launcher loads. Under Azahar it is
// close to unusable — measured 2026-08-19, the emulator reaches "Azahar starting..." at
// 0.94 s after launch, while the desktop harness cannot synthesise a keypress until its
// window exists and can be focused, which lands after that. Three timed runs put A into
// the ROM but always AFTER the choice was made (the HUD read "bodies 2 ... [A] 1/2" —
// the key had staged the rocket instead of picking a scene), and a re-press loop every
// 120 ms from as early as the window existed did not close the gap either.
//
// So the harness leaves a word in a file instead of fighting the input timing:
//
//     sdmc:/apsis/scene.txt   containing   world | editor | spike | bench
//
// It is READ ONCE AND DELETED, so a file left behind by one run can never silently
// hijack the next one, and the file being gone afterwards is itself the evidence that
// this path ran. When the file is absent — which is every time on hardware — nothing
// about the boot changes and the chord decides exactly as before.
#define SCENE_PATH "sdmc:/apsis/scene.txt"

// The scenes main() can be in, and -1 for "leave APSIS". These exist because 10.3
// turned a one-shot choice into a loop: before the title screen the scene was three
// booleans decided once, and a loop that has to be able to say "go to the editor now"
// needs a value it can pass around.
#define SCENE_TITLE   0
#define SCENE_WORLD   1
#define SCENE_EDITOR  2
#define SCENE_SPIKE   3

// 0 world, 1 editor, 2 spike, 3 bench, -1 no override.
static int bootSceneOverride(void)
{
	FILE *f = fopen(SCENE_PATH, "r");
	if (!f)
		return -1;

	// fgets and not fscanf: "%15s" would drag newlib's whole scanf engine into a ROM that
	// otherwise never reads formatted input, measured at +32,340 B of .text for one word.
	char word[16] = { 0 };
	const char *line = fgets(word, sizeof word, f);
	fclose(f);
	remove(SCENE_PATH);

	if (!line)
		return -1;
	for (char *p = word; *p; p++) {
		if (*p == '\r' || *p == '\n' || *p == ' ' || *p == '\t') { *p = '\0'; break; }
	}
	if (!strcmp(word, "world"))  return 0;
	if (!strcmp(word, "editor")) return 1;
	if (!strcmp(word, "spike"))  return 2;
	if (!strcmp(word, "bench"))  return 3;
	return -1;
}

int main(void)
{
	if (!screenInit()) {
		gfxExit();
		return 1;
	}

	// Read the pad before anything is initialised — this is the only moment the scene
	// choice is made.
	hidScanInput();
	const u32 boot = hidKeysHeld();

	// The file wins when it is there, because the only thing that writes it is a harness
	// that was told exactly which scene to measure. See SCENE_PATH above.
	const int  ovr    = bootSceneOverride();
	const bool bench  = (ovr >= 0) ? (ovr == 3) : ((boot & KEY_SELECT) && (boot & KEY_X));

	// 10.3. These are now the EXPLICIT choice only — a harness file or a chord held at
	// boot. When there is neither, the scene is the title screen and the player picks.
	// The distinction matters for more than the first frame: a scene entered explicitly
	// exits the PROCESS on START, exactly as it did before this phase, because every
	// Azahar measurement in the vault ends by pressing START and reading frames.csv —
	// a build where that returned to a menu instead would never close the CSV. A scene
	// entered from the title returns to the title. See the loop below.
	const bool chordEditor = (ovr >= 0) ? (ovr == 1)
	                                    : (!bench && (boot & KEY_SELECT) && (boot & KEY_A));
	const bool chordSpike  = (ovr >= 0) ? (ovr == 2)
	                                    : (!bench && !chordEditor && (boot & KEY_SELECT) != 0);
	const bool chordWorld  = (ovr == 0);

	// 5.1. The benchmark runs before any scene exists and returns to a bare wait loop.
	// Nothing is initialised for it beyond the console, which screenInit already did —
	// charging the physics comparison for a renderer it does not use would add a constant
	// to both sides and make the ratio look better than it is.
	if (bench) {
		weldBenchReport();

		// The console framebuffer has to be pushed to the panel by hand here. Every other
		// path in this file presents through C3D_FrameEnd inside screenEndFrame; the bench
		// draws nothing, so without these two calls the report is written into a buffer
		// that is never sent and the whole run shows as a black screen at 0 FPS — which is
		// exactly what the first 5.1 device run produced.
		gfxFlushBuffers();
		gfxSwapBuffers();

		while (aptMainLoop()) {
			hidScanInput();
			if (hidKeysDown() & KEY_START)
				break;
			gfxFlushBuffers();
			gfxSwapBuffers();
			gspWaitForVBlank();
		}
		screenExit();
		return 0;
	}

	// 10.3. THE SCENE LOOP. Everything below runs once per scene VISIT, not once per
	// process: the title hands control to the world or the editor, they hand it back on
	// START, and the loop ends when the player picks QUIT or when a scene that was
	// entered explicitly exits.
	//
	// The C3D atlas, the font sheet, the shader and the VBO are all owned per scene and
	// torn down by that scene's Exit, which is what makes re-entry safe — see
	// gfx/atlas.c's s_ready guard and scene/title.h's "re-entrant by construction".
	int  scene     = chordEditor ? SCENE_EDITOR
	               : chordSpike  ? SCENE_SPIKE
	               : chordWorld  ? SCENE_WORLD
	                             : SCENE_TITLE;
	bool fromTitle = false;

	// So does the New 3DS probe, first of the process-wide inits: on a New 3DS it asks
	// for the 804 MHz clock + L2 cache, so everything brought up after it runs under
	// whichever clock this console will actually give. It prints nothing — there may be
	// no console yet, and the editor takes even that away later — the answer travels as
	// n3dsLabel() for UI use instead. Headroom only: see system/n3ds.h for why nothing
	// in APSIS is allowed to depend on the boost.
	n3dsInit();

	// Audio comes up ONCE for the process, not per scene: ndspInit is a service call
	// and the six sounds are a 132 KB linear allocation, so re-doing both on every menu
	// bounce would be pure waste. It never fails in a way that stops the game — see
	// audio/audio.h's note about consoles with no dumped DSP firmware.
	audioInit();

	// So does the updater, for the same reason and one more: it brings up sockets, AM and
	// the RomFs the certificate bundle lives in, and those are process-wide services that
	// would be torn up and rebuilt on every bounce between the title and the game if this
	// sat in titleInit. It returns false on a .3dsx — installing a title needs rights a
	// homebrew-launcher process does not have — and that is not a failure to report here,
	// because the title screen greys the UPDATE entry and explains it in the panel, which
	// is a far better place to say so than a console line the player scrolls past.
	updaterInit();

	while (scene >= 0) {
		const bool title   = (scene == SCENE_TITLE);
		const bool editor  = (scene == SCENE_EDITOR);
		const bool spike   = (scene == SCENE_SPIKE);

		// The editor owns the bottom screen, so it has no console to print on. Every
		// printf below is gated on this rather than on `!editor` directly, because what
		// the gate is actually about is whether a console exists. The title takes the
		// bottom target too since 13.x, but keeps the flag: its banner and CSV status
		// lines are one-shots printed around titleInit, and nothing may print on a
		// schedule once that target exists - the loop therefore gates metricsPrint on
		// !title, because a recurring print would land in an orphaned framebuffer
		// pointer (see the call site).
		//
		// P20 ADDED FLIGHT TO THAT LIST. The flight bottom screen is a graphical HUD now
		// (scene/flighthud.h), so the world scene has no console either and every telemetry
		// printf below would land in an orphaned framebuffer pointer — the exact glitch the
		// paragraph above describes. Building with APSIS_HUD_DEBUG puts the console back and
		// leaves the HUD unbuilt, which is the build a measurement pass wants.
#ifdef APSIS_HUD_DEBUG
		const bool console = !editor;
#else
		const bool console = !editor && scene != SCENE_WORLD;
#endif

		printf("\x1b[2J");
		printf("\x1b[37;44m APSIS  %-24s %s \x1b[0m\n",
		       title  ? "title" :
		       editor ? "build editor" : (spike ? "worst-case spike" : "planet"),
		       title  ? "10.3" :
		       editor ? "7.1"  : (spike ? "1.1" : "3.6"));

		// The banner IS printed for the editor even though its console is about to be taken
		// away. editorInit clears the screen as its last act, so the banner is what is on
		// the panel while the atlas, the part table and the render target come up — and if
		// one of them fails, the failure message below prints under it, on a console that is
		// still there precisely because screenInitBottomTarget is the last thing editorInit
		// does.
		// P24, wave 7 — THE CSV IS OPENED HERE, BEFORE SCENE INIT, PURELY SO A FAILURE HAS
		// SOMEWHERE TO PRINT. It used to be opened after the scene came up, and the failure
		// line was gated on `console` — which is false for exactly the editor and the world,
		// the two scenes where the CSV is the only instrument that exists (scene/editor.h
		// says so in as many words). An SD-card failure was therefore silent in precisely
		// the two places it mattered, and a measurement pass would come back to an absent
		// file with no reason recorded anywhere.
		//
		// The move is safe: metricsLogOpen touches only its own file statics — it does not
		// read anything metricsInit sets, and metricsInit is still called in its old place
		// below. If scene init then fails, the teardown at the bottom of that branch already
		// calls metricsLogClose(), so the early open is unwound on that path too.
		//
		// WHAT THIS DOES NOT FIX, stated plainly rather than papered over: the console here
		// is alive but short-lived in the editor and the world, because editorInit and
		// worldInit both claim the bottom target and clear the panel as their last act. The
		// line is printed and then wiped a moment later. That is still strictly better than
		// never printing it, and closing the gap properly would mean inventing a place in
		// the graphical HUD to show a dev-instrument error — new UI nobody asked for.
		const bool logOk = metricsLogOpen(CSV_PATH);
		if (!logOk)
			printf("\x1b[31m  CSV FAILED: %s\x1b[0m\n", CSV_PATH);

		const bool ok = title  ? titleInit()
		              : editor ? editorInit()
		              : spike  ? spikeInit()
		                       : worldInit();
		if (!ok) {
			printf("\x1b[31m  scene init FAILED\x1b[0m\n");
			printf("  shader, atlas, terrain or physics.\n");
			while (aptMainLoop()) {
				hidScanInput();
				if (hidKeysDown() & KEY_START)
					break;
				gspWaitForVBlank();
			}
			// P24 — THE SAME TEARDOWN AS THE NORMAL EXIT, in the same reverse-of-init order.
			// This path used to call screenExit() alone, and the omission that matters is
			// updaterExit(): it JOINS the background download worker before dropping its
			// sockets and its AM session, so skipping it abandons a live thread holding
			// service handles while the process unwinds. metricsLogClose() matters for a
			// smaller but more insidious reason — the CSV is opened before the failure can
			// happen on a LATER scene, and an unclosed FILE* loses every buffered row, which
			// is exactly the run somebody would be trying to diagnose.
			//
			// Ordered exactly as the successful return at the bottom of main() is ordered,
			// because two different teardown orders in one file is how one of them rots.
			metricsLogClose();
			updaterExit();
			audioExit();
			screenExit();
			return 1;
		}

		metricsInit();

		// Rows 15..18. The readout is confined to rows 3..18 and columns 2..34 so it
		// stays legible on a 3.0-inch panel — see the comment on SPARK_ROW in
		// debug/metrics.c for why, and for the misdiagnosis it replaced.
		// The CSV is opened in EVERY scene, including the one with no console. In the editor
		// it is the only instrument there is — see scene/editor.h — so the one thing that
		// must not be conditional here is the open itself.
		//
		// P24, wave 7 — the open itself now happens above, before scene init, so that a
		// failure reaches a console that still exists. What is left here is the STATUS LINE
		// for the scenes that keep a console, unchanged: the title prints its banner and
		// this line around titleInit as a pair, and moving this half up would have let
		// titleInit's clear wipe it.
		if (console) {
			if (!logOk)
				printf("\x1b[15;2H \x1b[31mCSV FAILED\x1b[0m");
			else
				printf("\x1b[15;2H log %s", CSV_PATH);

			// 12.3. START no longer means the same thing in both places, so the legend
			// cannot either: in flight it opens the pause menu, everywhere else it still
			// leaves the scene and closes the CSV.
			if (!title && !editor && !spike)
				printf("\x1b[18;2H START/SELECT pauses (save/opt/quit)");
			else
				printf("\x1b[18;2H START exits (closes CSV)");
		}
		// 5.5. The legend is one 38-column row and the scene now has seven controls, so it is
		// written as the pad, the shoulders and the D-pad's two axes — Y and X are on row 29
		// next to the numbers they change, which is where a player looking at the RCS readout
		// is already looking.
		if (!spike && !title && console)
			printf("\x1b[16;2H pad pans L/R zoom dpad thr/steer");

		// 10.3. The title's own legend is on its top screen, in the game's font; row 16
		// says the one thing the top screen cannot, which is that the instrument below is
		// still live and still writing the CSV.
		if (title && console)
			printf("\x1b[16;2H up/down choose   A select");

		u32 prevHeld  = ~0u;
		int prevPeak  = -1;
		int prevCount = -1;
		unsigned frame = 0;

		// P20. Set while SELECT is held and X or Y is tapped — see the SELECT block below.
		// Declared out here rather than as a function-scope static so it is reset every time
		// the loop is entered, which is what a scene change should do to a modifier state.
		bool selChord = false;

		while (aptMainLoop()) {
			hidScanInput();
			const u32 held = hidKeysHeld();
			const u32 down = hidKeysDown();

			// 12.3. START LEAVES EVERY SCENE — except the flight scene, where it now opens
			// the pause menu (scene/world.h) and QUIT on that menu leaves by this same
			// break. The scene had no manual save because it had no free button; this is
			// that button, taken from the one control that already meant "I am done".
			//
			// `worldWantsExit` is tested on the frame AFTER the row was chosen, for the same
			// reason titleChoice is below: the frame the press landed on still draws, so the
			// player sees QUIT highlighted rather than the screen vanishing under their thumb.
			const bool flight = !title && !editor && !spike;
			if (down & KEY_START) {
				// ...and except while the update panel is open, where START must do
				// nothing at all. Quitting out from under a running download would leave
				// AM holding a half-written title that the player then has to find and
				// delete by hand through Data Management. The panel's own B key already
				// refuses to close while the worker is busy (scene/title.c's
				// panelUpdate); this is the same refusal applied to the other exit.
				if (title && titleUpdatePanelOpen()) {
					/* swallowed */
				} else if (flight)
					worldPauseOpen();
				else
					break;
			}
			if (flight && worldWantsExit())
				break;

			// 13.x. Same contract in the builder: QUIT TO TITLE on the SELECT menu is a
			// request the scene raises and the loop honours here, one frame later, for
			// the same reason titleChoice is tested below.
			if (editor && editorWantsTitle())
				break;

			// LAUNCH (P15): the builder's other request, honoured by the SAME break —
			// without this the flag rose and nothing ever left the scene. One frame
			// later, like QUIT above, so the tapped frame still draws. By now the save
			// behind the flag has COMPLETED (editor.c arms it from craftStorePoll), so
			// the world about to init loads exactly the craft that was on the canvas.
			if (editor && editorWantsLaunch())
				break;

			// 13.x. SELECT opens the pause menu in flight too — it is the same menu START
			// opens, offered on a second key because START's legend ("pauses") is not
			// discoverable and a player looking for settings should not have to know it.
			//
			// P20: ON RELEASE, AND NOT IF SELECT WAS BEING USED AS A CHORD MODIFIER.
			//
			// 13.x took SELECT for this while scene/world.c was already using it as the
			// modifier for the two flight controls that had nowhere else to go — SELECT+X
			// deploys the landing legs and SELECT+Y toggles RCS, both marked "A CHORD
			// BECAUSE NOTHING ELSE IS LEFT". Firing on the DOWN edge made both of them
			// unreachable: the menu opened on the SELECT press, worldUpdate early-returns
			// while paused, and the X or Y that followed was never read by the scene at all.
			//
			// MEASURED, NOT ASSUMED. scratchpad/p20legs/t086_none is a rocket sitting on the
			// pad behind an open SAVE/OPTIONS menu, from a run whose only input after launch
			// was the legs chord — the legs never moved and the menu was never asked for.
			//
			// Waiting for the RELEASE and suppressing it when X or Y was tapped in the
			// meantime is the ordinary modifier pattern and costs one bool. A tap of SELECT
			// still opens the menu, one frame later than it used to, which is nothing a hand
			// can feel; a hold-and-tap now reaches the scene instead of the menu.
			// The reset comes FIRST and the arming test after it, so a chord whose two
			// keys land on the same frame arms rather than being cleared by its own
			// SELECT press.
			if (down & KEY_SELECT)
				selChord = false;
			// Either order, matching world.c's SEL_CHORD — the scene fires the chord on
			// whichever key completes the pair, so the menu has to stay suppressed for
			// the same pair. Measured in scratchpad/p20key3: X-then-SELECT is the order
			// that actually arrives through the emulator harness, and it is just as
			// legitimate an order for a thumb.
			//
			// EVA (P23) adds KEY_B to the set. It is not optional: without it, SELECT+B
			// would open the pause menu on the release and the astronaut would never get
			// out — the exact failure the legs chord had before this block existed.
			if (((held & KEY_SELECT) && (down & (KEY_X | KEY_Y | KEY_B))) ||
			    ((held & (KEY_X | KEY_Y | KEY_B)) && (down & KEY_SELECT)))
				selChord = true;
			if (flight && (hidKeysUp() & KEY_SELECT) && !selChord && !worldPaused())
				worldPauseOpen();

			// 10.3. A menu choice made on the previous frame. Tested HERE, at the top of
			// the next frame, rather than immediately after titleUpdate — so the frame on
			// which A was pressed still draws, and the player sees the row they picked
			// highlighted instead of the screen vanishing under their thumb.
			if (title && titleChoice() != TITLE_NONE)
				break;

			// Step 1.2. On the rising edge only — holding B must not spawn 200 bodies
			// every frame, because that measures a pile-up rather than a staging event.
			if (spike && (down & KEY_B))
				spikeStageBurst();

			// Echo the held load switches. Without this a screenshot cannot tell "the
			// burn is running and costs nothing visible" from "the button never
			// arrived" — and during 0.4's verification it really was the latter, which
			// briefly got blamed on the metric instead of the input harness.
			if (spike && held != prevHeld) {
				prevHeld = held;
				printf("\x1b[16;2H load [%c]burn [%c]over  B=burst",
				       (held & KEY_A) ? 'A' : ' ', (held & KEY_X) ? 'X' : ' ');
			}

			metricsBeginFrame();

			// Simulation runs OUTSIDE the C3D frame on purpose. C3D_GetProcessingTime only
			// sees work between FrameBegin and FrameEnd, so stepping here is what makes
			// "cmdlist" and "work" mean two different things — and the gap between them
			// is the simulation cost.
			if (title)
				titleUpdate(PHYS_DT);
			else if (editor)
				editorUpdate(PHYS_DT);
			else if (spike)
				spikeUpdate(PHYS_DT);
			else
				worldUpdate(PHYS_DT);

			// 10.6. One call a frame, for every scene, because the engine voice is a
			// looping wave buffer that the DSP replays on its own — this is the defensive
			// re-arm audio/audio.h describes, not a requeue.
			audioUpdate();

			// Printed only when a value moves, because touching the console every frame
			// would make the instrument part of what it is measuring.
			if (spike) {
				if (spikePeakBodies() != prevPeak || spikeBodyCount() != prevCount) {
					prevPeak  = spikePeakBodies();
					prevCount = spikeBodyCount();
					printf("\x1b[17;2H b %3d pk %3d sp%5.1f st%5.1f", prevCount, prevPeak,
					       (double)spikeBurstSpawnMs(), (double)spikeBurstStepMs());
				}
			} else if (console && !title) {
				// `console` and not `!editor`: the editor is the one scene with nowhere to
				// print, and this whole block is printing. Its readout is the picture on the
				// two screens plus frames.csv — see scene/editor.h.
				//
				// Every 15th frame, not "whenever the altitude changes". The first version
				// keyed on the altitude and printed exactly once, before the first draw had
				// run — so a screenshot of a scene drawing 122 terrain vertices read
				// "v 0", which looks precisely like a broken terrain build. Four prints a
				// second is cheap; a readout that can be a frame behind the picture is not.
				if ((frame % 15) == 0) {
					// P24, wave 7. worldAltitudeM() returns a double, and casting a
					// non-finite one (NaN, or ±inf off a divide-by-zero somewhere
					// upstream) to int is undefined behaviour — it does not trap on
					// ARM, VCVT just hands back whatever bit pattern the conversion
					// unit lands on for an input it cannot represent. That garbage
					// int would then print as a perfectly ordinary-looking 8-digit
					// altitude on the one console whose whole job is telling a
					// measurement pass whether the physics is still behaving, at
					// exactly the moment a bad number is worth noticing rather than
					// trusting.
					//
					// Built as a string and not skipped: `m/px`, the terrain level,
					// the vertex count and the chunk-generation count on the same
					// row are all still meaningful with altitude alone gone
					// non-finite, and dropping the whole line would throw that away
					// along with the one field that is actually bad.
					char altField[9];
					const double altM = worldAltitudeM();
					if (isfinite(altM))
						snprintf(altField, sizeof altField, "%8d", (int)altM);
					else
						snprintf(altField, sizeof altField, "%8s", "----");
					printf("\x1b[17;2H alt%sm %8.2fm/px L%d v%3d g%u   ",
					       altField, worldMetresPerPixel(),
					       worldTerrainLevel(), worldTerrainVertices(),
					       worldChunksGeneratedThisFrame());

					// Row 19, not appended to row 17. The console is 40 columns and row 17
					// already reaches column 38 — adding " s1.00" to it wrapped six
					// characters onto row 18 and ate the start of "START exits", which the
					// first 3.7 emulator run showed plainly.
					// 6.3 appends the LOD ladder to this row rather than taking a new one:
					// rows 15-30 are all spoken for and 1-14 belong to the metrics
					// overlay. L is the craft-body count at each tier, full/quad/dot/
					// none; M is the map layer's body dots and surviving SOI rings.
					// 6.4. Time warp shares row 18 with "START exits (closes CSV)", which
					// ends at column 25 — the only free space left on a 40-column console
					// that is not already spoken for. Rate, then the level and the ceiling
					// the world is currently imposing.
					//
					// The ceiling is printed BECAUSE it is usually the answer. Warp is
					// refused outright off rails or under thrust (`0/0`), capped by the
					// conic when the periapsis is in the air, and only unrestricted in a
					// stable orbit (`x1 0/8`, ready to be wound up). Without it a pressed
					// SELECT that changes nothing is indistinguishable from a dead button,
					// which is exactly what the L/M counters were added to row 19 to avoid.
					printf("\x1b[18;27H x%-6.0f %d/%d ",
					       worldWarpRate(), worldWarpLevel(), worldWarpMax());

					printf("\x1b[19;2H sun%.2f trj%3d e%3dc%3d L%d%d%d%d M%d%d ",
					       (double)worldSunLight(),
					       worldTrajPoints(), worldTrajEmitted(), worldTrajCulled(),
					       worldCraftLodCount(0), worldCraftLodCount(1),
					       worldCraftLodCount(2), worldCraftLodCount(3),
					       worldMapBodyDots(), worldMapRingsDrawn());

					// The craft (4.3). Rows 20-22, below "START exits" on 18 and the sun on
					// 19, on a 40-column console.
					//
					// The two masses and the two centres of mass are printed AS A PAIR —
					// sim/craft.h's analytic sum on the left, Box2D's integration over the
					// real polygons on the right. Neither is checkable by looking at the
					// rocket, and the only cheap way to know both are right is that two
					// independent methods produced the same number.
					printf("\x1b[20;2H m%6.0f/%6.0f cy%5.3f/%5.3f  ",
					       (double)worldCraftAnalyticMass(), (double)worldCraftBodyMass(),
					       (double)worldCraftAnalyticCoMY(), (double)worldCraftBodyCoMY());

					// Clearance is the C17 proof: the craft spawns half a metre up, and this
					// falling to roughly zero and STAYING there is the terrain contacts
					// holding it. A number that keeps falling is a rocket going through the
					// floor. AWAKE/ASLEEP is C15.
					printf("\x1b[21;2H clr%+7.3fm %-6s I%7.0f ",
					       (double)worldCraftClearance(),
					       worldCraftAwake() ? "AWAKE" : "ASLEEP",
					       (double)worldCraftInertia());

					// 8.3. THE THIRD SIMULATION MODE, on the free right-hand end of row 21
					// rather than a row of its own — 15-30 are all spoken for. It belongs
					// beside `clr` above all the other candidates: clearance is the input
					// the landing test is built on, so the pair reads as cause and effect,
					// and a craft sitting at clr +0.001 that never says LAND is the exact
					// symptom of a policy that is too tight.
					//
					//   LAND / --   the flown craft is PARKED, not merely touching. A
					//               bouncing descent holds clr near zero for whole seconds
					//               without ever satisfying the dwell, and those two look
					//               identical without this. It is also what unlocks full
					//               warp (sim/warp.h's parked rule), so it is the only way
					//               to tell "parked, warp available" from "still settling".
					//   N/M         touchdowns / lift-offs across ALL bodies. The counters
					//               are the instrument for the transition itself: a
					//               touchdown's whole visible signature is that the craft
					//               stops, which is what a craft coming to rest in Box2D
					//               with the test broken also looks like. Lift-offs include
					//               the involuntary ones — a stage fired or a joint broken
					//               under a parked craft unparks it.
					//
					// Row 21 ends at column 30; this starts at 32 and reaches 40 with
					// single-digit counters, which is the last column of the console.
					printf("\x1b[21;32H%-4s%d/%d",
					       worldCraftLanded() ? "LAND" : "--  ",
					       worldTouchdowns(), worldLiftoffs());

					// C17 in one line: how much of a two-million-metre planet the solver has
					// been told about, and how many times that has been rebuilt.
					//
					// 7.4b appends two fields to this row rather than taking one of its own,
					// because none is free and both belong beside `parts` — all three describe
					// the rocket that is on the pad rather than what it is doing.
					//
					//   SD / def   where the craft came from: the save file, or this scene's
					//              built-in fallback. A load that silently failed leaves a
					//              plausible rocket sitting there, so without this the two are
					//              indistinguishable.
					//   pr N       stage presses remaining. It must match the number the
					//              editor's panel showed (editorStagePresses) before launch and
					//              must fall by exactly 1 per press — including the press that
					//              fires a linked pair, which drops TWO stages for one count.
					//
					// The row reaches column 36 with two-digit counters, inside the 40-column
					// console.
					printf("\x1b[22;2H gnd %2dpt reb %d parts %d %s pr%d  ",
					       worldCraftGroundPoints(), worldCraftGroundRebuilds(),
					       worldCraftParts(),
					       worldShipFromSave() ? "SD" : "def",
					       worldStagePresses());

					// The flight readout (4.4). Rows 23-25.
					//
					// Throttle, fuel and thrust together are the whole model on one line: at a
					// steady throttle the thrust must RISE as the craft climbs and the density
					// falls, and the fuel must fall at a rate that does not change with it.
					// Either one alone proves nothing.
					printf("\x1b[23;2H thr%3.0f%% fuel%3.0f%% F%7.0fN   ",
					       (double)(worldCraftThrottle() * 100.0f),
					       (double)(worldCraftFuel() * 100.0f),
					       (double)worldCraftThrust());

					// TWR under 1 and the rocket does not move, which looks exactly like a
					// broken solver. Mass falling is the other half of it — an ascent where mass
					// stayed put would be a fuel burn that never reached Box2D.
					printf("\x1b[24;2H twr%5.2f m%6.0fkg rho%5.3f  ",
					       (double)worldCraftTWR(), (double)worldCraftMassNow(),
					       (double)worldCraftDensity());

					// 6.1 added the rails flag and the two crossing counters to the end of
					// this row, because altitude and vertical speed are exactly the two
					// numbers that must not jump when the craft swaps simulations — putting
					// the flag beside them means one glance answers "did it cross, and did
					// anything move when it did".
					//
					// `RAIL` / `----`, then captures and releases. One of each in a flight
					// that reaches space and comes back is correct; a pair climbing together
					// is the boundary chattering, which is what the hysteresis is for.
					printf("\x1b[25;2H alt%8.0fm v%+7.1f re%d %s%d/%d  ",
					       (double)worldCraftAltitude(), (double)worldCraftVSpeed(),
					       worldCraftReanchors(),
					       worldCraftOnRails() ? "RAIL" : "----",
					       worldRailsCaptures(), worldRailsReleases());

					// 4.5. `g` falling below 9.81 is the only visible proof the field is radial
					// rather than uniform, and drag is the only visible proof C18's cached
					// cross-section is reaching the solver. `rho` here is the REAL density in
					// kg/m^3, next to row 24's normalised one, because drag is 0.5*rho*v^2 and
					// the two numbers only make sense together.
					printf("\x1b[26;2H g%5.3f drag%8.0fN rho%6.4f ",
					       (double)worldCraftGee(), (double)worldCraftDrag(),
					       (double)worldCraftRho());

					// 8.4. THE HEAT, on the free right-hand end of the aero row and not on one
					// of its own — 15-30 are all spoken for. Row 26 is where it belongs anyway:
					// `drag` and `rho` are literally the two numbers the heat is computed from
					// (sim/heating.h's P = drag * speed), so cause and consequence read across
					// one line, and a craft with drag 0 that still reports a rising temperature
					// would be visibly wrong rather than merely wrong.
					//
					// KELVIN ABOVE AMBIENT, so a craft on the pad reads 0 on every world and
					// there is no ambient table to explain. The marker is the whole of the
					// glow's instrumentation in one character:
					//
					//   ' '  below HEAT_GLOW_T. Nothing is drawn, and nothing should be.
					//   '+'  hot enough to glow, but the glow layer emitted no vertices —
					//        gfx/heatdraw.c's C12 viewport reject, or a body collapsed to a
					//        map proxy. This is the cull working.
					//   '*'  hot enough to glow AND the quad went down.
					//
					// A character rather than a vertex count because the count is the same 6
					// every time it is non-zero, so the number would carry no information the
					// marker does not. `worldHeatVerts` is scene-wide rather than per body, so
					// on a frame where the flown craft is cold and a burning booster is on
					// screen this reads ' ' with vertices emitted — correct for the flown
					// craft, which is what every other field on this console is about.
					//
					// Row 26 ends at column 33; this starts at 34 and reaches 39.
					{
						const bool glow = worldCraftGlowing();
						const char mark  = !glow ? ' ' : (worldHeatVerts() > 0 ? '*' : '+');
						printf("\x1b[26;34H%c%4.0fK", mark, (double)worldCraftHeatK());
					}

					// 4.6. Row 27. A plume is six vertices or none, so this reads "6 of 1"
					// with the throttle up and "0 of 1" with it down — which is the only way
					// to tell C12's culls apart from an engine that is simply not firing.
					printf("\x1b[27;2H plume %2dv of %d engine  ",
					       worldPlumeVerts(), worldPlumeSources());

					// 8.2. WHICH BODY EVERYTHING ELSE ON THIS CONSOLE IS MEASURED FROM,
					// and the two SOI crossing counters. On the free right-hand end of row
					// 27 rather than a row of its own — 15-30 are all spoken for and 1-14
					// belong to the metrics overlay. Row 27's plume field ends at column
					// 25, and this reaches column 37 with single-digit counters.
					//
					// The name is the point. Altitude, vertical speed, `g`, `rho`, drag,
					// apoapsis and periapsis are every one of them measured from the
					// primary, so all of them change meaning the instant this string
					// changes and not one of them says so: a 100 km orbit reads the same
					// at Earth as at the Moon.
					//
					// The counters are the only way to see the hand-off happen. It is one
					// frame in the middle of a coast, position and velocity cross it
					// exactly by construction (sim/soi.h), and a screenshot either side of
					// it is identical apart from the name — so "crossed cleanly" and
					// "never detected" look the same without them. Enters first, then
					// exits: an Earth -> Moon flight is 1/0, and a Moon -> Earth -> Sun
					// departure ends 1/2.
					printf("\x1b[27;27H@%-7.7s%d/%d",
					       worldPrimaryName(), worldSoiEnters(), worldSoiExits());

					// 8.5. THE MISSION READOUT. Four letters for what has been done AT THE
					// BODY named two rows up, then the score across the whole system.
					//
					// Row 15's right-hand end, cols 29-39, because rows 16-30 are full: every
					// one of them already carries a field, row 30 is the last row and belongs
					// to the manoeuvre node, and rows 1-14 are the metrics overlay. Row 15 is
					// the CSV path, which ends at column 28 and is written once at start-up —
					// so this is the only span on the console wide enough for eleven
					// characters that is not being overwritten sixty times a second by
					// something else.
					//
					// 'A' arrived, 'O' orbited, 'L' landed, 'D' departed; a dash for each one
					// not yet earned, so the field is always four columns wide and can be
					// read at a glance without a legend. The letters are the legend.
					//
					// The score is printed against its ceiling and not on its own, because
					// "9" means nothing and "9/32" means there are 23 left. The ceiling comes
					// from worldMissionMax rather than a literal so that adding a row to
					// bodies.h cannot leave a stale number on the screen.
					{
						char mflags[8];
						worldMissionFlags(mflags, (int)sizeof(mflags));
						printf("\x1b[15;29H M%s%2d/%d",
						       mflags, worldMissionScore(), worldMissionMax());
					}

					// 5.2. Row 28. `A` fires the deepest decoupler still in the flown group.
					// Bodies goes 1 -> 2 -> 3 as stages leave and never comes back down (a
					// dropped stage keeps being simulated), and grp is the id of the one the
					// camera and the throttle are attached to. A press that does nothing leaves
					// both unchanged, which is how a refused stage is told from a fired one.
					//
					// 5.3 added `brk`: joins that FAILED UNDER LOAD, as opposed to decouplers
					// that were fired. Both raise `bodies`, so without this number a rocket
					// breaking itself apart on the pad and a player staging cleanly read the
					// same. It must be 0 for an entire nominal ascent and must climb the
					// instant the craft hits the ground hard.
					//
					// 5.4 added `dsp`: bodies the debris budget deleted. `bodies` alone cannot
					// say whether it stopped climbing because the cap is holding or because
					// staging quietly stopped working — those looked identical before 5.4, and
					// the pair is what tells them apart. "[A]stage" shortened to "[A]" to fit:
					// the console is 40 columns and this row now reaches column 33.
					//
					// 6.6 added `N/M`: which body of the N alive is being flown, 1-based.
					// It goes on the end of this row rather than on one of its own because
					// no row is free, and it belongs beside `bodies` — that number says how
					// many craft exist and this one says which of them the controls, the
					// HUD and the manoeuvre node are all pointed at. Without it, switching
					// between two boosters that look alike changes nothing visible and the
					// only way to tell a heard L+R from an ignored one is to fly it. The
					// row reaches column 33 with one-digit counters and column 37 with this
					// on the end, so it still fits the 40-column console.
					printf("\x1b[28;2H bodies %d grp %d brk %d dsp %d [A] %d/%d ",
					       worldBodyCount(), worldCraftGroup(), worldBreakTotal(),
					       worldDespawns(), worldActiveIndex() + 1, worldBodyCount());

					// 5.5. Row 29. THE COMMAND AND THE RESULT, side by side, because the
					// only useful question about attitude control is whether the thing the
					// player asked for is happening.
					//
					//   st  the steer command, -1 / 0 / +1, positive counter-clockwise
					//   gim the deflection the engines were ACTUALLY given, degrees
					//   w   the spin it produced, degrees per second
					//   Y   the RCS switch, and the nozzles open of the blocks in the group
					//
					// `st-1 gim 0.0` is a craft with no gimballing engine in the flown
					// stage; `Y+ 0/1` is RCS on with nothing helping, which is what a
					// translation the layout cannot push reads as. Neither is visible from
					// the rocket's behaviour alone, and both looked like a dead stick.
					printf("\x1b[29;2H st%+2.0f gim%+5.1f w%+6.1f %c%d/%d ",
					       (double)worldCraftSteer(), (double)worldCraftGimbalDeg(),
					       (double)worldCraftSpinDeg(),
					       worldCraftRcsOn() ? 'Y' : 'y',
					       worldCraftRcsOpen(), worldCraftRcsBlocks());

					// 8.4. The two heat numbers that are HISTORY rather than state, on the free
					// right-hand end of row 29. They are here because there is nowhere else and
					// because neither can be read off the live figure on row 26:
					//
					//   pk  the highest temperature this craft has EVER reached, kelvin above
					//       ambient, never decaying. An entry's peak lasts a few seconds and
					//       HEAT_COOL's twenty-second time constant has already eaten most of
					//       it by the time anyone looks at row 26, so without this the whole
					//       measurement of an entry is a number nobody was watching for.
					//   b   burn-ups: craft destroyed by heat, ever, across all bodies. It
					//       counts DESTRUCTIONS and not frames over the limit — one event per
					//       body per crossing — so a rocket that comes apart over five frames
					//       reads 1 and not 5. It must stay 0 for an entire survivable entry
					//       and must move the instant one is flown too steeply, which is the
					//       only way to tell a craft that got away with it from one the model
					//       never even tested.
					//
					// Row 29 ends at column 29; this starts at 31 and reaches 39.
					printf("\x1b[29;31Hpk%4.0f b%d",
					       (double)worldCraftHeatPeak(), worldBurnups());

					// 6.5. The manoeuvre node. Row 30 is the last free row on the console,
					// and it is shared with the 6.1 rails probe — which is a debug build only,
					// so in any build a player runs this row is the node's.
					//
					// The readout has to answer "is the stylus doing anything", because the
					// bottom screen is a text console until Phase 7 builds the real UI, so
					// dragging it is a blind gesture. `--` means no node placed. `!` in place
					// of the ETA sign means a node exists but its predicted orbit is not
					// drawable — a burn big enough to cancel the orbit — which without this
					// looks exactly like the prediction having silently stopped working.
					//
					// The two components are signed on purpose: `p` positive is prograde and
					// `n` positive is away from the primary, and a player who has dragged past
					// zero needs to see that they have.
	#ifndef APSIS_RAILS_PROBE
					if (!worldNodeActive())
						printf("\x1b[30;2H nd --                              ");
					else
						printf("\x1b[30;2H nd%c%6.1f p%+6.1f n%+6.1f e%+7.0f v%3d ",
						       worldNodeOk() ? ' ' : '!',
						       worldNodeDeltaV(), worldNodeDvPro(), worldNodeDvNorm(),
						       worldNodeEta(), worldNodeEmitted());
	#endif

	#ifdef APSIS_RAILS_PROBE
					// 6.1 PROBE. The seam itself: `dp` metres and `dv` m/s the craft jumped
					// by when it swapped simulations, at altitude `@`. Both must read 0.0000
					// for "no visible position or velocity discontinuity" to be a measurement
					// rather than a claim. `r` is captures railsCapture declined — nonzero on
					// a near-vertical ascent, and correct when it is.
					printf("\x1b[30;2H %c dp%8.4f dv%7.4f @%6.0f r%d ",
					       worldRailsProbeDir() > 0 ? 'C'
					                                : (worldRailsProbeDir() < 0 ? 'R' : '-'),
					       (double)worldRailsProbeDPos(),
					       (double)worldRailsProbeDVel(),
					       (double)worldRailsProbeAlt(),
					       worldRailsProbeRefused());
	#endif
				}
			}
			frame++;

			screenBeginFrame();

			if (title) {
				titleDraw();
			} else if (editor) {
				editorDraw();
			} else if (spike) {
				if (held & KEY_A)
					metricsBurn(BURN_MS);
				if (held & KEY_X)
					metricsBurn(OVER_BURN_MS);
				spikeDraw();
			} else {
				worldDraw();
			}

			screenEndFrame();
			metricsEndFrame();

			// metricsPrint writes to the console; the editor does not have one, and since
			// 13.x neither has the title. screenInitBottomTarget re-enabled bottom double
			// buffering, which orphans the framebuffer pointer consoleInit had cached
			// (libctru keeps it as a plain u16* and never re-queries) - printing here now
			// paints changed digits straight into whichever of the two live LCD buffers
			// that pointer still names. When that happens to be the buffer being scanned
			// out, stray console glyphs flash on the menu for a frame or two until its
			// next display transfer wipes them: the periodic bottom-only menu glitch,
			// invisible under Azahar's present-on-swap model and caught only by real
			// scanout. The metric itself still runs - metricsBeginFrame/EndFrame above are
			// what fill the CSV, and they are unconditional - so the title and editor are
			// measured exactly as every other scene is, just not displayed.
			if (console && !title)
				metricsPrint();
		}

		if (title)
			titleExit();
		else if (editor)
			editorExit();
		else if (spike)
			spikeExit();
		else
			worldExit();

		// WHERE TO NEXT. A scene entered from the title goes back to it; a scene entered
		// explicitly (scene.txt or a boot chord) ends the process on START, which is what
		// every measurement harness this project has depends on.
		if (title) {
			const TitleChoice pick = titleChoice();
			fromTitle = true;
			//
			// TITLE_RELAUNCH lands in the -1 arm along with TITLE_QUIT, and that is the
			// whole of what it needs: the updater has already pointed the chainloader at
			// this title, and the jump fires when the process exits. So ending the loop
			// IS the relaunch. Looping back to the title instead would keep the player on
			// the old build with a new one sitting installed on the card.
#ifdef APSIS_HUD_DEBUG
			if (pick == TITLE_FLY)
				screenExitBottomTarget();   // flight's bottom is a console again
#endif
			// P20: in a shipping build the target is KEPT. Flight draws its HUD on it, and
			// handing the screen back to the console here would make worldInit immediately
			// take it again — two format switches and two consoleInits for nothing.
			scene = (pick == TITLE_FLY)   ? SCENE_WORLD
			      : (pick == TITLE_BUILD) ? SCENE_EDITOR
			                              : -1;
		} else if (editor && editorWantsLaunch()) {
			// LAUNCH (P15): the editor completed the save that puts THIS craft on the
			// card, so hand control straight to the flight world instead of back to the
			// title. fromTitle keeps its value: a title-reached editor comes back to the
			// title on START in flight, exactly as TITLE_FLY does; a chord-booted
			// measurement editor has no stylus and never raises the request.
#ifdef APSIS_HUD_DEBUG
			screenExitBottomTarget();   // same restore: console before telemetry prints
#endif
			scene = SCENE_WORLD;
		} else {
			scene = fromTitle ? SCENE_TITLE : -1;
		}
	}

	metricsLogClose();
	// Before audio and the screen, because this is the one teardown with a thread behind
	// it: updaterExit joins the worker before it drops sockets and AM. A relaunch is on
	// the far side of this call — aptSetChainloaderToSelf has already been made and fires
	// as the process ends — so nothing here can cancel it.
	updaterExit();
	audioExit();
	screenExit();
	return 0;
}
