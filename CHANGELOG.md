# Changelog

All notable changes to APSIS. Format loosely follows
[Keep a Changelog](https://keepachangelog.com/); versions follow
[Semantic Versioning](https://semver.org/).

## [Unreleased]

## [1.1.0] — 2026-08-22

### Added

- **The frame-time instrument is now an in-game toggle, and plumes are a
  setting.** Flight's pause menu and the builder's SELECT menu both gain a
  METRICS row that flips a new `metrics` key in `sdmc:/apsis/config.txt`
  (default OFF). While on, a two-line fps / frame-ms / work-ms readout draws
  over the flight scene in the tutorial line's slot — the same windowed means
  debug/metrics.c latches for its console readout, exposed through three new
  const getters. A second key, `particles` (default ON), gates exhaust-plume
  quad emission at its call site in world.c: the first graphics switch that
  trades visible detail for real fill rate.
- **Config settings no longer overwrite each other.** With more than one
  setting in `config.txt`, each setter rewrote the file with only its own
  line, erasing the rest. Every setter now funnels through one writer that
  emits all current settings.
- **SELECT opens a menu in the builder and in flight.** In the builder it is a
  touch panel over the canvas — RESUME, SOUND (tap left/right halves or use
  LEFT/RIGHT), QUIT TO TITLE. In flight SELECT opens the existing pause menu,
  which now carries an OPTIONS row with the same sound setting. Both scenes
  share one volume: scene/config.c applies it to the mixer that frame and
  persists it.
- **Four named worlds.** PLAY opens the world list: four slots, each showing
  its name or EMPTY. An occupied slot opens its rocket in the VAB; an empty
  one opens a touch keyboard to name it, and CREATE makes it and goes straight
  to the VAB. DELETE arms a single-use delete pass. Every save — craft and
  flight state both — now reads and writes the active slot at
  `sdmc:/apsis/worlds/w1..w4/`; a pre-slots install's lone `craft.txt` and
  `world.sav` are moved into world 1 on first boot.
- **A settings store, and real sound volume in OPTIONS.** The OPTIONS panel
  now carries a SOUND row on the bottom screen: tap − or + and the mixer's
  master volume changes that frame and is persisted to `sdmc:/apsis/config.txt`.
  It is deliberately the only setting so far — video/graphics switches wired to
  nothing would be worse than none.
- **The title screen's screens swapped.** The TOP screen is now the title card —
  the wordmark, the subtitle, and the credit: *created by Claude, and Steve*.
  The BOTTOM screen is the menu: three touch buttons (PLAY, OPTIONS, QUIT)
  that answer the stylus directly. The D-pad and A still drive the menu.
- **The build editor's screens swapped.** The part picker moved to the TOP
  screen as a proper browser — a slim category rail down the left edge and the
  open category's parts in a grid beside it, driven entirely by the D-pad and A
  (the top screen has no touch panel). The BOTTOM screen is now the build
  canvas full time: what the stylus touches is what moves. The staging panel
  rides the canvas's left edge and its rows are selected by tapping them.
- **Part categories.** Parts declare a `category` in `data/parts.txt`
  (`tanks`, `engines`, `utility`, ...; default `utility`), and the browser's
  rail is built from what the table actually declares — a category with no
  parts does not appear.
- **The part library grew from five to eleven.** The tank family gained tiny
  (2.0 × 1.0 m), medium (2.0 × 6.0 m) and the first wide body (4.0 × 4.0 m);
  the engine ladder above the Kestrel gained the Saker (180 kN) and the Condor
  (300 kN); and a nose cone caps the stack at last — BRANDING.md has named it
  since Phase 4 and part.h's header has promised one as long. Every number is
  derived rather than invented: all five tanks obey one stated law (50 kg of
  structure and 450 kg of fuel per square metre of drawn area), and both new
  engines are exact thrust multiples of the Kestrel with isp drifting up as
  their bells grow and gimbal range falling as the nozzles get heavier.

### Fixed

- **A picked part stays picked only until it lands.** Placing used to leave
  the pick armed forever, so every later tap on the canvas spawned another of
  whatever was chosen. One pick now places exactly one part.

### Changed

- **Time warp moved off SELECT.** SELECT opens the pause menu in flight now, so
  warp-up moved to **Y** (C-stick up also works on a New 3DS), and the RCS
  toggle moved to the **SELECT+Y** chord. Warp-down is still B. The frame-driven
  warp probe is unaffected — it never touched the keys.
- **OPTIONS absorbs UPDATE.** The old menu row became the OPTIONS button; the
  panel it opens carries the sound volume and the update panel kept whole —
  version info and the check/install/restart controls.
- **The staging D-pad moved.** Stage rows were selected with D-pad up/down;
  those keys drive the browser rail now, and row selection is a stylus tap on
  the row itself. A still links and unlinks whichever row is selected — when a
  row is selected, A belongs to it, and B clears the selection to give A back
  to the browser.
- **The editor's C20 skip follows the canvas.** The bottom screen is the
  interactive one now, so the unchanged-frame skip is keyed to everything the
  canvas draws (craft, selection, ghost, staging, toast) instead of the old
  palette state. An idle editor still skips; a drag never does.
- **Free placement, SFS-style.** A part dropped away from any node pair is no
  longer refused: it goes where the pen let go, as a detached piece — an
  "island" that is its own welded group. Dragging a placed piece into empty
  space detaches it the same way; snapping it back onto a node pair welds it
  into the rocket again.
- **Islands fly as their own bodies.** Each detached piece launches beside the
  rocket as its own rigid body — it spawns where it was built and settles under
  gravity exactly like a separated booster, using the same one-body-per-group
  machinery staging has used since 5.2. Islands keep their own fuel, engines
  and staging; nothing crosses between an island and the rocket. A craft may
  hold up to seven islands (the flight scene's body budget), and the editor
  refuses a drop past that rather than building a piece that could never fly.
- **A half-height fuel tank.** `tank_half` — 2.0 × 2.0 m, 200 kg dry, 1,800 kg
  of fuel: half of the small tank in every number, because halving the height
  halves the volume and fuel is stored in the tank rather than along its
  height. Same width as every other hull segment, so it stacks and snaps like
  one; same drag coefficient and joint strength too. Its sprite is generated
  from its own collision hull by `tools/gen_atlas.py` like every other part.

### Changed (earlier)

- **Craft files carry detached pieces.** A saved island is written with parent
  `-1` and its own group id, and the parser accepts exactly that shape — while
  still refusing a second parentless part inside group 0, which would be two
  rockets welded into one body id at flight. Files written by older versions
  load unchanged.

## [1.0.2] — 2026-08-19

### Added

- **A self-updater, on the title screen.** A fourth menu entry, UPDATE, asks
  GitHub for the newest release, compares it against the version compiled into
  the running build, and — if GitHub is ahead — downloads the new `.cia` and
  installs it on the console, then relaunches into it. The download is streamed
  straight into the AM install handle, so nothing is written to the SD card and
  a failure part-way through leaves no file to clean up.

  Three details are load-bearing, and were carried over from the model-kit
  project where they were first proven:

  - The console's own root certificate store predates every CA in use today, so
    HTTPS to github.com cannot verify on its own. The Mozilla bundle ships as
    `romfs:/cacert.pem` and is handed to libcurl explicitly. That one file is
    the only reason APSIS has a RomFs at all.
  - The version check reads the `302` that `github.com/.../releases/latest`
    answers with, rather than asking `api.github.com`. The API allows sixty
    unauthenticated requests an hour **per IP address**, shared, so a check made
    through it fails at random for reasons that have nothing to do with the
    console. The API is kept only as a fallback.
  - The work runs on its own thread. 3DS Wi-Fi is slow enough that a synchronous
    fetch would freeze the front end for most of a minute, which reads as a
    crash.

  Every failure path calls `AM_CancelCIAInstall`; a handle left open would be a
  half-written title the player has to delete by hand in Data Management.

  On a `.3dsx` the entry greys out and the panel explains why — installing a
  title needs services a Homebrew Launcher process does not have. That is a
  runtime check (`amInit` failing), not a compile-time one, so both builds come
  off the same source.

  Verified in Azahar against the live repository: the panel opens, the check
  completes over the real network, and it reports UP TO DATE with NEWEST 1.0.1
  against an installed 1.0.1. The **download and install path is not verified** —
  it needs a release genuinely newer than the running build, and a console with
  custom firmware, and Azahar will not boot a `.cia` at all.

  Version comparison lives in `source/sim/version.c` because `sim/` is the only
  directory the host test harness compiles. 65 new assertions cover it,
  including the trap that matters most — `1.0.10` must read as newer than
  `1.0.9`, not older. Host suite: 2,281 passed, 0 failed.

## [1.0.1] — 2026-08-19

The first release ran on real hardware, and two things came back. Both are fixed
here. Nothing else changed — no gameplay, no balance, no new content.

### Fixed

- **APSIS could hard-crash an Old 3DS.** Not the app — the console, on returning
  to the title screen after a flight. One player's New 2DS XL ran 1.0.0 for an
  hour without complaint while another's Old 3DS died the moment he pressed
  START, and the difference between them turned out to be luck, not logic.

  Every scene parsed `sprite.shbin` into its own `DVLB_s` and its own
  `shaderProgram_s`, and freed both on exit. libctru's `shaderProgramFree` frees
  `program->vertexShader` and **does not clear the field** — disassembled out of
  the shipped 1.0.0 binary at `0x139d80`, there is no store of zero anywhere in
  that function. citro3d meanwhile keeps its own pointer to the last program
  bound and nothing clears that either, so the instant a scene exited, citro3d
  held a pointer to freed heap — and the *next* scene's first `C3D_BindProgram`
  walked `oldProg->vertexShader->dvle` straight through it.

  Measured, from the crash dump off the console that died: data abort, DFSR
  `0x05` (translation fault), **FAR `0x00000009`**, PC `0x00134D5C` — the
  instruction `ldr ip, [ip, #8]` inside `C3D_BindProgram`, with `ip` holding the
  value `1` that whatever was allocated after the free had left in the recycled
  block. `titleDraw` and `main` sit under it on the stack, so it died on the
  first frame drawn after the return to the title.

  The fix is one vertex shader for the whole process, built in `screenInit` and
  torn down in `screenExit`, bound by all four scenes. With a single address,
  `C3D_BindProgram`'s `oldProg != program` test is never true after the first
  bind and the path that does the walking is never entered. It also deletes
  three redundant DVLBs, since all four scenes were parsing the identical shader.

  Nulling the freed pointer would **not** have fixed it: the only null check in
  that path guards the program pointer, not the shader instance behind it, so a
  nulled `vertexShader` would have moved the same crash from address 9 to
  address 0.

- **The tutorial text was hard to read against the sky.** The prompts in the
  top-left of the flight screen were drawn straight onto daylight blue.
  Measured off a native-resolution frame: glyph `(200,208,223)` on sky
  `(88,136,205)` is **2.33:1**, well under the 4.5:1 that body text needs, and no
  colour-only change reaches it — pure white on that sky is still only 3.0:1.
  The prompts now sit on a dark backing panel. Re-measured on the same frame:
  **10.89:1**. It costs six vertices and one draw call, and no extra texture
  bind.

### Known

- **The Old 3DS crash cannot be reproduced on demand.** It is a read of recycled
  heap, so whether it faults depends on what the allocator happened to put there
  — which is why a New 2DS XL survived it and why Azahar never caught it. The fix
  is therefore proven by construction and by a no-regression soak, not by a
  red-then-green test. Only real hardware can close it.

- **52 FPS on a New 2DS XL**, stable — about 19.2 ms of work against the 13.0 ms
  budget. Left undiagnosed in this release, deliberately. The per-frame CPU/GPU
  split is on the SD card at `sdmc:/apsis/frames.csv` for whoever chases it.

## [1.0.0] — 2026-08-19

The first release. Build a rocket part by part, launch it, and fly patched-conic
transfers across an eight-body solar system, on an Old 3DS.

**Nothing in this release has ever run on real hardware.** Every number below was
measured in the Azahar emulator or on the host, and Azahar does not emulate GPU
cost or the console's memory bandwidth. `HARDWARE-TESTS.md` lists the fifty
checks (H1–H50) that a real console still has to answer.

### Added

- **The flight model.** Thrust, fuel burn, atmospheric drag and radial gravity,
  stepped by a vendored Box2D at a fixed 1/60 s. Gravity is radial rather than
  uniform, which the HUD proves rather than asserts: local *g* reads 9.81 m/s²
  on the pad and falls visibly by 100 km.

- **Welded assembly and staging.** A connected group of parts becomes one rigid
  body; firing a decoupler splits it into two, and both hulls are recomputed on
  the spot. Joints carry a real strength and fail under load, so a rocket that
  is shedding welds under thrust shows up on the break counter before its pieces
  visibly drift apart.

- **Two simulations, and a boundary between them.** Close in, craft are stepped
  by Box2D; out on a coast they are evaluated from a conic on rails. Crossing
  between the two is continuous in position and velocity — the counters on the
  HUD exist because a clean hand-off is, by design, invisible.

- **Patched conics and SOI hand-off.** Eight bodies at 1:20 of real scale.
  Falling into a moon's sphere of influence re-parents the craft exactly; every
  number on the readout changes meaning at that moment, so the primary's name is
  on the HUD beside them.

- **Time warp** up to 100,000×, refused whenever anything is being commanded or
  is off rails, and capped when the craft's own conic dips into the atmosphere.

- **Manoeuvre nodes** on the touch screen, with the predicted orbit drawn and its
  apoapsis, periapsis, ETA and Δv broken into prograde and normal components.

- **Reentry heating**, as one first-order balance driven by the drag force —
  glow, peak temperature, and destruction handed to the same break machinery a
  structural failure uses.

- **Landing detection** with a dwell, surface persistence, and full time warp
  unlocked once parked.

- **The craft editor.** A parts palette, stylus drag-and-drop with attach-node
  snapping, rotate and mirror, a staging panel with mergeable links, and save /
  load to `sdmc:/apsis/craft.txt`.

- **A persistent world save**, written on leaving the flight scene and reloaded
  on the next launch — and, from this release, on demand from the pause menu.

- **Mission log** — four achievements per body, thirty-two in all.

- **Title screen, tutorial flow, audio** (engine, ignition, staging, UI,
  failure), an original part atlas, an 8-pixel bitmap font, and a HOME-menu icon
  and CIA banner.

- **The instrument.** A live CPU / GPU / heap / draw-call overlay and a
  frame-time sparkline, with every frame appended to a CSV on the SD card. It
  exists because the whole project is a performance argument: one 268 MHz ARM11
  core, a 16.71 ms frame at 59.83 Hz, and a self-imposed 13.0 ms budget.

- **2,216 host tests.** Every simulation module — Kepler, conics, terrain,
  camera, damage, staging, rails, warp, nodes, heating, the save format — builds
  and runs on the host, so it is tested before it is ever drawn.

### Fixed

- **The camera now follows the craft.** It rides the craft's motion frame by
  frame rather than being snapped onto it, so a pan is preserved exactly, and
  the craft is held inside the middle 30 % of the shorter screen axis. Measured
  on the host over five seconds of a 20 m/s² climb: the followed camera ends
  0.0 px off centre, the old one 5,000 px — with the terrain floor still
  refusing to put the eye inside a hill.

- **START no longer ends the flight without asking.** It opens a pause menu —
  Resume, Save, Quit to title — which is also the manual save the game did not
  have. The simulation is stopped while the menu is up, so the ~50 ms write
  costs no dropped frame, and the menu reports what the write returned rather
  than that it was attempted.

- **The editor asks before overwriting a saved craft.**

- **The pad no longer imparts roll.** A rocket resting on a terrain chain is a
  stack of contact constraints being re-solved sixty times a second, and each
  solve leaves an angular residual that nothing in the game damps — so the
  moment the craft broke contact, that spin was conserved all the way to orbit.
  Measured on the default rocket before the fix: −0.4 °/s standing still, then a
  constant +1.0 °/s from seven seconds after throttle-up to the end of the
  ascent, with no steer and no gimbal commanded — about 60° of tilt over a
  minute, none of it asked for. A craft whose lowest hull point is within 0.5 m
  of the terrain is now held spin-free, powered or not; above that the solver is
  on its own, so nothing anyone meant in flight is touched. Re-measured after:
  **0.0 °/s** on the pad and **0.0 °/s** at every sample through to 21,995 m and
  1,011 m/s. The one thing it costs is that a craft cannot begin to topple while
  it is still touching the ground.

- **The reported break-up at 3.8 km did not survive measurement, and no code
  changed for it.** A host probe integrated the whole ascent through the game's
  own aerodynamic and structural models: worst joint load anywhere **98,069.8 N**
  against the 4,000,000 N limit — a 41× margin — with a fully-broadside
  hypothetical peaking at 5.6 % and q_max 81,767.9 Pa at 12,053 m. On the console
  the break counter reads zero at full throttle to 21.9 km. It is recorded here
  because the roll above is almost certainly what was seen.

### Known

- Phobos's sphere of influence lies inside Phobos. That is physically correct at
  this scale and is left as it is.

- The editor has one craft slot, not named slots.

[1.0.2]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.2
[1.0.1]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.1
[1.0.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.0
[1.1.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.1.0
