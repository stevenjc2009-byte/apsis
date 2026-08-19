# Changelog

All notable changes to APSIS. Format loosely follows
[Keep a Changelog](https://keepachangelog.com/); versions follow
[Semantic Versioning](https://semver.org/).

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

[1.0.0]: https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.0.0
