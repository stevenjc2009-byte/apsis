# APSIS 1.0.0 — release notes

*Draft. The version number is a default (first release, so 1.0.0); nothing in the
build depends on it — APSIS has no version constant in its source, unlike Hotswap's
`source/version.h`. Change it here and in the asset filenames if you want a
different one.*

**Downloads:** `apsis.cia` (install with FBI) or `apsis.3dsx` (Homebrew Launcher).
Both are the same game.

---

## What it is

A 2D orbital flight simulator for the Nintendo 3DS, in the mould of *Spaceflight
Simulator*. Build a rocket in a stylus-driven editor, launch it, and fly real
patched-conic transfers across an eight-body solar system at 1:20 scale.

Written from scratch in C for devkitARM — no engine, nothing borrowed except Box2D
for the rigid-body step — and built against an **Old 3DS** budget from the first
commit: one 268 MHz ARM11 core, 6 MB of VRAM, a 13.0 ms per-frame work target.

## What is in it

**Build.** A stylus editor with a scrolling part palette, attach-node snapping,
15° rotation, mirroring, and a staging panel where you link and unlink stages. Four
parts: a fuel tank, the Kestrel engine (120 kN, 5° gimbal), a separator, and an RCS
block. One save slot on the SD card.

**Fly.** Welded multi-part bodies in Box2D, per-engine thrust and torque, gimbal
steering, RCS translation and torque, fuel burn with sea-level and vacuum Isp,
atmospheric drag, staging that splits one body into two and recomputes both hulls,
and joints that break at 4 MN — under load, on impact, or from reentry heat.

**Orbit.** Kepler solving in double precision with a floating origin, patched
conics with real SOI entry and exit, a drawn trajectory with adaptive sampling, a
map view, a nine-step time warp ladder up to 100,000× that refuses to engage when
it would be unsafe, and touchscreen manoeuvre nodes with a predicted conic.

**The solar system.** Sun, Mercury, Venus, Earth, the Moon, Mars, Phobos and
Deimos, placed from real J2000 elements. Per-body atmospheres and terrain.
Interplanetary transfers with the SOI hand-off exact in position and velocity to
six decimal places. Landing detection with surface persistence, reentry heating
with a glow and a destruction threshold, a per-body mission log, and a world save
that survives a power cycle.

**Around it.** A title screen, a five-step first-launch tutorial, six audio voices,
a 6×8 bitmap font, generated part art, and a per-frame CSV instrument that has been
on since the first week.

## Measured

Azahar, over a 30-minute soak of 108,581 frames:

| | |
|---|---|
| Work per frame, p50 | **0.957 ms** of a 13.0 ms budget |
| Work per frame, p99 | **3.260 ms** |
| Dropped frames | **0** |
| Linear heap | 2.460 MB of 32 MB, flat |
| VRAM | 0.732 MB of 6 MB, flat |
| Overdraw | 2.09× screen mean |
| Host test suite | **2,210 assertions, 0 failures** |
| Binary | text 597,284 · data 7,720 · bss 254,752 |

## What has not been verified

**Nothing in this release has run on a real 3DS.** Every number above comes from
Azahar, whose GPU timer returns a constant — so no GPU claim in this project is
proven yet, and the frame times are CPU-side work, not a measured framerate on
hardware.

`HARDWARE-TESTS.md` lists **fifty** checks that close that gap, each with what PASS
and FAIL look like. The ones that matter most for a first release:

- **H50 — does the CIA install and boot at all.** Its identity is verified byte by
  byte (title ID `000400000A591500`, matching ticket, matching NCCH program ID,
  product code `CTR-P-APSS`), but Azahar will not boot a `.cia`, so the install path
  is completely untested.
- **H48 — does the game make a sound.** Azahar has no dumped DSP firmware, so it
  runs silent there. All six audio cues are proven *wired* by runtime counters; not
  one of them has been *heard*.
- **H47 — the worst case on an Old 3DS**: 150 parts, full throttle, in atmosphere,
  debris live, dense terrain.

## Known, and deliberate

- **The camera does not follow the craft.** It pans and zooms on your input only.
- **Phobos's sphere of influence is inside Phobos**, as in reality, so patched
  conics can never hand a craft to it.
- **There is no manual save button in flight.** The world is saved when you leave
  the flight scene; powering the console off mid-flight loses that session — and
  replays the tutorial, since its marker is written at the same moment.
- **The builder has one unnamed save slot** and overwrites without asking.
- **The default rocket rolls slowly on its own** and is torn apart by drag at about
  3.8 km if you hold full throttle all the way up. Throttle back, or build a better
  one.
- **Crossing an SOI boundary under heavy time warp is late** by up to one frame of
  warped time. Position and velocity stay exact; only the acceleration history is
  approximate.
