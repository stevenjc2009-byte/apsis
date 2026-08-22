# APSIS 1.3.0 — release notes

**Downloads:** `apsis.cia` (install with FBI) or `apsis.3dsx` (Homebrew Launcher).
Both are the same game.

<https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.3.0>

![QR code for the apsis.cia download](gfx/qr.png)

The QR encodes the `apsis.cia` download link exactly — scan it with FBI's *Remote
Install → Scan QR Code* to pull the title straight onto the console over Wi-Fi.
Running 1.1.0 or later? Just press **UPDATE** on the title screen.

## The rocket gets a paint job, legs that move, and a steady frame

Three waves land in this release:

- **Every part sprite repainted at double resolution.** The parts atlas now
  rasterises at 16 texels per metre instead of 8, and every family was redrawn
  from flat colour ramps into SFS-style machined metal. Engines are proper bell
  nozzles — mount plate, turbopump deck, throat shadow, cooling-channel grooves,
  a lit exit lip. Tanks carry a metallic vertical sheen with bright rim rings
  and a mid-height weld seam; decouplers wear hazard-yellow double rings; RCS
  nozzles moved to the edge centres they actually fire from; parachute cans
  dome over the packed canopy; landing legs became true see-through A-frames;
  docking ports grew concentric capture rings with alignment ticks. Sprites
  magnify crisp while zoomed-out craft keep anti-aliased edges, so the old
  blurry, low-poly look is gone without new jaggies at distance.
- **Landing legs deploy in front of you.** The SELECT+X chord used to flip a
  switch no renderer read. Legs now visibly extend: two struts and a foot pad
  grow out of every leg part over about 0.8 s, cruising then easing to a stop
  like a real actuator — in flight and mirrored in the builder, which ghosts
  each leg's full reach beside every placed leg part before you commit. The
  physics contact point rides the same animated fraction, so the spring-damper
  pushes exactly where the pads on screen touch: the craft settles on its feet,
  not on last frame's knees.
- **The periodic menu glitch is fixed.** The frames.csv debug logger wrote to
  the SD card from inside the render loop; when one of those writes hit a slow
  card operation the whole frame loop stalled for hundreds of milliseconds —
  the half-second stutter, worst on the title menu. Rows now buffer in memory
  and a worker thread flushes them out roughly every ten seconds; a clean exit
  drains everything first, and the CSV format itself is unchanged.

Host test suite on this tree: **2,724 passed / 0 failed**. Device build:
**0 warnings / 0 errors**.

## Install

- **CIA**: copy `apsis.cia` to the SD card and install with FBI, or scan `qr.png`
  with FBI's Remote Install. Running 1.1.0 or later? Press **UPDATE** on the
  title screen and the console fetches this release itself.
- **3dsx**: copy `apsis.3dsx` to `sdmc:/3ds/` and launch from the Homebrew
  Launcher.

## What has not been verified

- The new art on real hardware: tank sheen, engine bells and leg silhouettes
  are host- and emulator-measured but not yet soaked on a console screen;
  `HARDWARE-TESTS.md` lists what a device still has to answer.
- Animated-leg touchdowns at frame rate: the contact point tracks the drawn
  pads in tests and emulation, but a real landing on hardware is still owed.
- The worker-thread CSV logger has been exercised in emulation only.
- Carried from earlier releases: Phobos's SOI lies inside Phobos; SOI crossings
  under heavy warp can be late by one warped frame; the self-updater's
  download-and-install path (since 1.0.2) has never run end-to-end on a console
  with signature patches — this release is its next chance.

Full detail in [CHANGELOG.md](CHANGELOG.md).
