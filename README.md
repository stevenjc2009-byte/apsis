# APSIS — Orbital Flight Simulator

A 2D orbital flight simulator for the Nintendo 3DS, in the mould of *Spaceflight
Simulator*: build a rocket part by part, launch it, and fly real patched-conic
transfers across an eight-body solar system.

Written from scratch in C for devkitARM. No engine, no borrowed code beyond Box2D
for the rigid-body step. Built and measured against an **Old 3DS** — one 268 MHz
ARM11 core, 6 MB of VRAM — from the first commit.

**APSIS** is the point in an orbit of greatest or least distance from the body
being orbited: the root of *apoapsis* and *periapsis*.

---

## Install

Get the files from the [latest release](https://github.com/stevenjc2009-byte/apsis/releases/latest).

**CIA (recommended).** Copy `apsis.cia` to your SD card and install it with FBI.
It appears on the HOME menu as *APSIS*.

Or skip the SD card entirely — scan this with FBI's *Remote Install → Scan QR Code*
and it downloads `apsis.cia` straight to the console over Wi-Fi:

![QR code for the apsis.cia download](gfx/qr.png)

**3DSX.** Copy `apsis.3dsx` to `/3ds/apsis/apsis.3dsx` on your SD card and launch
it from the Homebrew Launcher.

Both builds are the same game. The CIA installs as title ID `000400000A591500`
(UniqueId `0xA5915`) — if you have other hand-picked homebrew installed, check FBI's
title list for a collision before installing.

The game writes to `sdmc:/apsis/` and creates the folder on first run.

---

## Updating

Once APSIS is installed you do not have to come back here. **UPDATE** on the title
screen asks GitHub what the newest release is, and if there is one, downloads and
installs it on the console — then relaunches into it. Nothing is left on the SD
card afterwards; the `.cia` is streamed straight into the install and never
written to a file.

It needs three things, and says so plainly when one is missing:

- **Wi-Fi.** The failure reads as a connection error and A retries it.
- **The CIA build.** A `.3dsx` launched from the Homebrew Launcher does not have
  the rights to install a title, so UPDATE greys out and the panel explains why.
  Update a `.3dsx` by downloading the new one yourself.
- **Custom firmware that permits unsigned titles** — the same thing that let you
  install APSIS in the first place.

A failed update cannot leave a broken APSIS behind: the install is cancelled on
every error path, and the version you are running is untouched until the new one
is committed.

---

## Controls

### Title screen

| Input | Does |
|---|---|
| D-pad up/down, circle pad up/down | Move the selection (wraps) |
| A | Choose FLY, BUILD, UPDATE or QUIT |
| START | Quit APSIS |

**UPDATE** opens the updater panel — see [Updating](#updating) below. Inside it,
A asks GitHub again (or starts the download once one is offered) and B goes
back. B and START both refuse while a download is running, on purpose.

### Flight

| Input | Does |
|---|---|
| D-pad up / down | Throttle in / out (ramped, hold it) |
| D-pad left / right | Steer — engine gimbal, and RCS torque if RCS is on |
| A | Stage: fire the deepest decoupler in the flown craft — and ask any packed parachute on it to open (refused at or above 300 km or 250 m/s, so ascent staging is always a no-op) |
| Y | Toggle RCS on/off (off by default) |
| X **held** | Translate modifier — the circle pad becomes the RCS translation stick and the camera stops panning |
| Circle pad | Pan the camera |
| L / R | Zoom in / out — surface to interplanetary |
| L + R together | Switch which craft you are flying (clears any manoeuvre node) |
| Y | Time warp **up** one step (C-stick up also works on a New 3DS) |
| SELECT + Y | Toggle RCS on/off |
| SELECT + X | Toggle landing legs out/in |
| B | Time warp **down** one step |
| START or SELECT | Pause — **Resume**, **Save**, **Options**, **Quit to title** |

Launches happen from a proper pad: a concrete slab under the rocket and a
lattice service tower beside it, drawn at the spawn site whenever it is in
view, lit with the same day/night term as the ground.

**The pause menu is where you save without ending the flight.** Up/down chooses, A
selects, B resumes. OPTIONS opens the sound row (LEFT/RIGHT adjusts). The whole
simulation stops while it is open, which is why the save can afford its ~50 ms, and
the menu reports what the write actually returned rather than that it was attempted.
Quitting saves too — leaving the flight scene always has.

**Manoeuvre nodes are on the touchscreen.** Tap anywhere outside the narrow
left-hand time column to place a node on your current orbit. Drag horizontally for
prograde/retrograde delta-v and vertically for normal; drag in the time column to
slide the node around the orbit — a full-height drag is one revolution. A *tap* in
the time column clears the node. Placing gets the big target and clearing gets the
narrow one, deliberately: clearing is the destructive one.

Time warp refuses to go up when it would be unsafe — under thrust, deep in an
atmosphere, or with a periapsis inside the air. That is not a bug; the ceiling is
shown on the HUD as `x<level> <current>/<max>`.

### Getting started

The title screen's **PLAY** button opens the world list — four worlds. Tap an
occupied world to open its rocket in the builder; tap an empty one to name it
(on the touch keyboard) and CREATE it, which takes you straight into the
builder. **DELETE** arms a delete pass: the next occupied world tapped is
erased, and the arm clears after one use. The active world is what every save
and every flight reads and writes.

**OPTIONS** holds the sound volume (tap − or +; it applies immediately and is
remembered) and the updater. **QUIT** leaves APSIS.

### Builder

The build editor uses both screens for what each is good at. The **top screen is
the part browser**: a slim category rail down the left edge (TANKS, ENGINES,
UTILITY — a part's category comes from `data/parts.txt`), and the open
category's parts in a grid beside it. Walk the rail with the D-pad, press A to
open a category, move the cursor with the D-pad, and press A to pick a part up.
The **bottom screen is the build canvas**, full time: what you touch is what
moves, so placing and dragging parts is direct manipulation. The canvas sits
inside a quiet VAB interior — wall bands, girders and a roof losing light —
drawn behind the grid so the builder reads as a place rather than a diagram.

| Input | Does |
|---|---|
| D-pad up/down | Move through the category rail (wraps) |
| A | Open the highlighted category / pick up the highlighted part |
| D-pad left (on the leftmost grid column) | Back to the category rail |
| Stylus, tap or drag empty canvas | Place the picked part — snapped to a node if one is in reach, otherwise placed **detached**. With no part picked the same gesture **pans the view** instead |
| Stylus, drag a placed part onto a node | Move it — parts snap to attach nodes. The root part is fixed |
| Stylus, drag a placed part into empty space | Detach it (and everything under it) into its own piece |
| Stylus, tap a part | Select it |
| Stylus, tap a staging row | Select that row in the staging panel |
| Stylus, tap **+** / **−** (canvas bottom-right) | Zoom the build canvas in / out — 6 to 24 px per metre; the datum stays where it is |
| X | Rotate the selected part (or the one being dragged) by 15° |
| Y | Mirror the selected part about the vertical axis |
| B | Back to the rail / abandon the drag / clear the selection |
| A (with a staging row selected) | Link or unlink adjacent stages (merge/split) |
| L | Save the craft to the active world — **asks first** if a save already exists |
| R | Load it back — **replaces** what is on the canvas |
| SELECT | Menu: resume, sound volume, quit to title |
| START | Back to the title screen |

Zoom and pan, and why there is no pinch: the 3DS touch panel is resistive and
reports a **single** point — two fingers average to one meaningless midpoint — so
pinch-to-zoom is physically impossible on this hardware and is not faked. Zoom
lives on the two buttons at the canvas' bottom-right (one tap = one √2 step,
clamped at 6–24 px per metre), panning is a drag on empty canvas with no part
picked up, and the build datum can never be dragged off the screen. Each browser
cell also names its part, truncated to fit with no ellipsis, plus its size
("2X4") when both dimensions are whole metres.

There is one save slot. If it is already occupied, L does not overwrite it straight
away: the canvas asks *OVERWRITE SAVED CRAFT?* and waits for a second L to confirm
or B to cancel. On an empty slot L just saves, because there is nothing to lose.

A craft may hold up to seven detached pieces ("islands") alongside the rocket.
Each launches as its own rigid body: it spawns where you built it and falls under
gravity on its own, exactly like a separated booster. Islands do not share fuel,
engines or staging with the rocket; snap a piece back onto a node pair to weld it
into the rocket again.

---

## Parts

| Part | Size | Mass | Numbers |
|---|---|---|---|
| Tank (tiny) | 2.0 × 1.0 m | 100 kg | 900 kg of fuel |
| Tank (half) | 2.0 × 2.0 m | 200 kg | 1,800 kg of fuel |
| Tank (small) | 2.0 × 4.0 m | 400 kg | 3,600 kg of fuel |
| Tank (medium) | 2.0 × 6.0 m | 600 kg | 5,400 kg of fuel |
| Tank (wide) | 4.0 × 4.0 m | 800 kg | 7,200 kg of fuel |
| Nose cone | 2.0 × 2.0 m | 100 kg | inert — caps a stack |
| Kestrel engine | 2.0 × 1.5 m | 300 kg | 120 kN, Isp 250 s sea level / 285 s vacuum, 5° gimbal |
| Saker engine | 3.0 × 2.0 m | 450 kg | 180 kN, Isp 260 s sea level / 305 s vacuum, 4° gimbal |
| Condor engine | 4.0 × 3.0 m | 700 kg | 300 kN, Isp 270 s sea level / 315 s vacuum, 3° gimbal |
| Separator | 2.0 × 0.5 m | 100 kg | 4,000 N·s separation impulse |
| RCS block | 2.0 × 0.5 m | 80 kg | 4 nozzles, 500 N each |
| Small chute | 2.0 × 1.0 m | 60 kg | 150 m² canopy — drogue at a quarter area, full canopy 2.5 s later; deploys below 300 km and 250 m/s |
| Small legs | 2.0 × 0.5 m | 120 kg | each foot reaches 0.8 m below the part when deployed |
| Docking port | 1.0 × 0.5 m | 60 kg | 3 m magnetic capture per face, docks below 1 m/s closing — two ports facing each other weld their craft into one |

Every joint holds to 4 MN. Past that it breaks — and so does a hard landing, and so
does a reentry that gets hotter than 1,800 K.

### Docking

Two craft join when each has an undocked docking-port face pointing at the other,
they are within 3 m, and they are closing at under 1 m/s. Capture starts a soft
weld — about a quarter of a second of the two bodies bleeding toward their common
momentum while the magnets ease the last of the gap closed — and then the smaller
craft's sections become part of the larger one, fuel included. The dock survives
saving: `world.sav` records which ports are joined. To undock, fire the decoupler
chain that separates the two halves; the pair will not snap back together until
they have drifted beyond capture range once.

---

## The solar system

Eight bodies: the Sun, Mercury, Venus, Earth and the Moon, Mars and Phobos and
Deimos. Placed by running real J2000 orbital elements through the same Kepler
solver a flown craft uses.

Everything is at **1:20 scale** — lengths divided by 20, surface gravity kept real,
periods divided by √20 — so the sky runs about 4.47× faster than reality. Earth's
year is 81.7 days, the Moon's month is 6.1, and a 60 km orbit takes 24 minutes at
1.62 km/s. Atmospheres are per-body (Venus 65, Earth 1.225, Mars 0.020 kg/m³ at the
surface); Mercury, the Moon, Phobos and Deimos have none.

Two things to know before you go looking for them. **Phobos's sphere of influence
is smaller than Phobos** — that is true in reality too, and at this scale it means
patched conics can never hand your craft over to it. And crossing an SOI boundary
under heavy time warp is late by up to a frame of warped time; your position and
velocity stay exact, only the acceleration history is approximated.

---

## Files on the SD card

Everything lives in `sdmc:/apsis/`.

| File | Written by | What it is |
|---|---|---|
| `world.sav` | Flight — on exit, and on **START → SAVE** | The whole scene: clock, craft, orbits, fuel, mission log |
| `craft.txt` | Builder, on **L** | Your saved rocket design |
| `flown.txt` | Flight, on exit | Marker that the tutorial has been shown. Delete it to see the tutorial again |
| `frames.csv` | Every scene | Per-frame timing log. Frame numbering restarts at 1 on every scene entry |
| `scene.txt` | *You*, by hand | Boot straight into a scene — `world`, `editor`, `spike` or `bench`. Read once, then deleted |

**`scene.txt` has a side effect worth knowing:** a scene entered that way exits the
whole application when it is left, instead of returning to the title, because there
is no title to return to. That is deliberate — every measurement run ends by leaving
the scene and reading `frames.csv`, and a build that returned to a menu would never
close the file. In the flight scene "leaving" means START and then **QUIT**; the
other scenes still leave on START alone.

The tutorial runs once, on your first flight: five steps, throttle up through
dropping the spent stage. The marker is written when you leave the flight scene, so
powering the console off mid-flight will replay it.

---

## Building it yourself

Needs devkitPro with devkitARM and the 3DS toolchain. **Build only from the
devkitPro MSYS2 bash prompt** — Git Bash cannot run the toolchain — and keep the
path free of spaces, or `make` dies.

```bash
make
```

produces `apsis.3dsx` and `apsis.smdh`.

```bash
make cia
```

runs the normal build first, then `tools/make_cia.sh`, which drives `bannertool`
and `makerom` over `cia/apsis.rsf` to produce `apsis.cia`.

The simulation layer also builds and runs on the host, with no 3DS involved:

```bash
make -f Makefile.host test
```

2,711 assertions covering Kepler solving, patched conics, trajectory sampling
and its Ap/Pe/SOI markers, welding, staging, damage, debris, thrust, RCS, rails,
warp, manoeuvre nodes, the editor's placement model and its canvas zoom/pan,
craft serialisation, the body table and the celestial rules, SOI hand-off,
landing, heating, parachutes, landing legs, docking, plasma and the near
starfield, the mission log, the world save and the tutorial.

Art and audio are generated, not checked in as binaries you have to trust:
`tools/gen_atlas.py`, `gen_font.py`, `gen_icon.py`, `gen_banner.py`,
`gen_banner_audio.py` and `gen_audio.py` are all deterministic and re-runnable.

---

## Performance

The design budget is **13.0 ms** of work per frame, against the 3DS's 16.71 ms at
59.83 Hz. Measured in Azahar over a 30-minute soak of 108,581 frames: work p50
**0.957 ms**, p99 **3.260 ms**, **0 dropped frames**, and every memory counter flat.
Memory: 2.460 MB of a 32 MB linear heap and 0.732 MB of 6 MB of VRAM, allocated once
at init. Overdraw 2.09× screen mean.

**None of these numbers come from real hardware yet.** Azahar's GPU timer returns a
constant, so every GPU claim in this project is unproven until it runs on a console;
`HARDWARE-TESTS.md` lists the fifty checks that close that gap.

---

## Licence

APSIS is **MIT** — see [LICENSE](LICENSE). Use it, fork it, ship it; keep the notice.

The one piece of code not written for this project is **Box2D** (Erin Catto), vendored
at `external/box2d/` and also MIT — its own licence is at `external/box2d/LICENSE`, and
every change made to it for the 3DS is listed in `external/box2d/APSIS-PATCHES.md`.

Everything else — the physics above the rigid-body step, the orbital mechanics, the
renderer, the part art, the font, the sound and the icon — is original, and the art and
audio are generated by the scripts in `tools/` rather than checked in as binaries you
have to take on trust.

---

## Changelog

[CHANGELOG.md](CHANGELOG.md). This is **1.3.0**.
