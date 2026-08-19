# Changelog

All notable changes to APSIS. Format loosely follows
[Keep a Changelog](https://keepachangelog.com/); versions follow
[Semantic Versioning](https://semver.org/).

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

[1.0.1]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.1
[1.0.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.0
