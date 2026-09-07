# APSIS 1.5.0 — release notes

**Downloads:** `apsis.cia` (install with FBI) or `apsis.3dsx` (Homebrew Launcher).
Both are the same game.

<https://github.com/stevenjc2009-byte/apsis/releases/tag/v1.5.0>

![QR code for the apsis.cia download](gfx/qr.png)

The QR encodes the `apsis.cia` download link exactly — scan it with FBI's *Remote
Install → Scan QR Code* to pull the title straight onto the console over Wi-Fi.
Running 1.1.0 or later? Just press **UPDATE** on the title screen.

## Get out and walk around

Land a crewed craft, hold **SELECT** and press **B**, and an astronaut climbs out
of the hatch and stands a few metres away. The circle pad walks them at 2.4 m/s
with a stride that advances by distance covered rather than by time, so the boots
do not skate. The camera follows the astronaut instead of the rocket, and every
rocket control is dead while they are outside — no throttle, no staging, no
chute, no legs — because they are standing next to it. Walk back within range and
the same chord puts them aboard. Try it in a probe-cored craft and it says
**NO CREW ABOARD - CANNOT WALK**: a probe core commands a rocket, but there is
nobody inside it to get out.

## The bottom screen flies the rocket

In flight the touch screen is an instrument panel instead of a repeat of the top:
**FUEL**, **POWER** and **THROTTLE** gauges over altitude, vertical speed, orbital
speed, thrust-to-weight, mass and skin temperature.

The power gauge is fed by an entirely new **ELECTRICAL** category. Batteries
store, solar panels charge at a rate that follows the real sun angle (the footer
prints **SUN n%**), RTGs charge regardless of sunlight, and probe cores, RCS and
reaction wheels draw. An unmanned craft whose bank runs flat prints
**BUS DARK - NO CONTROL** and stops answering until something charges it.

## Seventeen more parts — 31 to 48

Fuel gains the 1 m ladder that was missing (**Slim Tank** at 1x1, 1x2 and 1x3),
so that width finally has small, medium and large like the others. Structural
gains **Block One / Two / Four** — solid bolted plate rather than the girder's
open lattice. Command gains a 1-crew **Lander Can**, a 3-crew **Heavy Capsule**
and two **Probe Cores** that fly a rocket with nobody aboard. Utility gains a
**Drogue Chute** and a **Dock Ring**. The new **ELECTRICAL** rail holds two
batteries, two solar panels and an RTG.

Every new family got its own art, so nothing ships looking like a fuel drum:
solar panels are blue cell grids in dark frames, batteries are cell stacks with a
charge stripe, the RTG has cooling fins, probe cores are instrument decks with a
sensor eye.

## The VAB is a building, not a backdrop

A stepped assembly hall stands opposite the service tower — a high bay behind an
assembly bay, with a roof beacon and a hazard band across the doors. Its outline
goes into the physics world as a static chain whenever a craft comes near, so a
rocket flown into it hits a wall. Every vertex is planted at its own longitude's
terrain radius, so the building sits on the curve rather than cutting a chord
through it.

## Crashes explode, and speed decides

Below **4 m/s** nothing happens — set down gently and you have landed. Between 4
and 12 m/s the joins shed and the rocket falls apart. At **12 m/s and above the
craft is DESTROYED**: the parts are gone the frame it happens, replaced by a
fireball that grows and fades over about a second and gets visibly bigger the
faster you were going. The launch site does not rebuild itself until the fireball
has burned out, so you see the thing you did.

## Builder and UI

**LAUNCH** in the builder saves the craft to the active slot and flies it
immediately — no detour through the title — and it only hands over once the save
has actually completed. Every control is now a bevelled plate that visibly
presses under the stylus, so a tap that did nothing can be told from a tap that
missed, and LAUNCH is the one accented control on the screen. Drag a part off the
bottom of the screen to delete it, and **FLIP** mirrors a selected part for fins
and anything else that belongs on the other side of the stack.

**OPTIONS** is a real settings screen now — volume, particles, trajectory,
metrics — every row wired to something a running frame reads, and every change
written to `apsis/config.txt` the moment it is made. **CHECK FOR UPDATE** is a
button you can tap that comes back with **UP TO DATE** or **UPDATE AVAILABLE**
and both version numbers.

Engine flame is a layered plume with shock diamonds in vacuum instead of a
triangle, separators throw a spreading puff of debris, and docking and landing
gear both announce themselves in the footer instead of working silently.

## Two bugs worth naming

**Things vanished from view.** The astronaut was invisible unless you zoomed
right in, and the launchpad and the VAB disappeared when you flew off to the
left. All three were the same mistake in three places: the test that decides
whether something is worth drawing measures from the middle of the screen, but it
was being handed a position measured from the corner, which shifted the accept
band by half a screen. Measured and red-armed — a build differing only in that
one call draws bare regolith where this one draws the pad.

**The updater blamed your console for a bad download.** Any failed install
printed "needs CFW with signature patches", including a download that was simply
truncated — sending people with perfectly healthy CFW off to reinstall firmware
that was never the problem. It now tells the two apart.

## Install

- **CIA**: copy `apsis.cia` to the SD card and install with FBI, or scan `qr.png`
  with FBI's Remote Install. Running 1.1.0 or later? Press **UPDATE** on the
  title screen and the console fetches this release itself.
- **3dsx**: copy `apsis.3dsx` to `sdmc:/3ds/` and launch from the Homebrew
  Launcher.

Built clean from scratch: **0 warnings / 0 errors** under `-Wdouble-promotion`.
Host test suite: **3,739 passed / 0 failed**.

## What has not been verified

- **This release has never run on a real 3DS.** Everything below it was verified
  in the Azahar emulator, which does not reproduce the real ARM11's cache
  behaviour or the actual panel. `HARDWARE-TESTS.md` lists **33** checks a
  console still has to answer.
- **H33** — whether the re-entry glow stays fixed to the velocity vector on a
  tumbling craft — is blocked in the emulator and unanswered.
- The `titleInit` state reset is defence-in-depth with no reachable path that
  exhibits it; five runtime probes could not read it back, so it is reasoned,
  not measured.
- EVA, docking, the electrical bus and the crash thresholds are all
  emulator-measured. Real touchdowns, real captures and a real crash on hardware
  are still owed.
- Carried from earlier releases: Phobos's SOI lies inside Phobos; SOI crossings
  under heavy warp can be late by one warped frame; the self-updater's
  download-and-install path has never run end-to-end on a console with signature
  patches — this release is its next chance.

Full detail in [CHANGELOG.md](CHANGELOG.md).
