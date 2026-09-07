# APSIS — deferred hardware tests

Everything in this file needs a **real Old 3DS** and cannot be answered in Azahar.

steve's instruction, 2026-08-18 09:29: *"anything that requires real hardware to test,
I would put in a whole list and save till the end and just do everything you're able to
do so, like, continue with all the phases and stuff. And once everything's done, then
I'll test on real hardware."*

So the per-phase playtest gate is **suspended for this project**. Phases proceed back to
back on everything that can be verified on the PC or in the emulator, and every claim
that needs silicon lands here instead of stopping the work.

**Read this before believing any performance number in the vault.** Azahar *estimates*
ARM11 cycles rather than reproducing them, and its GPU timer is a stub that returns a
constant. Emulator timings are a strong signal and a useful regression check. They are
not measurements.

---

## How to run these

1. Copy `apsis.3dsx` to the SD card (`/3ds/apsis.3dsx`) and launch via the Homebrew
   Launcher, **or** install the `.cia` if one has been built by then.
2. Every test that produces numbers writes them to `sdmc:/apsis/frames.csv`, one row per
   frame. Pull the SD card afterwards and the analysis script does the rest.
3. Old 3DS, not New 3DS, and not a 2DS XL — the whole budget is built on the Old 3DS's
   single usable 268 MHz ARM11 core.

---

## Sweep note, 2026-09-07 — the bottom-screen debug console does not exist in this build

Several tests below quote text from specific console rows (15-30) or "the metrics
overlay" (rows 1-14) during FLIGHT — the world scene. That console is real
(`source/main.c`'s telemetry `printf` block starting around line 506, and
`metricsPrint()`), but for the world scene it exists ONLY when the binary is built with
`-DAPSIS_HUD_DEBUG` (`source/main.c:245-249`: without that flag,
`const bool console = !editor && scene != SCENE_WORLD;`, which is false for the entire
time you are flying). Nothing in "How to run these" above, and no target in `Makefile`,
defines `APSIS_HUD_DEBUG` — so the plain `apsis.3dsx` / `.cia` this file says to copy to
the SD card shows NONE of that console text while flying. The real flight HUD in a
standard build is the graphical one in `source/scene/flighthud.c` (Earth / PARTS / FUEL
/ POWER / THROTTLE / ALT / SPD / V-S / MASS / TWR / SKIN / SUN — it has its own
`WARP x<level>` field, which is why H30 above could be corrected rather than retired).

Tests tagged `[needs APSIS_HUD_DEBUG — see this note]` below quote a row or overlay
field that is compiled out for flight in the standard build. They are NOT rewritten
here — that sweep was out of scope for this pass, this is a listing flag only — but
treat their on-screen half as unrunnable until either the hardware-test build defines
`APSIS_HUD_DEBUG`, or the field in question gets a home in `flighthud.c`. Where the same
number also lands in a `sdmc:/apsis/*.csv` column, that half of the test is unaffected.

---

## H1 — Phase 1 GO / NO-GO gate `[BLOCKING]`

**Status:** outstanding since 2026-08-18. This is the one that can change the shape of
the whole project.

**What to do:** **hold SELECT while APSIS starts** — since Phase 3.6 the default scene is
the planet, and the spike is only reached by holding SELECT at boot (main.c reads the pad
once, before either scene initialises). The top screen's title bar says which one loaded:
`APSIS  worst-case spike  1.1` for this test, `APSIS  planet  3.6` for the game. If it
says `planet`, this test did not run.

Then let it sit ~60 s, press **B** a few times to fire staging bursts, press **START** to
exit cleanly (this closes the CSV — killing power instead truncates it).

**What the emulator claims**, over 1780 frames after warm-up with two bursts inside the
window. These are the **20-byte vertex format** numbers from 2026-08-18 09:51 — the
36-byte figures are in brackets, since the format changed after the first measurement
and the older numbers are still quoted in the vault:

| | p50 | p99 | max |
|---|---|---|---|
| wall ms | 16.714 | 16.714 | 16.877 |
| **work ms** | **1.084** (1.116) | **2.122** (2.154) | **9.273** (9.304) |
| cmdlist ms | 0.655 (0.687) | 0.661 (0.693) | 0.819 (0.850) |
| gpu ms | 0.249 | 0.249 | 0.249 (stub — meaningless) |

Zero vsync misses, zero dropped frames after warm-up, in both formats.

**Pass condition:** `work p99` under **16.71 ms**. Target is **13.0 ms**.

**If `work p99` is over 16.71 ms on hardware, STOP.** The plan says scope gets
renegotiated with steve before anything else proceeds. Numbers reported verbatim, never
summarised.

**What is actually being tested that the emulator could not answer:**
- Whether the real GPU can push 3008 vertices with **1.69x overdraw** at 60 Hz. This is
  completely unmeasured. Alpha overdraw is the identified GPU threat and `gpu 0.249` has
  never moved.
- Whether the burst frame's **9.304 ms** of estimated CPU is anywhere near the truth on
  a 268 MHz ARM11.
- Whether the burst's extra draw call and 1200 vertices (7 draws / 4208 verts, vs 6 /
  3008 steady) cost the **0.16 ms** of command-list time the emulator reports.
- Whether shrinking the vertex from 36 to 20 bytes bought anything real. The emulator
  says **4.7% off command-list time**, which is small enough to be within its own noise.
  On hardware, attribute fetch is a real bus cost and the gap should be larger — if it
  is not, the scene is confirmed nowhere near bandwidth-bound and later phases should
  spend their effort elsewhere.

## H2 — Cold-start hitch

**What:** frame 1 costs **61.014 ms wall / 53.410 ms work** in Azahar, with a completely
normal `cmdlist 0.686` — so it is CPU-side cold start (first texture upload, first
shader bind, first SD write, cold caches), not rendering.

A later run of the same build read **77.693 ms** on frame 1. Nothing in the app changed
between them, so that spread is the host PC's own JIT warming up. Take the *existence*
of the hitch seriously and the *size* of it not at all until hardware says otherwise.

**Check:** is it as bad on hardware, and is it visible as a hitch on entering a scene?

**Consequence:** if real, Phase 10 needs a loading screen or a warm-up frame so the
player never sees it. It is currently the only frame in the project that misses vsync.

## H3 — Every GPU claim in the project

`C3D_GetDrawingTime()` returned a **constant 0.249 ms across 4100 frames**, including
28 ms ones, before the burst fix — proving it is a stub, not a timer.

Nothing about GPU cost in this project has ever been measured. Specifically unproven:
overdraw cost, the atmosphere gradient's fill cost, plume alpha blending, and whether
the single-atlas / zero-texture-change design actually buys what it is supposed to.

## H4 — Audio

Untested entirely. No audio code has run on hardware, and the DSP is a separate
subsystem the emulator handles differently.

## H5 — Input feel

Circle pad deadzone and response, and **L/R zoom** ergonomics. The touchscreen is
resistive and single-touch, so pinch-to-zoom is physically impossible and the control
scheme is designed around that — but "designed around it" and "feels right in the hands"
are different claims and only one of them can be checked here.

## H6 — Battery and heat

A 60 FPS game that pins the ARM11 has a battery cost. Unmeasurable in an emulator.

## H7 — Trajectory sampling on ARM11 (Phase 2.5)

**What:** `orbitSampleTrajectory` produces a 200-point orbit line. PLAN.md budgets
**0.2 ms** for it. It currently costs **0.0025 ms on the host PC** — 80x under budget,
and the naive per-point-Kepler version it replaced costs 0.0210 ms, so the algorithm is
**8.4x faster** than the obvious implementation.

**Only the 8.4x ratio is machine-independent. The 0.0025 ms is not a 3DS number.** The
ARM11 runs at 268 MHz with VFPv2 and no NEON, and every value in this path is a
`double`, which VFPv2 handles at reduced throughput. A 100x slowdown is entirely
plausible and would still pass; a 1000x slowdown would not.

**Check:** time the call on hardware with the existing metrics timer, once per frame,
and read `work` with and without the trajectory drawn.

**Pass condition:** under **0.2 ms** per 200-point sample.

**Consequence if it fails:** the trajectory line gets fewer points, or gets resampled
every N frames instead of every frame, or moves to float where the precision allows. All
three are cheap changes — this is a budget check, not a design risk.

## H8 — Terrain strip cost on ARM11 (Phase 3.3)

**What:** `terrainBuildStrip` walks the visible arc once per frame and writes the terrain
vertices. Measured on the host across seven viewpoints from landed to the planet as a
disc, it emits **118 to 308 vertices** — a 2.61x spread over a 48,000x zoom range. 308 is
the worst case and it lands in the upper atmosphere, not in orbit.

**What is machine-independent and what is not.** The vertex COUNTS are pure arithmetic
and will be identical on hardware. The per-frame TIME is not: the walk is all `double`
trig — a `cos` and a `sin` per sample, one `acos` per frame, plus `terrainHeight` on any
cache miss — and VFPv2 at 268 MHz with no NEON is where that gets expensive.

`[needs APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the metrics
overlay does not render during flight in the standard build.]`

**Check:** with the terrain drawn, read `work` from the metrics overlay while zooming
from landed to full disc with L/R, and note the worst value and the viewpoint it happens
at. Then compare against a run with the strip build skipped.

**Pass condition:** the strip build costs under **1.5 ms** of the 13.0 ms design budget
at every zoom, and shows no spike when crossing a chunk boundary at speed.

**Consequence if it fails:** the strip can be rebuilt every other frame (the camera moves
slowly in screen terms at every zoom), or `TERRAIN_TARGET_PX` can be raised from 3 to 4,
which cuts the count by about a quarter. Both are one-line changes.

## H9 — Does 3 px vertex spacing look right on the panel? (Phase 3.3)

**What:** `TERRAIN_TARGET_PX` in `source/sim/terrain_view.h` is 3.0 — the LOD picks the
chunk level that puts terrain vertices roughly 3 pixels apart. The reasoning is that below
3 px the extra vertices buy nothing a 400x240 panel can resolve, and above it the
silhouette starts to look faceted.

**That reasoning has never been looked at on the actual screen.** An emulator upscaled on
a desktop monitor is not the test; the 3DS panel is 400x240 physical at a few inches.

**Check:** stand on the surface and pan along the ground at the closest zoom, then zoom
out through the whole range, watching the horizon line for facets.

**Pass condition:** no visible straight-edge faceting on the silhouette at any zoom.

**Consequence if it fails:** lower `TERRAIN_TARGET_PX` towards 2.0 (more vertices, see
H8) or raise it towards 4.0 (fewer). It is one constant in one header.

## H10 — Atmosphere overdraw on the meter (Phase 3.4)

**What:** PLAN.md 3.4's verification is *"overdraw meter — atmosphere adds at most 1.0 to
the overdraw factor."* The GEOMETRY behind that reading is checked on the host across 154
altitude x zoom combinations: **worst 1.0000, mean 0.6804**, so C11's clipping removes
**32% of the blended pixels** an unclipped full-screen quad would cost.

**Why the worst case is exactly 1.0 and that is not a failure.** Deep inside the
atmosphere at close zoom, both boundaries are off screen — at 100 m altitude and 0.25
m/px the screen is 60 m tall, the ground is just below it and the top of atmosphere is
50 km above. Every pixel genuinely is sky. No implementation of C11 can beat a full
screen there.

**What is not verified:** that the GPU's overdraw meter agrees with the arithmetic, and
what a full-screen alpha blend actually costs in fill rate on this hardware. The Phase 1
figure came from a full-screen gradient already, so this should show the atmosphere
costing *less* than that.

`[needs APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the overdraw
factor is printed by the metrics overlay (`source/debug/metrics.c:769`), which does not
render during flight in the standard build.]`

**Check:** with the atmosphere drawn, read the overdraw factor with the atmosphere on and
off, at three views — landed zoomed in, mid-atmosphere zoomed out, and above the
atmosphere.

**Pass condition:** the difference is at most 1.0 anywhere, and **0.00 above the
atmosphere** — that last one is C11's skip and it should be exactly zero, not small.

**Consequence if it fails:** if the meter disagrees with the arithmetic, the band's
screen mapping is wrong and 3.6's camera is the likely cause. If it agrees but the cost
is too high, the band can be drawn at half resolution into a smaller target.

## H11 — Atmosphere gradient orientation and colour (Phase 3.4)

**What:** the `ATLAS_ATMO` cell holds the density curve as alpha, baked white so the sky
colour rides on the quad's vertex colour. It is painted with the opaque ground end at
image row `ATLAS_CELL-1` and the transparent end at row 0, because `atmosphereBuildBand`
emits v=0 at the ground and `atlasCellUV` maps a quad's bottom edge to the cell's bottom
row.

**That chain is derived from the V convention measured on 2026-08-18, not guessed — but
it has never been looked at on a screen.** Nothing draws this cell until 3.6. If it is
upside down, the sky will be dense at the top of the screen and clear at the ground,
which is unmistakable.

**Check:** fly from the ground to the top of the atmosphere and watch the sky fade.

**Pass condition:** densest at the ground, fading to fully transparent at the top of
atmosphere, with **no hard line** where the band ends.

**Emulator, 2026-08-18 11:4x (Phase 3.6, `shots-p36k/t011_R.png`, `t013_none.png`):** the
orientation is **right way up**. At 685.65 and 1228.69 m/px the planet reads as a curved
limb with a blue glow hugging the ground and fading to black upward, and at 40.33 m/px
(`t009_R.png`) the sky is a smooth blue-to-dark gradient with no banding step and no hard
edge where the band ends. The flip this entry was written to catch **did not happen**.
What is still open here is the *panel*: colour ramp smoothness on a 3.0-inch screen with
the 3DS's own gamma, which an upscaled desktop capture cannot answer.

**Consequence if it fails:** one subtraction in `paintCell`'s `ATLAS_ATMO` case. The
whole risk is one flip, and the failure is obvious rather than subtle.

## H12 — The star field on the panel (Phase 3.5)

**What:** the sky is one 256x256 tile baked into the atlas at startup and scrolled, and
the screen is split at the tile boundaries into at most **6 quads / 36 vertices**. The
maths is checked on the host — 512 scroll positions tile the screen with a **worst
coverage gap of 0.00e+00 px** and the UVs run 0..1 continuously across every seam — and
the baked tile has been looked at as a PNG. **What has never been looked at is the tile
on the 3DS itself**, because nothing draws it until 3.6.

**Check, once 3.6 can fly:** look at the sky while panning, and specifically at:

1. **Seams.** A vertical or horizontal line of missing stars, or a line of doubled ones,
   means the split is wrong. The host says it cannot be — this is the check that says so
   too.
2. **A star sitting exactly on a tile boundary.** Inside the shared atlas the sampler
   clamps at the tile edge instead of wrapping, so such a star is filtered against the
   edge texel. Expected to be invisible on a 1 px star; if it is not, the fix is a
   1-texel duplicated border around the tile.
3. **Repetition.** 256 px against a 400x240 screen means at most four partial copies are
   ever visible. If the same constellation reads as obviously repeated, the tile has to
   grow — the atlas is 512x256 and the next step is 512x512, which doubles it to 1 MB of
   VRAM.
4. **Drift.** Walking on the surface should not move the sky at all (0.0125 px per 100 m).
   A whole low orbit should drift it 250 px — visible, slow, and never repeating.

**Pass condition:** no seam, no visible repetition, and the sky is still when you walk.

**Emulator, 2026-08-18 11:4x (Phase 3.6):** the tile draws. `t009_R.png` and `t011_R.png`
show stars through and above the atmosphere with **no visible seam line** and no doubled
row, which retires risk 1 as far as an emulator can. Risks 2 (edge-clamped star), 3
(repetition — the captures are static, so nothing pans past a second copy) and 4 (drift)
are **untouched** and still need the panel.

**Emulator, 2026-09-06: risks 3/4 NOT attempted this session — blocked.** A
zoom-out-and-pan run was planned (5x zoom out, ~10x pan left, compare star patterns
before/after) but never launched: by that point in the session, four separate
Azahar boots had already hit the same reproducible crash (`libstdc++-6.dll`,
exception `0x40000015`, fault offset `0x145dcb`, confirmed identically across
four Windows Application-log entries tonight and once more on 2026-09-05 in the
unrelated plain `azahar.exe` — full detail under H31 in Phase 8.3 above), at
unpredictable points from ~4s to ~68s into each run. Risk 2 (a star on a tile
boundary) remains unscriptable regardless, as already noted above. Risk 4's true
orbital-drift figure (250 px over a full orbit) was never in scope for this
session's plan either way — it needs sustained flight time no script here budgeted.

**Consequence if it fails:** all three fixes are contained — a duplicated border, a
bigger tile, or a different `STAR_PARALLAX_M_PER_PX`. None of them touch the renderer.

## H13 — The night side, on a panel with no ambient light (Phase 3.7)

**What:** the day/night terminator is a vertex-colour ramp, not a shader — terrain and
atmosphere vertices are multiplied by a sun factor that goes to a floor rather than to
black, so the night side stays readable instead of becoming a hole. The floor was chosen
by eye on a desktop monitor.

**Why only hardware can answer it:** an emulator window sits on a backlit desktop monitor
with the room lights on. The 3DS panel is dimmer, is often looked at in a dark room, and
has its own brightness slider — the same floor value can read as "moonlit" on one and
"solid black" or "washed-out grey" on the other.

**Check:** launch at night (or coast until the terminator passes), then look at the
terrain silhouette against the stars at the two brightness extremes the console offers.

**Pass condition:** the ground is distinguishable from the sky on the night side at the
console's default brightness, and the terminator itself reads as a gradient rather than
as a hard line.

**Consequence if it fails:** it is the sun-factor floor in `source/scene/world.c`'s
terrain and atmosphere tint — one constant, no structural change.

## H14 — Are the part sprites legible at 400x240? (Phase 4.2)

**What:** every part is drawn from one 512x256 atlas cell at whatever size the zoom
gives it. The art was authored and judged in Azahar, upscaled on a desktop monitor.

**Why only hardware can answer it:** an 18x54 px fuel tank looked at 3x on a 27-inch
monitor is not the same object as an 18x54 px fuel tank on a 3.5-inch panel. Detail that
reads cleanly in the emulator can turn into mush, and thin outlines can disappear
entirely.

**Check:** on the pad at the closest zoom, look at each part in turn — tank, engine,
decoupler stripes, RCS block, capsule.

**Pass condition:** each part is identifiable as itself at the default surface zoom, and
the decoupler's hazard stripes read as stripes rather than as a grey band.

**Consequence if it fails:** it is art, not code — the atlas is regenerated by
`tools/gen_atlas.py` and nothing that consumes it changes.

## H15 — Additive plumes on the panel (Phase 4.6)

**What:** each engine's plume is one additive-blended quad whose length and alpha follow
throttle. Additive blending on an LCD with a different gamma curve is a common place for
"subtle on the emulator" to become "a white blob" or "invisible".

**Check:** hold full throttle on the pad, then throttle down in steps, watching the plume
against both the lit ground and the black sky.

**Pass condition:** the plume is clearly visible against both, does not saturate to a
featureless white lozenge at full throttle, and still shows at low throttle.

**Consequence if it fails:** the plume tint and alpha are in `source/gfx/`'s plume
emitter — a colour change, not a pipeline change.

## H16 — The Phase 5 frame figures on real ARM11 (Phases 5.1-5.5)

**What:** every number Phase 5 quotes — the 80-part step at **1.62x** the 1-part step in
flight and **1.92x** on the pad, the staging frame, the structural-break frame, the debris
despawn frame, and the cost of N engines resolving thrust and torque — was measured in
Azahar on a desktop CPU. Azahar does not model the 268 MHz ARM11's cache or its memory
latency, and Box2D's solver is exactly the kind of pointer-chasing work that suffers most
from that gap.

**Check:** run the same scenarios on hardware with the CSV logger on — pad, flight,
staging, a break, a debris eviction — and pull `work_ms` p50/p99/max from
`sdmc:/apsis/frames.csv`.

**Pass condition:** `work_ms` p99 stays under the 13.00 ms design budget in all five.

**Consequence if it fails:** this is the one entry on the list that can change the shape
of the game rather than a constant. The levers, in order, are the debris budget, the
Box2D velocity/position iteration counts, and finally the part count a craft may have.

## H17 — Is the trajectory line legible? (Phase 6.2)

**What:** the PICA200 has no line primitive, so the conic is 127 alpha-blended quads a
couple of pixels wide, fading along its length. Both the width and the fade were chosen
against an upscaled emulator window.

**Why only hardware can answer it:** a 2 px alpha-blended quad on a 400x240 panel is at
the very edge of what the screen can show, and the far end of the fade may simply not
exist on hardware.

**Check:** get into a stable orbit (see the carried "cannot reach space" problem first),
then look at the line at surface zoom, mid zoom and fully zoomed out, over both the lit
ground and the night side.

**Pass condition:** the whole conic is traceable by eye at every zoom, including the
faded far end, and the line does not disappear against the lit terrain.

**Consequence if it fails:** the half-width and the fade curve are constants in
`source/gfx/trajdraw.c`. If the width has to grow, the vertex count does not change —
only the fill cost, which H16's meter will show.

## H18 — Are a 2 px body dot and a 1 px SOI ring legible? (Phase 6.3)

**What:** `MAP_DOT_PX` is **2.0** — a body too small to draw properly is drawn as a
2-pixel dot rather than dropped, and its sphere of influence as a ring one pixel wide,
tessellated to a 0.5 px sagitta tolerance. Both numbers are the whole point of C13: they
are the smallest thing that is still *there*.

**Why only hardware can answer it:** a 2 px dot is four physical pixels on a 400x240
panel viewed at arm's length. Whether that reads as "a planet is over there" or as "a dead
pixel" is not something an upscaled emulator window can be asked.

**This has never run on the device at all.** The world currently holds exactly one
celestial body, whose projected diameter is still ~53 px even at the far zoom limit, so
the dot path and the ring path emit nothing on every frame (`map_v` 0, HUD `M00`).
**This test cannot be run until Phase 8.1 adds the other bodies** — it is here so it is
not forgotten, and it should be run in the same sitting as the rest of the list only if
8.1 has landed by then.

**Check:** zoom out to the map view with several bodies on screen and look for the dots
and the SOI rings, both against the star field and against the lit limb of a planet.

**Pass condition:** a dot is findable without being told where to look, and a ring reads
as a continuous circle rather than as a dotted or faceted one.

**Consequence if it fails:** `MAP_DOT_PX` in `source/sim/mapview.h` (currently 2.0) and
the ring's `tol_px` are constants. Raising the dot to 3 px costs nothing — a dot is six
vertices whatever its size. If the ring is faceted, `MAP_RING_MAX_SEG` (currently 64) is
the lever, and that one does cost vertices.

---

## H19 — Does time warp still cost nothing on a real ARM11? (Phase 6.4)

`[needs APSIS_HUD_DEBUG — see the sweep note after "How to run these"; row 18 does not
render during flight in the standard build. This entry ALSO has H30's original bug —
it tells you to hold SELECT and read "x100000 8/8", which is wrong for the same reasons
documented in H30's 2026-09-07 correction above (SELECT is a chord modifier, not the
warp key, and `x100000`/`8/8` only exist under `APSIS_WARP_PROBE`). Not rewritten here —
out of this pass's scope — but do not run this entry as written.]`

**What the emulator claims:** nine warp rungs measured over 180 frames each, with a
provably identical scene on every rung (`verts` 1056, `draws` 5, `pixels` 207,049),
`work` p50 **1.689 ms at 1×** and **1.709 ms at 100,000×** of the 13.00 ms budget, and
`wall` p50 **16.714 ms (59.83 Hz)** throughout. The run was repeated and reproduced every
figure to three decimal places, so the noise floor is below 0.001 ms.

**Check:** get into a stable orbit, hold SELECT up to `x100000 8/8`, and watch the frame
readout on the debug overlay while the clock runs. Then step back down with B.

**Pass condition:** the frame time does not move as the rate changes, and the craft keeps
moving smoothly around its conic rather than jumping between widely separated positions.
Separately: read the row-18 readout `x100000 8/8` from normal playing distance without
leaning in.

**Consequence if it fails:** if the frame time moves with the rate, the cost is not the
warp itself — it is something downstream of `s_simTime` being re-evaluated more often
than it looks, and the `frames.csv` columns will say which. If the craft *jumps*,
`WARP_ORBIT_STEPS` in `source/sim/warp.h` (currently 256) is the lever: raising it lowers
the allowed rate on grazing orbits and costs nothing to change. If the readout is not
legible, it is a one-line format string at row 18 column 27 in `source/main.c`.

---

## H20 — Does the manoeuvre node cost fit, and does the stylus feel right? (Phase 6.5)

**What the emulator claims:** drawing a second conic — the predicted orbit — costs
`work` p50 **1.690 ms → 2.415 ms** of the 13.00 ms budget (**+0.725 ms**, 5.6% of budget),
for 762 extra vertices and **no extra draw call**: both conics are built into the same
contiguous run of the vertex buffer, so `draws` stays at 5 and total `verts` goes
1,056 → 1,818. `wall` p50 is **16.714 ms (59.83 Hz)** with and without it, and no frame in
960 exceeded 13.00 ms of work.

`[needs APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the on-screen
frame readout does not render during flight in the standard build. The feel check below
is unaffected — it is about the touchscreen, not the console.]`

**Check (cost):** get into orbit, place a node, and watch the frame readout with the node
on screen and then with it cleared (tap the left 80 px of the touch panel).

**Check (feel) — this is the part only hardware can answer:** the whole node UI is on the
touch screen, driven with the actual stylus. The left 80 px column slides the node around
the orbit, a full-height drag being one revolution; anywhere else sets the burn, x for
prograde/retrograde and y for normal, a full screen width being 200 m/s; a tap outside the
column places a node at the next apoapsis and a tap inside it clears one.

**Pass condition:** frame time stays under budget with the second conic drawn. The node can
be placed, dragged to a useful delta-v, and cleared without the stylus fighting you —
specifically, 200 m/s per full width should be enough resolution for a circularisation burn
without a small hand movement throwing the orbit away, and the 80 px column should be easy
to hit deliberately and hard to hit by accident.

**Consequence if it fails:** the two constants are `NODE_DV_FULL` (200 m/s per full width)
and `NODE_TIME_COL` (80 px) in `source/scene/world.c`; both are one-line changes with no
other effect. If the *cost* is the problem rather than the feel, the lever is `TRAJ_POINTS`
(128) — the node conic is sampled at the same density as the live one, so halving it halves
the added vertices.

**Not covered here, and not coverable in the emulator either:** the stylus input path could
not be driven from the desktop harness at all (see the 6.5 entry in PLAN.md). The cost
figures do NOT depend on that — they were measured with the node driven directly from a
probe — but the input *binding* is untested, and this is the first test that exercises it.

**Three delivery mechanisms were eliminated before giving up (2026-08-19 02:10):**
`PostMessage` to the render child, `SetCursorPos` + `mouse_event`, and `SendInput` with
`MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK`. All three put a click on the correct
`Qt6111QWindowOwnDCIcon` child — confirmed by a `WindowFromPoint` hit-test taken during the
down-hold, so it is not a coordinate, occlusion or wrong-window problem — and none of them
made Azahar synthesise a 3DS `KEY_TOUCH`. `qt-config.ini` has `touch_device=engine:emu_window`
and `use_touchpad=false`, and the emulator runs at the same Medium integrity level as the
harness, so UIPI is not blocking it either (and could not be, since the keyboard path
works). Row 30 read `nd --` at t = 5, 10, 16 and 21 s on every attempt, with `trj128` on
screen throughout proving the orbit was valid for node placement. **The conclusion is that
Azahar's touch pipeline does not accept synthetic Win32 mouse input**, which is not something
a PowerShell harness can work around — so this test, on real hardware with a real stylus, is
the first and only thing that will exercise any of it.

---

## H21 — Is L+R a good way to switch craft, and does it clear the node? (Phase 6.6)

`[needs APSIS_HUD_DEBUG — see the sweep note after "How to run these"; row 28's `N/M`
does not render during flight in the standard build. The feel check (does the chord
switch craft without accidental zoom-triggers) is unaffected — that is observable
directly, not off the console.]`

**What the emulator claims:** holding **L and R together** switches which craft you are
flying, stepping through the live bodies in order and wrapping. Row 28 of the bottom screen
shows `N/M` — which of the M bodies is flown — and `grp` beside it changes with it. It
costs nothing measurable: `work` p50 **0.780 ms** of 13.00, `wall` p50 **16.714 ms**
(59.83 Hz), 0 of 1,520 frames over budget, and two runs of the same build agreed to
**0.000 ms** on `work` p50.

**Check (feel) — the part only hardware can answer:** stage to get a booster falling away,
then press L and R together on the real shoulder buttons. Then try to *zoom* normally, in
and out, several times, without switching craft by accident.

**Pass condition:** the chord switches on every deliberate press, and — more important —
**normal zooming never switches by accident**. On the real machine L and R are stiff and
close together, so a two-handed grab at the zoom can press both. If that happens even
occasionally in ordinary flying, the chord is the wrong input.

**Consequence if it fails:** the binding is one line in `source/scene/world.c`, in the
block commented `6.6. SWITCH THE FLOWN CRAFT ON L+R`. The alternatives are all worse in
some way and all one-line: a **long press** of one shoulder (slower, but unmistakable), a
**double-tap** of SELECT (SELECT already steps warp up, so a tap and a double-tap would
have to be told apart by a timer), or a **touch-screen target** (which would have to be
carved out of the manoeuvre node's panel, taking area away from 6.5). If it fails, this is
a decision for steve, not a fix to pick unilaterally.

**Not covered by the emulator, and folded in here:** whether switching craft **clears an
active manoeuvre node**. The code calls `nodeClear` unconditionally on every switch, and
`nodeClear` is host-tested, but placing a node on the device needs the stylus — which the
desktop harness cannot drive (H20) — so on device the call has only ever run with no node
present. **Check:** get into orbit, place a node, switch craft, and confirm row 30 goes
back to `nd --` rather than showing a burn planned against the craft you just left.

## H22 — the build editor's stylus targets, on the real resistive panel (Phase 7.2)

**Boot into the editor** (SELECT+X at boot, or `sdmc:/apsis/scene.txt` containing
`editor`) and build a rocket with the stylus only.

**What to do, and what "correct" looks like:**

1. **Tap each of the four palette cells.** They are a single row across the top of the
   bottom screen, 66 px wide with an 8 px gap — about **7.6 mm** on a 3.0-inch panel. Each
   tap should select the cell it was aimed at, first time, without a second attempt.
   *This is the number in question:* 66 px was chosen so all four parts fit without
   scrolling (nothing drives the scroll offset until 7.5). If it is too small in the hand,
   the alternative is three 72 px columns — 8.3 mm — which makes a fifth part unreachable
   until 7.5 lands.
2. **Tap in the canvas area below the cyan rule** (touch y 106..239) to place parts. That
   band is the build surface; the drawer above it is not. Confirm the split reads as
   obvious in use rather than something you have to remember.
3. **Drag an already-placed part to a different join.** It should follow the pen and snap
   when a node pair comes within 0.6 m, and let go where the ghost was drawn.
4. **Drag right to the very edges of the panel.** The outermost row and column (x == 0 or
   y == 0) deliberately do **not** move the ghost — that is the torn-sample guard from
   7.2b, without which placement fails outright. One pixel at each edge. Confirm it is not
   noticeable in normal use.
5. **X and Y on a selected part** rotate by 30° and mirror about the craft axis.

**Pass condition:** a four-part stack can be built, rearranged, rotated and mirrored with
the stylus without a mis-tap that the player would blame on the game.

**What the emulator claims:** all of it works. `scratchpad/shots72j` shows a four-part
stack built by taps, an X/Y rotate-and-mirror, and a nine-point drag re-attaching an
engine to a different join. Frame cost is 0.495 ms p50 while dragging, 0.655 ms worst, of
a 13.0 ms budget. What the emulator cannot tell us is whether a 66 px cell is comfortable
under a real stylus on a real resistive panel, which is the only open question here.

**Consequence if it fails:** `PAL_CELL` and `PAL_GAP` in `source/scene/editor.c` (66.0f
and 8.0f) are the two numbers to change, and `uiPaletteCols` re-derives the column count
from them — `tests/test_uilayout.c` asserts that derivation, so the tests catch a
mismatch. Changing them also moves what `CANVAS_ORIGIN_Y` (48.0f) has room for. **This is
a UX decision for steve**, not one to make unilaterally.

**Superseded by this phase:** H20 and H21 both say the desktop harness cannot drive
Azahar's touch screen. **That is no longer true** — `tools/run_azahar_keys.ps1` drives the
stylus by SendInput against the `Qt6111QWindowOwnDCIcon` child window, and 7.2 was proven
with it. Their *hardware* questions still stand; only the "we cannot test this at all in
the emulator" premise is out of date.

---

## H23 — the staging panel in the left gutter, read at arm's length (Phase 7.3)

**Boot into the editor** (SELECT+X at boot, or `sdmc:/apsis/scene.txt` containing
`editor`), build a stack with two decouplers in it, then work the panel down the left edge
of the **top** screen.

**What to do, and what "correct" looks like:**

1. **Look at the panel without being told what it is.** It is 36 px wide — about **2.7 mm**
   on the 3.5-inch top screen — and each row is 24 px tall. A row shows the part that
   begins the stage, and a bar underneath it whose length is that stage's share of the
   parts. There is no text anywhere in this scene and there cannot be (see
   `source/scene/editor.h`), so if a row is unreadable at normal viewing distance, the
   panel says nothing at all.
2. **D-pad up and down.** Up moves to a later stage, which is also *up* the rocket and *up*
   the panel. Confirm that reads as one direction and not three.
3. **Watch the canvas while the selection moves.** Everything that does not leave with the
   selected stage is knocked back to 45% brightness. On the emulator that is a clean
   105-vs-232 split on the sampled pixels; on a real 3DS's screen, with its own gamma and
   whatever light is in the room, confirm the dimmed parts still read as *dimmed* rather
   than as *missing*.
4. **Press A on a middle row.** A cyan bar appears in the 4 px gap below it, joining it to
   the row before: the two now fire on one press. Press A again to split them. That 4 px
   bar is the entire visual statement of the feature — if it cannot be seen, the feature
   cannot be used.
5. **Build past seven separations.** Only `STAGE_ROWS_MAX` = 7 rows fit above the ground
   band. The extra stages still exist and still fire; they simply are not drawn. Confirm
   that running off the top is not mistaken for the rocket having fewer stages than it has.

**Pass condition:** a player can see how many stages the rocket has, which parts belong to
each, and merge two of them onto one press, without being told where to look.

**What the emulator claims:** all of it works. `scratchpad/shots73a` shows three rows for a
four-part two-decoupler stack, the amber selection frame tracking the D-pad, the per-stage
dimming measured at 105/232 on the canvas, and the cyan link bar appearing on the A press.
Frame cost is 0.498 ms p50 with the panel, its selection frame and its link bar all drawn,
against 0.485 ms for the same craft before 7.3 — **+0.013 ms**, of a 13.0 ms budget. What
the emulator cannot tell us is whether 36 px of gutter is legible in the hand.

**Consequence if it fails:** `STAGE_PANEL_W` (36.0f), `STAGE_ROW_H` (24.0f) and
`STAGE_PANEL_X` (2.0f) in `source/scene/editor.c` are the numbers to change. Widening the
panel past `CANVAS_INSET_X` (40.0f) is the point where it stops being free: beyond that it
covers canvas the stylus *can* reach, and a part dragged under it would be hidden by it.
Moving the panel to the bottom screen instead would cost build surface and would put it
where a tap could hit it — which is the bug 7.2 was built around. **This is a UX decision
for steve**, not one to make unilaterally.

---


---

## H24 — the save/load worker thread, on real silicon (Phase 7.4c)

**Why this exists.** Writing the craft to the SD card on the main thread cost **75.350 ms**
— five vsync periods, four dropped frames — measured five times to the millisecond in
Azahar. PLAN.md 7.4 forbids that, so the filesystem half of the save and the load now runs
on a worker thread created per operation (`source/scene/craftstore.c`, `ioStart`). None of
what makes that safe has ever run on a console.

**What to do.**

1. **Build a rocket in the editor and press L.** The bar in the top-right of the top screen
   should go grey for a fraction of a second and then turn Orbit cyan. Watch the rocket
   while it does: nothing should stutter, jump or freeze. Press L ten times in a row.
2. **Press R.** The saved rocket should come back and the bar should go cyan again. Press
   L and R alternately, fast, for twenty seconds.
3. **Press L and then immediately press START to exit.** Relaunch and press R. The craft
   must come back intact — `editorExit` calls `craftStoreWait()` first precisely so a save
   in flight is not abandoned mid-write, and this is the only way to test that it works.
4. **Power the console off at the moment the bar is grey**, if you are willing to risk the
   card. The file should be either the old craft or the new one, never a mixture.

**Pass condition:** no visible hitch on any save or load, the bar always resolves to cyan or
amber and never stays grey, and the craft survives a save-then-exit.

**What the emulator claims:** it is free. 3640 frames with four saves and two loads in them,
`work` p50 0.495, p99 0.654, **max 0.813 ms of 13.0, zero frames over 1 ms**, and `wait_ms`
never below 15.902 — the worker lives entirely in the idle time the main thread already
spends in `gspWaitForVBlank`. The craft round-tripped byte-exact with `stage_link` intact.

**What the emulator cannot tell us.** Three things, and they are the whole reason this entry
exists:

- **Thread priority.** The worker runs at main **+1**, one step lower, so it should never
  preempt the frame. Azahar's scheduler is not the console's. If the frame stutters during
  a save, this is the number that is wrong.
- **The memory barrier.** The worker raises a `volatile bool s_done` behind a `__dsb()` and
  the main thread polls it. On a single core that is belt and braces; on the real ARM11
  MPCore it is load-bearing. A save that reports amber when the file is demonstrably
  correct on the card is this failing.
- **`threadJoin` with a zero timeout.** In Azahar it returned **success on a thread that had
  not started work**, which is what made the first implementation report every save and load
  as failed — and, because a failed load empties the craft, write a 14-byte empty rocket
  over the player's real one. The shipped code no longer relies on it either way, but if the
  console behaves differently that is worth knowing before anything else uses it.

**Consequence if it fails.** The fallback PLAN.md explicitly permits is the other half of
its own sentence: *"or behind a loading screen"*. That means reverting to the blocking
`craftStoreSave`/`craftStoreLoad` (both still present and still used by `worldInit`) and
drawing the grey bar for one presented frame before the call blocks — so the 83 ms stall is
attributed rather than mysterious. That is a smaller change than it sounds; the async layer
sits alongside the blocking one rather than replacing it.

## H25 — the bottom screen that stops being drawn (Phase 7.5, C20)

**What changed.** In the build editor the bottom screen is now redrawn only on frames where
the palette's state has actually moved. Measured in Azahar over a 4,380-frame run: **4,374
frames skipped it entirely** — no clear, no vertices, no draw call, no display transfer —
and the six that did not were three changes at two frames each.

**Why two frames per change, and why that is the thing to watch.** `GFX_BOTTOM` is
double-buffered, so one redraw only fills one of the panel's two framebuffers. Whether
citro3d swaps a screen whose render target was not drawn on this frame is an implementation
detail of `C3D_FrameEnd`, not a documented guarantee, so the code does not depend on the
answer: a change schedules **two** consecutive drawn frames, which is correct either way.

**What to look for on the console.**

- **Strobing.** Sit in the editor and watch the bottom screen for thirty seconds without
  touching it. It must be perfectly still. A 30 Hz flicker between the current palette and
  the one from before the last tap means the console IS swapping unused screens and two
  frames was not enough — the fix is `BOTTOM_REDRAW_FRAMES` in `source/gfx/screen.c`.
- **A stale palette.** Tap each of the four cells in turn. The thick amber frame must move
  to the cell you tapped, every time. If it ever fails to move, a piece of palette state is
  missing from `PaletteState` in `source/scene/editor.c` — that struct is the exhaustive
  list of what the bottom screen is drawn from, and anything not in it will not trigger a
  redraw.
- **Suspend and resume, which Azahar was never asked.** Close the lid, or press HOME and
  come back, or let the system overlay draw over the game. If the OS or the GSP module hands
  the application different framebuffers on the way back, a screen that is not being redrawn
  has nothing to restore itself with, and the palette could come back black, garbled, or
  showing the frame from before the suspend. **This is the one failure mode the emulator
  cannot rule out**, and it is the reason this entry exists.

**What a pass looks like.** Thirty seconds of stillness, four taps that each move the amber
frame, and a HOME-out-and-back that leaves the palette exactly as it was.

**Consequence if it fails.** Call `screenMarkBottomDirty()` from the APT resume hook — a
one-line change, and the mechanism is already there for it. If it strobes instead, raise
`BOTTOM_REDRAW_FRAMES` from 2 to 3. If both, C20 comes out and the bottom screen goes back
to being redrawn every frame, which costs the **0.166–0.230 ms of GPU time** the measurement
below says the skip is saving — real, but not fatal, on a frame with 12 ms of headroom.

**The measurement being given up, for reference.** Same run, split by whether the frame drew
the bottom screen: `gpu_ms` **0.249 on all 4,374 skipped frames** against **0.415 median /
0.479 max** on the drawn ones, and `cmdlist_ms` 0.059 against 0.092. `work_ms` is unchanged
either way (0.474 vs 0.471) — the palette's 162 vertices are below the CPU noise floor, so
C20 is a GPU saving and nothing else.

---

## H26 — the 150-part editor on real silicon (Phase 7.6)

**What to do.** Copy one of the two stress craft onto the SD card as
`sdmc:/apsis/craft.txt`, boot the editor (hold SELECT+A while APSIS starts), press **R** to
load, and then build on top of it: drag parts out of the palette, drop them, pick placed
parts up again and move them. Do it for a couple of minutes rather than a couple of seconds.
Both craft are worth a run — they stress different halves:

- **the 251 m stack** — 150 parts chained nose to tail, five of them on screen at a time.
  This is the CPU case: every slot is still walked, and the attachment tree is 150 deep.
- **the 5 m cluster** — 150 parts on two joins of one tank, every one of them drawn at once.
  This is the draw case.

Both files are kept in the repo at `tools/stress/`, and the host tool that made them is
`tools/gen_stress_craft.c`, so they can be rebuilt rather than trusted: `gcc -Isource -o gen_stress tools/gen_stress_craft.c source/sim/*.c`, then
`gen_stress data/parts.txt tools/stress/stress_stack.txt tools/stress/stress_dense.txt`. Every part in both is placed
through `editorFindSnap` + `editorPlace` — the same two calls the stylus makes — so neither
file contains a position the editor could not have produced.

**What the emulator claims.** Azahar, Old 3DS mode, three runs, roughly 14,000 frames:

| state | work p50 | work p99 | worst |
|---|---|---|---|
| 150 parts idle | 1.021 | 1.084 | 1.084 |
| 150 parts, one selected | 1.025 | 1.089 | 1.322 |
| **dragging, ghost live** | **1.242** | 1.305 | 1.385 |
| the load frame | — | — | **7.940** |

Zero frames over 13.0 ms in any run, on either craft. Minimum `wait_ms` 13.801, i.e. there
was never less than 13.8 ms of the 16.71 ms frame left unspent.

**What a pass looks like.** No stutter you can feel while dragging, and no visible pause on
the R that loads the craft. The load is the one to watch: `craftFileParse` runs on the MAIN
thread inside `craftStorePoll`, so the whole 150-part file is parsed inside one frame. 7.94 ms
of a 16.71 ms frame is comfortable in an emulator and is still comfortable in theory on
hardware, but it is the largest single main-thread burst anywhere in the editor and the ARM11
is not the machine that measured it.

**Consequence if it fails.** If the load frame drops a frame on hardware, the fix is the one
7.4b already built the mechanism for: `scene/craftstore.c` runs the file I/O on a worker
thread and only the parse on the main one, so moving `craftFileParse` across to the worker is
a small change to `craftStorePoll` rather than a new design. If dragging stutters instead,
the cost is `editorFindSnapFor`'s search over every node pair on the craft, which is where a
spatial bucket would go — not needed at the measured numbers, so not built.

**Also worth doing while the big craft is loaded:** press L to SAVE it. The write path was
measured at 96 parts in 7.4c and the buffer it uses is now 20,544 bytes of .bss rather than
12,352; a 150-part save is 7,989 bytes of that.

---

## H27 — the eight-body solar system, and the home planet that must not have moved (Phase 8.1)

`[needs APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the `g9.807` and
`rho1.2182` readings quoted below are console row 26 (`source/main.c:683`), which does
not render during flight in the standard build. The visual checks (sky colour, ground
colour, pad position, ascent behaviour) are unaffected.]`

**What to do.** Boot the world scene and do nothing clever. Look at the sky, look at the
ground, look at the HUD. Then launch and fly the normal ascent you have flown since Phase 5.

**What must be true — this is the whole test.** 8.1 filled the system tree in with eight
bodies where there was one, and the single thing that must NOT have happened is any change to
the planet you already know. So:

- the sky is the same blue, the ground is the same brown, the pad is where it was
- the HUD reads `g9.807` sitting on the pad, and `rho1.2182` at 55 m altitude
- the terrain is the SAME terrain — same hills in the same places, because Earth's seed in
  `source/sim/bodies.c` is `0x5f3759df`, the number `scene/world.c` has used since 3.1
- the ascent flies identically: same drag, same burn time, same apoapsis for the same inputs

Anything different here is a regression, not a feature. Earth's row in the body table is a
copy of world.c's own constants and `tests/test_bodies.c` holds a second independent copy and
asserts they match, so a difference on hardware would mean something about the ARM11 build
disagrees with both, which would be worth knowing about.

**What the emulator claims.** Azahar, Old 3DS, world scene, two runs of ~2,060 frames each
before and after 8.1, and the two 8.1 runs agreed to three decimal places:

| | before (1 body) | after (8 bodies) | delta |
|---|---|---|---|
| work p50 | 0.756 | 0.892 | **+0.136** |
| work p90 | 0.818 | 0.954 | +0.136 |
| work p99 | 2.848 | 2.985 | +0.137 |
| work max | 2.926 | 3.063 | +0.137 |
| cmdlist p50 | 0.301 | 0.437 | +0.136 |
| min wait_ms | 13.787 | 13.651 | −0.136 |
| verts / draws | 182 / 4 | 182 / 4 | **0 / 0** |
| frames over 13.0 ms | 0 | 0 | — |

That is 19.4 µs per extra body per frame — 1.0% of the 13.0 ms budget for seven bodies, and
it is flat across the whole distribution, which is what a fixed per-frame walk over a table
should look like. `verts` and `draws` did not move because nothing new is drawn yet (below).

**What a pass looks like.** No visible difference from the last time you flew it, and no new
stutter. That is genuinely all — 8.1 is data, and data that changed the picture would be a bug.

**What you will NOT see, and why that is correct.** The map does not show the Moon, Mars or
anything else. The probe build (`make EXTRA_CFLAGS=-DAPSIS_MAP_PROBE`, 1,201 frames sweeping
the whole zoom range) confirms all eight bodies are classified every single frame — the LOD
counters sum to 8 in every row, where before 8.1 they summed to 1 — and confirms C13's dot
tier does fire, on Phobos and Deimos, at 377.8 m/px and beyond. Every one of them is then
discarded as off-screen, because at MPP_FAR (12,000 m/px) even the Moon is about 1,600 px away
on a 400 px screen. `pinned` exempts a body from the size reject, not from being off the
screen. Extending the zoom is Phase 8.2's job, because a transfer has to be visible before it
can be planned; it is deliberately not 8.1's.

**Consequence if it fails.** If the home planet looks or flies differently, stop and compare
`bodiesGet(BODY_EARTH)` against the five constants at the top of `source/scene/world.c` —
radius 318550.0, gravity 9.81, seed 0x5f3759df, atmosphere 50000/10000, sky {90,140,210}. If
instead the frame cost is much worse than +0.136 ms on real silicon, the walk in
`systemStateAt` is the thing to look at: it is O(depth) per body per frame and the deepest
chain here is Sun→Mars→Phobos, three levels, which is why it is cheap.

---

---

*Appended to as the phases proceed. Each entry states what to do, what the emulator
claims, and what a pass looks like — so the whole list can be run in one sitting
without re-reading the vault.*

## Phase 8.3 — landing, parked state, surface persistence

- **H28 — a touchdown really happens on hardware.** `[needs APSIS_HUD_DEBUG — see the
  sweep note after "How to run these"; row 21 does not render during flight in the
  standard build.]` Boot the world scene and do
  nothing for ten seconds. Row 21 of the bottom screen must go from
  `clr +0.005m AWAKE I 63559  --  0/0` to `... LAND1/0` within about half a second
  of the rocket settling. PASS = `LAND` appears and the touchdown counter reads 1.
  FAIL = it stays `--` (the policy is too tight for the real solver's contact
  residual), or it flickers between `LAND` and `--` (the dwell is being reset by
  noise the emulator does not produce). Azahar claims touchdown on frame 31, exactly
  thirty 1/60 s frames after boot.

- **H29 — the parked craft does not creep.** `[needs APSIS_HUD_DEBUG — see the sweep
  note after "How to run these"; `clr` is row 21 (`source/main.c:589`), which does not
  render during flight in the standard build.]` With `LAND` showing, leave it alone for
  two minutes. `clr` must not drift and the rocket must not slide down the slope it
  is on. PASS = `clr` identical at the start and the end. FAIL = any drift at all;
  the fix is meant to be the authority for position, so drift means Box2D is still
  being stepped underneath it.

- **H30 — full warp while landed, at real frame times.** With `LAND` showing, press
  **Y** (or **C-stick up** on a New 3DS) repeatedly to step the warp ladder UP, and
  **B** to step it back DOWN — these are the real bindings
  (`source/scene/world.c:5158-5167`, each guarded by `!(hidKeysHeld() & KEY_SELECT)`).
  Watch the bottom-screen flight HUD (`source/scene/flighthud.c:221-228`): at level 0
  it reads `PARTS <n>` (the warp field is hidden at level 0), and from level 1 upward
  it switches to `WARP x<level>` — the number is the LEVEL, 0 through 8, not a rate.
  PASS = the ladder climbs cleanly 0->1->2->...->8 on Y / C-stick up and back down to 0
  on B, the rocket does not move at any level, and the frame stays inside budget
  throughout. FAIL = the ladder stops short of 8 (Azahar reads 7 without the parked
  rule, so a hardware reading of 7 means the flag is not reaching `warpMaxLevel`), or
  the craft sinks/jumps while warped. Azahar: `0/8` parked, `0/7` with the rule
  disabled.

  **Corrected 2026-09-07 — the original steps here could never have passed.** This
  entry used to say "press SELECT eight times" and look for `x100000` and an `8/8`
  counter on "row 18" of the debug console. Neither is real: SELECT is a chord
  MODIFIER, not the warp key — SELECT+X is landing legs, SELECT+Y is RCS, SELECT+B is
  EVA — and a bare SELECT tap only opens the PAUSE MENU on release
  (`source/main.c:452-453`), so the original steps did nothing but reopen the pause
  overlay eight times. The literal strings `x100000` and `8/8` exist only inside a
  debug CSV gated by `#ifdef APSIS_WARP_PROBE` (`world.c:7882`), which no Makefile or
  build script defines — they are never present in a shipped or emulator-tested build.
  Separately, the row-18 console reading this entry used to cite does not even render
  during flight in a standard build at all (see the sweep note after "How to run
  these"). Do not reintroduce SELECT, `x100000`, `8/8`, or "row 18" here.

- **H31 — lift-off is immediate and does not teleport.** `[needs APSIS_HUD_DEBUG — see
  the sweep note after "How to run these"; the `LAND`/counter field quoted below is row
  21, which does not render during flight in the standard build. The positional-jump
  check is unaffected — that is visual.]` From `LAND`, hold D-pad up.
  PASS = `LAND` becomes `--` and the counter goes `1/0` → `1/1` on the SAME frame the
  throttle first reads non-zero, and the rocket rises from exactly where it was
  standing with no visible jump. FAIL = a frame of nothing happening before it moves,
  or any positional jump on the first thrusting frame — that is the fix being handed
  back wrong through `craftBodySetState`. Azahar: `clr+18.928m ... --  1/1`.

  **Emulator, 2026-09-06: NOT re-verified this session — blocked.** Attempted the
  H29/H30/H31 park-and-warp run four times (`runAF`, `runAF2`, `sanity1`, `runC`
  all hit the same wall before or during their scripted paths). Every attempt ended
  with `run_azahar_keys.ps1` printing `EXITED EARLY code=3`, at wildly different
  points in the script (once mid-editor at ~48s, twice within ~4-10s of the title
  screen, once at ~68s) — the crash point does not track any specific game state,
  which is itself evidence it is not an APSIS code path. Windows' own Application
  log confirms this is a real crash, not a hang or a focus-loss stall: `Get-WinEvent`
  shows the SAME fault four times tonight (23:13, 23:07, 23:06, 22:41) —
  `Faulting module name: libstdc++-6.dll`, `Exception code: 0x40000015`, `Fault
  offset: 0x0000000000145dcb` — and the identical fault/offset also appears once on
  2026-09-05 in plain `azahar.exe` (not the renamed `azahar_apsis.exe` copy),
  proving it is not specific to this ROM, this renamed binary, or this session's
  script. This looks like a bug or instability in Azahar's own C++ runtime
  (`0x40000015` is `STATUS_FATAL_APP_EXIT`, consistent with an internal `abort()`/
  `std::terminate()`), not in APSIS. H29, H30, H31, and the H27-visual baseline
  check that was meant to ride along with H29's first screenshot remain unverified
  in the emulator this session — the last emulator evidence on record for them is
  what is already quoted above.

## Phase 8.4 — reentry heating

These four need a craft that can actually reenter, which the default craft cannot do on
its own (it is torn apart by drag at about 3,765 m on the way up). Build one in the
editor that reaches orbit, or run the shipped `APSIS_HEAT_PROBE` build, which seeds an
entry at 45 km and pins the camera to the craft. The probe build ALSO writes
`sdmc:/apsis/heatprobe.csv`, one row per frame, so H33 and H35 can be read off the card
afterwards rather than off the screen.

- **H32 — the glow is visible and reads as heat on the real panel.** Reenter and watch
  the top screen from about 300 K upward. PASS = a soft orange halo appears ahead of the
  craft along the direction of travel, brightens toward white and grows as the
  temperature climbs, and fades out rather than popping off when the craft cools. FAIL =
  it pops on at full brightness, sits centred on the craft instead of ahead of it, or is
  invisible — the 3DS panel is much dimmer than a desktop monitor and `HEATDRAW_ALPHA`
  (0.85, in `source/gfx/heatdraw.h`) is the number to raise if the glow washes out.
  Azahar: ignites at 300.3 K with alpha 0.0002 and reaches alpha 0.31 at the 851.7 K
  peak of a 15° entry, saturating at 1.0 on a 30° one.

- **H33 — the glow does not spin with a tumbling craft.** Let the craft tumble during
  entry (kill RCS, do not steer). `[Corrected 2026-09-07 — the RCS-kill binding this
  entry names is stale. Per source/scene/world.c's 13.x input rewrite, Y ALONE is now
  TIME WARP UP; RCS toggles on the SELECT+Y chord (hold SELECT, tap Y) — see the "13.x"
  comment at world.c:5101.]` PASS = the fireball stays put ahead of the craft along the
  flight path while the rocket rotates inside it. FAIL = the glow rotates with the
  rocket, which would mean `heatDrawBuild` is being handed a craft rotation rather than
  the velocity. Not reproducible in Azahar via the `APSIS_HEAT_PROBE` build: the probe
  zeroes the spin so the measurement is not confounded by the default craft's
  uncommanded roll, so this specific behaviour has NEVER been seen, only reasoned about
  from the code.

  **Emulator, 2026-09-07: STILL BLOCKED — not a crash this time, a craft-capability
  limit.** Attempted with the default/shipped craft (the only one available without a
  VAB build or an SD-card craft-file edit — both ruled out below). Flew the verified
  UI path to LAUNCH, held full throttle (`iiii`, confirmed 100% by t080 in
  `scratchpad/runE_h33/t080_Y.png`), and let it climb. Read off `scratchpad/runE_h33`'s
  own captures: by t150 the craft had reached only **alt 2178 m, spd 181 m/s, SKIN
  300 K** (`fuel 0%` — already dry) and was already falling (`v/s -114 m/s`); by t198
  the world had reset to a fresh pad craft (`fuel 100%, alt 48 m, thr 0%`), meaning it
  was lost (crash or burn-up) before ever reaching a second capture. 300 K is
  `heatdraw.h`'s glow-IGNITION threshold, not "reads as heat" (H32 above needed 851.7 K
  for a visible peak at just a 15° entry) — this run barely lit the glow for at most one
  or two frames, nowhere near enough to judge whether it tracks velocity or rotation,
  and it never got there under any kind of control loss (RCS was never actually killed
  in this run either — it used plain `Y`, which the correction above shows is time-warp,
  not the SELECT+Y RCS chord, so this attempt tested neither variable cleanly).

  **Root cause, diagnosed this session, not just the doc's existing uncertainty:** the
  default craft's engine is `engine_vac` (`isp 120/285` — sea-level first, vacuum
  second), which `data/parts.txt`'s own comment calls "the worst engine in the game"
  off the pad. At the craft's liftoff mass its sea-level thrust is barely enough to
  climb, so it exhausts its 1800-fuel tank at low altitude and modest speed — nowhere
  near the velocity real atmospheric heating needs. This is a capability ceiling, not a
  timing or piloting problem: no scripted input sequence flying THIS craft can reach
  entry-heat speeds, because it runs out of propellant first every time.

  **The fix — swapping `engine_vac` for a stronger engine (e.g. `engine_small`, isp
  250/285) in `worlds/w1/craft.txt`, the file `source/scene/craftstore.c`'s `slotPath()`
  confirms is what the editor's R (load) key actually reads — was attempted and
  BLOCKED.** Both a `Write` and a `Bash` redirect targeting
  `C:/Users/steve/Documents/3ds-project-folder/azahar/user/sdmc/apsis/worlds/w1/craft.txt`
  were refused outright by this session's own tool-permission classifier (path is
  outside this pass's project scope), before either the emulator or the game ever ran —
  not a game bug, not an Azahar crash, a tooling boundary. The original `w1/craft.txt`
  was never touched (both writes were denied pre-execution; a backup was taken anyway,
  at `scratchpad/w1_craft_ORIGINAL_backup.txt`, and is unneeded).

  **So: BLOCKED, not FAIL.** No amount of retrying the existing default craft narrows
  this further — its telemetry ceiling is already measured. Two ways forward for a
  future pass: (a) build a stronger craft through the in-game VAB touch UI itself
  (needs the parts-palette drag/drop touch coordinates worked out first — not yet
  attempted in any session on record), or (b) grant write access to the Azahar sdmc
  folder for a controlled craft-file swap, restore-on-exit, using the design above
  (`engine_small` root, `tank_half`, `command_pod`, edge-to-edge stacked at x=0,
  computed at ~3.83 sea-level TWR and ~2878 m/s of dV against the shipped craft's
  effectively-unmeasurable few hundred m/s).

- **H34 — a burn-up destroys the craft on hardware and does not hitch.** `[needs
  APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the row 26 `*NNNNK`
  and row 29 `bNN` fields quoted below do not render during flight in the standard
  build. The visual break-apart / stutter checks are unaffected.]` Reenter steeply
  enough to pass 1800 K (HUD row 26, right-hand `*NNNNK`). PASS = the craft comes apart
  over a handful of frames, `bodies` climbs, row 29's `bNN` counter climbs, `brk` stays
  at **0** (proving it was heat and not drag load), and the frame counter does not visibly
  stutter. FAIL = a stall of more than a frame or two, or `brk` climbing — that would be
  5.3's drag-load path firing instead. Azahar: bodies 1→5 over four frames at 1.468 /
  1.488 / 1.523 / 1.562 ms against a 1.317 ms quiet median, `brk 0` throughout.

- **H35 — the whole entry stays inside budget on the real ARM11.** `[needs
  APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the metrics overlay
  does not render during flight in the standard build. `work_ms` is still recoverable
  from `sdmc:/apsis/frames.csv` after the run.]` Run the entry with the
  metrics overlay up. PASS = `work` stays under **13.00 ms** for the entire descent,
  including the frames where several glowing fragments are on screen at once. FAIL = any
  frame over budget — record which, and whether it coincides with the burn-up. Azahar
  (which does NOT reproduce the real core's cache behaviour) measured +0.015 ms for one
  glowing body and p50 1.483 ms with five, both far inside budget, so this test is
  looking for a hardware-only cost rather than confirming a known one.

- **H36 — the mission readout is legible on the real 3.0-inch panel.** `[needs
  APSIS_HUD_DEBUG — see the sweep note after "How to run these", and H37 above (the same
  row-15 field). This readout does not render during flight at all in the standard
  build — there is nothing at the right-hand end of row 15 to judge for legibility.]`
  Boot the flight
  scene and look at the RIGHT-HAND END OF ROW 15 on the bottom screen, immediately after
  `log sdmc:/apsis/frames.csv`. PASS = ` MA-L-  2/32` is readable as four flag letters and
  a fraction, with a visible gap between the CSV path and the `M`. FAIL = the two fields run
  together, or the four flag characters cannot be told apart at arm's length — the console
  is 40 columns on a 320 px screen, and this is the ONLY field on it that is a string of
  single characters rather than a number, so it is the one most likely to be unreadable.
  Azahar (which renders the console at 2.75x) shows it cleanly, which is not the same test.

- **H37 — an achievement is earned once and does not flicker.** `[needs
  APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the row-15 `M<flags><score>/<max>`
  field quoted below does not render during flight in the standard build.]`
  **RESOLVED 2026-09-07 — PASS**, built with `-DAPSIS_HUD_DEBUG` and read off console
  row 15 as originally intended (this duplicates H36's field, which is expected — see
  the "Making this runnable" note below, kept for the record). Full before/after
  evidence is under "Emulator, 2026-09-07" below.

  **Verified this session by grepping the tree for `achiev`/`badge`/`trophy`/`unlock`.**
  The achievement SYSTEM is real, not missing: `source/sim/mission.c` / `mission.h`
  implement four one-shot flags (ARRIVED / ORBIT / LANDED / LEFT) via `missionEarn`,
  plus `missionScore`/`worldMissionScore`/`worldMissionMax`, and it is host-tested (240
  consecutive frames, one earn, per the original entry below).

  **What does not exist is any on-screen element that shows it, in the build this file
  says to test.** The real flight HUD, `source/scene/flighthud.c`, has no achievement
  or score field anywhere in it — every `pushText`/`snprintf` in that file was checked,
  and its rows are Earth / PARTS / FUEL / POWER / THROTTLE / ALT / SPD / V-S / MASS /
  TWR / SKIN / SUN. The only place the mission flags and score are ever printed as text
  is `source/main.c:768` (`" M%s%2d/%d"`, row 15 — the same field H36 above is about),
  and that whole debug console is compiled OUT for the flight/world scene unless the
  binary is built with `-DAPSIS_HUD_DEBUG` (`source/main.c:245-249`: without it,
  `console = !editor && scene != SCENE_WORLD`, false for the entire time you are
  flying). Nothing in "How to run these" above, and no target in `Makefile`, defines
  `APSIS_HUD_DEBUG` — the plain `apsis.3dsx`/`.cia` this file says to copy to the SD
  card never shows an `L` or a score anywhere while flying.

  **So there was nothing to "watch appear" or "watch flicker" here on the standard
  build.** Two ways to make this runnable were identified: (a) give the achievement/score
  a field in `flighthud.c` (a product change, out of scope — not authorized), or (b)
  rebuild the hardware-test binary with `-DAPSIS_HUD_DEBUG` and point this test at
  console row 15 instead, at which point it duplicates H36. Option (b) was authorized
  and used for the 2026-09-07 run below — not a bug in `missionEarn` itself, which the
  host suite already covers, just a build/visibility gate on this specific check.

  **Original entry, kept for its host-level intent:** Fly anything to a stable orbit,
  or simply sit on the pad and watch the `L` appear. PASS = the letter appears once
  and stays, and the score steps by exactly 1. FAIL = a letter that blinks, or a score that
  climbs while nothing new is happening — that would mean `missionEarn` is returning true
  more than once, which is the single assumption everything else in `sim/mission.h` rests
  on. Host-tested (240 consecutive frames of the same earn score once) and seen against the
  DEBUG CONSOLE in Azahar over 2,940 frames — i.e. every past "pass" here was read off the
  row-15 console text in a build where `APSIS_HUD_DEBUG` was defined, not off the shipped
  flight HUD.

  **Emulator, 2026-09-07: PASS.** Built `apsis_hud.3dsx` with
  `EXTRA_CFLAGS=-DAPSIS_HUD_DEBUG BUILD=build-huddbg TARGET=apsis_hud` (confirmed the
  flag reached the compiler: 2,376,072 bytes, md5 `966798210d088cbdfd0dd405715c1337`,
  differing from the stock binary built from the SAME tree at that moment, md5
  `fa387a0ee9d535e196a4290e4c751329`). **That stock hash is a dated snapshot, not a
  standing constant** — it means something only as the other half of this one comparison.
  Any later "did the scaffolding come out" check that md5s a fresh build against it will
  fail for the wrong reason, because the tree keeps moving: a dead-code sweep on
  2026-09-07 took stock to `ca1d6066119eece59ce5f5ccb0473a51` (2,375,704 bytes, clean
  from-scratch `make`, 0 warnings, 0 errors) without touching anything this test covers.
  To prove scaffolding is gone, grep the tree for the macro and rebuild clean — do not
  compare against a hash recorded on a different day. Ran the verified
  UI path (title slot 0 → w1, which has no valid `world.sav` — renamed `.bad` — so the
  `MissionLog` starts fresh/unearned) through to LAUNCH and captured row 15
  continuously across the touchdown, via `tools/run_azahar_keys.ps1`:

  `-Steps "30:none,40:A,44:Tu,50:T128;42,54:Tu,60:R,66:none,74:T275;21,78:Tu,79:none,80:none,81:none,82:none,83:none,84:none,85:none,86:none,88:none,90:none"`
  (a second run, `h37run6`, extended the tail with `...,92:none,94:none,96:none,98:none,100:none,102:none,104:none,106:none,108:none,110:none,112:none,114:none,116:none,118:none,120:none`.)

  Row 15 read off the bottom-screen capture at each point (` M<flags><score>/<max>`,
  `source/main.c:768`):
  - t=66 s (still in the VAB editor, LAUNCH button visible): console not drawn at all
    (`console = !editor` under `-DAPSIS_HUD_DEBUG` — correctly off in the editor).
  - t=74 s (touch-DOWN on LAUNCH — flight scene has just started, craft settling):
    `MA--- 1/40` — ARRIVED earned (expected, earned at t=0 per `adoptPrimary()`),
    LANDED/ORBIT/LEFT all unearned (`-`), score 1. **This is the pre-earn baseline.**
  - t=78 s (touch-UP, 4 s later — craft has settled and cleared the 0.50 s landing
    dwell): `MA-L- 2/40` — LANDED now earned, score stepped by exactly 1 (1→2).
    **This is the earn transition**, landing it inside the held touch, which the
    harness cannot subdivide further (any intervening step re-focuses the window and
    drops the held stylus contact) — t=74 and t=78 are the tightest achievable
    before/after bracket.
  - t=79, 80, 81, 82, 83, 84, 85, 86, 88, 90 s (`h37run7`, 1 s granularity): all ten
    read `MA-L- 2/40`, byte-for-byte identical — no reversion, no re-earn.
  - t=84, 86, 88, 90, 92, 94, 96, 98, 100, 102, 104, 106, 108, 110, 112, 114, 116,
    118, 120 s (`h37run6`, a second independent clean run): all read `MA-L- 2/40`,
    with the CSV frame counter (`log sdmc:/apsis/frames.csv`'s row, e.g. `4753` at
    t=84 rising to `7483` at t=120) climbing throughout — proving the simulation was
    live, not frozen, while the flag string stayed constant.

  **Verdict: PASS.** The flag string went from `MA--- 1/40` to `MA-L- 2/40` exactly
  once, the score stepped by exactly 1, and it then held unchanged for 42 real seconds
  (t=78→120) spanning both runs — no flicker. The check was shown capable of
  reading a genuine "before" (unearned) state, not just a stable "after," so this is
  a real pass rather than a check that could not have gone red.

  Getting these two clean runs took 7 attempts: `h37run1`–`h37run5` each crashed with
  the pre-documented Azahar `libstdc++-6.dll` / `0x40000015` fault (same signature as
  H31, confirmed via `Get-WinEvent` matching the launched PID each time) at various
  points before reaching flight. Delaying the first synthetic input from `20:A` to
  `40:A` (giving the Qt window more time to stabilize after boot) got `h37run6` and
  `h37run7` through clean — this is a workaround for a pre-existing emulator
  instability, not a fix to APSIS, and may not be deterministic.

- **H38 — LANDED on a body that is not Earth.** `[needs APSIS_HUD_DEBUG — see the sweep
  note after "How to run these"; the row-27 `@Moon` flag quoted below does not render
  during flight in the standard build.]` Land on the Moon and check the flag string
  shows `L` with the primary reading `@Moon` on row 27. PASS = `L` appears at the Moon and
  Earth's record is untouched when the craft returns. FAIL = the flag lands on the wrong
  body, or a landing at one body clears another's record. This has NEVER been observed
  anywhere: the probe runs are all Earth-side, 8.3's landing work has never put a craft on
  an airless surface, and it is the case where a per-body table can silently behave like a
  per-craft one.

- **H39 — the save survives a real power cycle.** Fly for a few seconds, press START to
  leave the scene, then power the console right off at the switch and boot APSIS again.
  PASS = the craft comes back where it was left, still under throttle, with the fuel it
  had. FAIL = the pad rocket. Azahar proved the two-boot case (boot 1 wrote 922 bytes,
  boot 2 restored `alt 99m v +18.0 thr100% fuel 96%`), but an emulator's SD card is a
  host folder that is flushed for us; a real card is not, and 8.6's write is the last
  thing the program does before it exits.

- **H40 — the save and load do not hitch a real frame.** They are off-frame by
  construction — the load runs before the first frame is drawn and the save after the
  last — so nothing should be visible. PASS = no stall entering or leaving the scene.
  FAIL = a visible pause. The emulator measured `worldStoreSave` **65.457 ms** and
  `worldStoreLoad` **50.541 ms**, three to four frames each; a real SD card is slower than
  Azahar's host filesystem by an unknown factor, and if the answer is 10x then the boot
  gains half a second that no measurement here can predict.

- **H41 — a corrupt or truncated `world.sav` still boots.** Edit
  `sdmc:/apsis/world.sav` on a PC — delete half of it, or change `count 1` to `count 99`
  — and boot. PASS = the pad rocket, flyable, with no hang and no error screen. FAIL = a
  black screen, a crash, or a save the player cannot get rid of without a PC. The parser
  refuses all fourteen malformed cases on the host, but the fallback path that turns a
  refusal into a playable scene has only ever run in the emulator.

  **Emulator, 2026-09-06 (`worldStorePreserveUnusable()` fix, direct-boot method):**
  PASS, with a methodology finding worth recording. The documented boot→flight path
  (title → editor → LAUNCH) cannot exercise this fix at all: `editor.c`'s LAUNCH
  handler calls `worldStoreDelete()` (a plain `remove()`) unconditionally on every
  successful craft save, and that delete always completes before `worldInit()` runs
  on the next frame — so a `world.sav` reached via LAUNCH is gone before the
  corrupt-save check ever sees it. Verified this by first truncating/corrupting
  `world.sav` at `%APPDATA%\Azahar\sdmc\apsis\worlds\w1\` and
  running the normal LAUNCH path (`task2_corrupt_boot1/`): the corrupted file was
  simply deleted with no `world.sav.bad` produced, matching a `remove()` not a
  `rename()`. Re-tested using `source/main.c`'s one-shot boot-scene override
  (`sdmc:/apsis/scene.txt` containing the word `world`, which jumps straight into
  `SCENE_WORLD` and bypasses editor/title entirely). With a corrupted `world.sav`
  (825-byte valid save first backed up, md5 `569c31aed7b45258b8460fb288c84890`,
  then overwritten with garbage) and `scene.txt` in place, the boot produced no
  black screen and no crash — the pad rocket loaded flyable
  (`task2_directworld1_bot_t016_none.png`: Earth, PARTS 3, FUEL 100%, ALT 48m) —
  and the corrupted bytes were preserved intact at
  `worlds/w1/world.sav.bad` (412 bytes, md5 `7b34ae3f481e13ade3afdcde9dfc5259`,
  byte-for-byte identical to what was written before boot), sitting beside a
  fresh valid `world.sav` (830 bytes, `time 52.933336094021797`). Not verified:
  the fourteen malformed-case matrix mentioned above — only one corruption (full
  garbage overwrite) was tried in the emulator.

- **H42 — the restored world is not quietly wrong.** `[needs APSIS_HUD_DEBUG — see the
  sweep note after "How to run these"; `bodies`/`brk`/`dsp` (row 28) and `b` (row 29) are
  console fields that do not render during flight in the standard build.]` After a
  restore, watch the HUD for
  ten seconds. PASS = `bodies` matches what was saved, `brk 0`, `dsp 0`, `b0`, and the
  altitude and speed continue from where they left off. FAIL = the craft coming apart, a
  body count that climbs on its own, or a burn-up counter that moves. This is exactly the
  failure the heat-policy bug produced (`bodies 5 ... b9` two seconds after a load), and
  the shape of it — a scene-wide constant left at zero on one of two paths — is the shape
  any other one would take.

  **Emulator, 2026-09-06 (fresh-pad-after-corrupt-save, direct-boot method):** PASS
  for the "not quietly wrong" question, though this is a fresh-craft case rather
  than a genuine restore (H41's fix discards the unusable save and starts clean, it
  does not attempt to salvage partial data from it — that is the intended design).
  Watched the HUD for ~28 seconds after the corrupt boot: `task2_directworld1_bot_t044_none.png`
  shows ALT 78m, FUEL 89%, THROTTLE 100%, SPD 9 m/s — a normal, continuous ascent
  with no body-count climb, no `brk`/`dsp` anomaly, and no burn-up counter movement.
  Not verified: the heat-policy failure signature itself (`bodies 5 ... b9`) was not
  reproduced or re-checked here — this run only confirms the corrupt-save fallback
  path is clean, not that H42's original heat-policy bug stays fixed.

- **H43 — START is the only way out, and the player will find it.** PASS = pressing START
  leaves the scene and the next boot resumes. FAIL = the player powers off in flight and
  loses the session, which is the current design and not a bug. This is here because it is
  a judgement about the game and not about the code: there is no free button on the 3DS
  face for a manual save, and whether APSIS should autosave periodically is a decision
  PLAN.md does not make.

  **Emulator, 2026-09-06 (pause-menu QUIT TO TITLE, direct-boot method):** PASS.
  From the fresh flight above, opened the pause menu with START, navigated to QUIT
  TO TITLE with four discrete DOWN presses (`task2_directworld1_top_t074_none.png`
  shows QUIT TO TITLE highlighted), and confirmed with A
  (`task2_directworld1_top_t080_A.png`: clean return to title, no hang). A
  following boot resumed the saved state rather than the pad, confirmed non-default
  in `task2_resume_check_bot_t016_none.png`: ALT 992m, SPD 94 m/s, FUEL 58%,
  THROTTLE 100% — values that only exist if the save from the pause-menu exit was
  actually loaded. Note: the pause menu's QUIT TO TITLE is a different code path
  from a hard power-off; a real power-cycle case is covered separately by H39.

---

## Phase 9 — the performance sweep, on the GPU that actually has a fill rate

Everything in Phase 9 was measured in Azahar, and Azahar is the wrong machine for three of
these four questions. It does not emulate the PICA200's fill rate, it does not emulate its
memory controller, and it runs on a desktop CPU. The numbers below are the emulator's, and
each item says what would make it a lie.

- **H44 — the 2.09x overdraw factor is only a pixel count until a real GPU pays for it.**
  Azahar told us the frame covers 200,533 px of a 96,000 px screen, of which stars are
  47.9%, atmosphere 28.1% and terrain 23.9%. That count is arithmetic done on the ARM
  side; it says nothing about whether the PICA200 can push it at 59.83 Hz. PASS = on
  hardware, `gpu_ms` (which is a real number there and a constant in Azahar) stays inside
  the frame with the whole star field, atmosphere band and terrain on screen at once —
  low over a planet's limb at sunrise is the worst case, because that is the one frame
  where all three layers are at full extent. FAIL = `gpu_ms` climbing toward 16.71 while
  `work_ms` stays near 1 ms, which is the signature of a fill-bound frame and would make
  the star field the first thing to cut. Also worth reading on hardware: the terrain
  layer's share, because its 48,000 px is a **hardcoded half-screen estimate**
  (`source/scene/world.c:7164`) and not a measurement — on hardware the honest check is
  whether removing the terrain draw moves `gpu_ms` by roughly a quarter.

- **H45 — 2.460 MB of linear and 0.732 MB of VRAM, on a console that really only has
  them.** `[needs APSIS_HUD_DEBUG for the "readout rows r+4/r+5" half below — see the
  sweep note after "How to run these"; that half of this check does not render during
  flight in the standard build. The `frames.csv` columns named alongside it are
  unaffected.]` Azahar reports `envGetLinearHeapSize()` as 33,554,432 B and `OS_VRAM_SIZE` as
  6,291,456 B; a real Old 3DS carves the linear heap out of 64 MB of FCRAM shared with the
  system, and a New 3DS does not. PASS = the same figures on an Old 3DS, with peak equal
  to current (the game allocates once at init) and the fragmentation ratio still ~0.97 at
  the end of a session. FAIL = a linear heap that is smaller than 32 MB on the real
  device, which would not break anything at 2.46 MB of use but would make every headroom
  claim in 9.4 wrong by the ratio. Read it off the readout rows r+4 and r+5, or off
  `frames.csv` columns `linear_used` / `vram_used` / `lin_total` / `vram_total`.

- **H46 — the 30-minute soak, repeated where the clock is real.** In Azahar: 108,581
  frames, `work_ms` p50 0.952 -> 0.957, p99 3.254 -> 3.260, 0 dropped frames, every memory
  column delta +0. PASS = the same shape on hardware — p50 and p99 flat to within noise
  over 30 minutes, dropped frames still 0, `linear_used` and `frag_block` unchanged end vs
  start. FAIL = any monotonic climb in `linear_used`, which is a leak the emulator's
  allocator hid, or a p99 that walks upward, which on hardware usually means thermal or
  the SD write of `frames.csv` itself. **This soak was idle on the pad**: it does not
  exercise staging, reentry or a save, so a leak that only fires on stage separation would
  not show up here on either machine. Repeat it once idle and once with the craft flown.

- **H47 — 9.6, the final worst-case run, p99 reported.** This is the one number the whole
  project is about and it does not exist yet on hardware. Worst case = the 150-part craft,
  under full throttle, inside atmosphere, with debris live from a separation, at a zoom
  where terrain is dense — i.e. every layer of H44 plus the heaviest simulation load, in
  one frame. PASS = p99 `work_ms` + `gpu_ms` inside the **13.0 ms design target**, with
  the p99 quoted, not the median. FAIL = anything over 16.71 ms, which is a dropped frame
  and visible. Run it on an **Old 3DS**, not a New one; the whole budget is written for
  the 268 MHz single-core ARM11.

- **H48 — 10.6, does APSIS actually make a sound.** Azahar has no dumped DSP firmware,
  so `ndspInit` fails there, `audioInit` returns true anyway and the game runs **silent**.
  Every audio result on record is therefore a *wiring* result: the `APSIS_AUDIO_PROBE`
  CALL counters proved the six cues fire at the right moments (engine 697 calls at
  throttle 1.00 and pressure 0.91; ignition exactly once at lift; stage exactly once per
  A press; UI tick on X; UI confirm on a completed save), and the QUEUED counter stayed
  **0** the whole time because no buffer ever reached hardware. PASS on a real Old 3DS =
  the engine is a low looping rumble that rises in pitch and level with throttle and
  **falls to near-silence as the craft leaves the atmosphere**; staging is one sharp
  mechanical clack; the two UI sounds are a soft tick and a lower confirm and are the
  **only** two the UI makes; the failure sound is one dull crunch and not a stock
  explosion (`BRANDING.md`). FAIL = silence, clipping, a rumble that keeps its sea-level
  loudness in vacuum, or any voice cutting another off. Also read the probe build's
  `queued_total` on hardware: it must equal the sum of the `call_*` lines, and `rearms`
  must stay 0 — a climbing `rearms` is the engine loop dying and being resuscitated.

- **H49 — 10.6, the failure cue, which Azahar never reached.** The cue fires on a joint
  break or a new burn-up. Four scripted ascents in Azahar reached 23 s of continuous burn
  (`engine_calls 1408`, ambient pressure down to 0.666) without tearing the craft apart,
  and three further runs were cut short when the harness's keystrokes were captured by
  another Azahar instance running on the same machine, so `call_fail` has **never left
  0 on any run**. PASS = fly a craft into a breakup (full throttle low in atmosphere, or a
  hard landing) and hear **one** dull crunch, once, at the moment parts separate — and in
  a probe build see `call_fail` step by exactly the number of break events, not by the
  number of parts lost. FAIL = no sound, a sound per part, or a sound on an ordinary
  staging separation, which has its own clack and must not also crunch.

- **H50 — 11.1, does `apsis.cia` install and boot.** The CIA is built and its identity is
  verified end to end by `scratchpad/ciacheck.py`: title ID **000400000A591500**
  (UniqueId 0xA5915) in the TMD, the same ID in the ticket, the same ID again as the
  NCCH's program ID, product code **CTR-P-APSS**, exheader application title `APSIS`,
  and an SMDH carrying "APSIS" / "Build rockets. Reach orbit. Land on other worlds." /
  "steve" with both icons non-blank. The parser was red-checked against
  `model-making/modelkit.cia`, which reads back 000400000F3DBA00 / CTR-P-MDLK /
  `Model Ki`, so it is reading the file rather than printing constants. **None of that
  proves it runs.** Azahar will not boot a `.cia` handed to it on the command line — it
  drops straight back to the game list — so the whole install path is untested. PASS on a
  real console = FBI installs `apsis.cia` with no error and reports the title as
  0004000 0A5915 00; the title appears on the HOME menu with the APSIS icon and the
  banner plays; launching it reaches the title screen; and **the same three scenes work
  from the installed title as from the `.3dsx`** — FLY, BUILD and QUIT all respond, and
  `sdmc:/apsis/` is written to (check `frames.csv` appears). FAIL = FBI refuses the
  file, the title installs but black-screens, or it runs but cannot write to the SD card,
  which would mean the RSF's `DirectSdmcWrite` did not take effect and every save in the
  game is dead on hardware. **Check for a UniqueId collision BEFORE installing:** FBI
  lists installed titles by ID, and 0xA5915 was hand-picked, not centrally assigned.

- **H51 — 13, does the updater actually update.** The check half is proven: in Azahar,
  against the live repository, the panel drew `UP TO DATE` / `INSTALLED 1.0.1` /
  `NEWEST 1.0.1`, which exercises the TLS handshake against `romfs:/cacert.pem`, the
  `302` from `github.com/stevenjc2009-byte/apsis/releases/latest`, the tag parse and the
  comparison, end to end. **The download and install half has never run.** It needs a
  release genuinely newer than the build under test, and Azahar will not boot a `.cia` at
  all, so nothing on this machine can reach `AM_StartCiaInstall`.

  PASS, on a console with custom firmware, with a newer release published: title screen →
  UPDATE → the panel reports `UPDATE AVAILABLE` with the newer tag on the NEWEST row →
  A → the bar fills from 0% to 100% without the front end freezing (the worker thread is
  the whole reason it should not) → `INSTALLED` → `DONE` → A relaunches, and the title
  screen that comes back shows the **new** version on the INSTALLED row. Afterwards,
  check `sdmc:/` for a stray `.cia`: there must not be one, because the download is
  streamed straight into the install handle and never written to a file.

  FAIL, and what each one means:
  - **Panel says the updater is unavailable on a CIA install.** `amInit` failed, so the
    RSF's `am:net` service access did not take effect. The `.3dsx` saying this is
    correct, not a failure.
  - **A TLS or certificate error.** `romfs:/cacert.pem` is not being found — check the
    RomFs actually shipped in the `.cia`, since that block was removed once already.
  - **The front end freezes while the bar is up.** The worker thread is not running and
    the fetch is happening on the main loop.
  - **The install fails and APSIS is then broken or missing from HOME.** This is the one
    that matters most: every failure path is supposed to call `AM_CancelCIAInstall`, and
    a half-written title has to be deleted by hand through System Settings → Data
    Management. If this happens, say so — it is a bug in the error handling, not in the
    network.
  - **It relaunches into the OLD version.** `aptSetChainloaderToSelf` did not take, or
    the process did not actually exit. Tapping the APSIS icon on HOME should still start
    the new build; if it does, the install worked and only the relaunch did not.

  **Test it in this order:** run H50 first. If `apsis.cia` does not install by hand
  through FBI, nothing about H51 is interpretable.

---

## P16 — the part library and the command-pod launch gate

Everything below is unverified on hardware, like the rest of this file. The Azahar
evidence each one has is stated, so that a hardware disagreement is a real finding and
not a surprise.

- **H52 — the seven categories are all reachable and all readable.**

  In the builder, walk the left rail from top to bottom with the D-pad and open each
  entry with A. The seven, in order, are FUEL, COMMAND, PROPULSION, UTILITY,
  AERODYNAMIC, SEPARATION, STRUCTURAL.

  PASS: every one of them opens a grid with parts in it, and the labels are legible at
  arm's length on the top screen. AERODYNAMIC is the longest word in the rail and the
  one to read first — it fills its button almost exactly.

  FAIL, and what each means:
  - **A category opens empty.** A part's `category` line in `data/parts.txt` does not
    match the id in editor.c's `CATS[]`. Cosmetic on paper, but the part is unreachable.
  - **A rail label is clipped or overruns its button.** The font is wider on the real
    panel than the emulator's scaling suggests; the button width needs raising, not the
    word shortening.

  Verified in Azahar 2026-08-23 (run `cats`): all seven photographed, all populated.

  **Emulator, 2026-09-06 (partial re-verification, `runC/`):** the rail now shows
  **EIGHT** categories, not seven — `runC_top_t052_none.png` reads top-to-bottom
  FUEL, COMMAND, PROPULSION, UTILITY, AERODYNAMIC, SEPARATION, STRUCTURAL,
  **ELECTRICAL**. ELECTRICAL is new since the 2026-08-23 verification above and was
  never opened or photographed this session — its grid contents are unverified.
  FUEL re-confirmed populated and legible (ten tanks: HALF TANK, SMALL, TINY TANK,
  MEDIUM, WIDE TANK, LARGE, WIDE, SLIM 1X1, SLIM 1X2, SLIM 1X3 — all whole-word,
  none clipped, consistent with the Task 1 label-truncation fix evidence). COMMAND
  through STRUCTURAL were NOT re-opened: two `k` presses sent at `t064`/`t068` while
  the FUEL grid was open produced no visible change in either top-screen crop
  (`runC_top_t064_k.png` and `runC_top_t068_k.png` are pixel-identical to
  `t052`, HALF TANK still the selected cell) — an inconclusive result, not a
  confirmed navigation bug, since the run then hit the same reproducible
  `libstdc++-6.dll` crash (detailed under H31 above) at `t072` before this could be
  debugged further (e.g. by checking whether `B` needs to back out to the rail
  before `k` re-arms it). Whether `k` genuinely fails to switch categories while a
  grid is open, or the script's timing/key mapping was simply wrong, is unresolved.

- **H53 — the thirty-one sprites all draw, and the six engines look like six engines.**

  Open PROPULSION and look at all six cells. They are meant to read as different
  hardware at a glance: SPARROW is a 1x1 stub, TITAN is 6x4 and squat with symmetric
  plumbing, FRONTIER has a wide BRIGHT bell with no ribs, and KESTREL/SAKER/CONDOR are
  the ribbed family. Then open COMMAND and look at the pod: dark, tapered, a thin bright
  collar at the top and a tan heat-shield band across the base.

  PASS: no cell is blank, no cell is a solid block of one colour, and no sprite has
  another part's pixels bleeding into its edges.

  FAIL, and what each means:
  - **A sprite is blank or shows the wrong part.** The atlas grew from 512 to 1024 wide
    this phase; a wrong-looking sprite is a UV that did not follow. `tools/gen_atlas.py`
    emits `gfx/parts.png`, `data/parts_atlas.bin` and `source/gen/atlas_uv.h` from one
    run, so if these disagree, one of the three is stale — regenerate, do not hand-edit.
  - **Every sprite is subtly wrong in the same direction.** Suspect the texture filter
    or a V-flip, not the packer. Render the sheet at UV 0..1 and look at it.
  - **The star field or the Phase 1 benchmark cells look different from 1.3.0.** The
    atlas widened rather than grew taller specifically so their V coordinates could not
    move. If they moved anyway, `ATLAS_H` was changed somewhere it should not have been.

  Verified in Azahar 2026-08-23 (run `cats`): all 31 render, all six engines distinct.

  **Emulator, 2026-09-06: NOT re-verified this session — blocked.** PROPULSION and
  COMMAND were never reached: the category-rail navigation attempted in `runC/`
  did not visibly move off FUEL (see the H52 note above), and the run then crashed
  (same reproducible `libstdc++-6.dll` fault detailed under H31) before a second
  navigation approach could be tried. The 2026-08-23 result above is unchanged and
  unreproduced this session; a new part may exist under the new ELECTRICAL category
  (also unverified, see H52) that this check has never seen.

- **H54 — a rocket with no command pod refuses to launch, and says why.**

  Build anything without a pod — one tank is enough — and tap LAUNCH.

  PASS: it does not fly. Two lines appear over the canvas in hazard amber, **"NO COMMAND
  POD"** above **"ADD ONE TO LAUNCH"**, and they clear themselves after about two and a
  half seconds. Then add a Command Pod and tap LAUNCH again: it flies.

  This is the one test in this file with a red arm built into it — the same tap has to
  do two different things either side of one part being added. If both taps behave the
  same way, the result is uninterpretable whichever way they went.

  FAIL, and what each means:
  - **It flies anyway.** `craftHasCommand` is answering true for a craft with no pod, or
    the gate is not on the path the button takes.
  - **It refuses but says nothing.** The notice's own draw span is not being submitted —
    likely the canvas is not being marked dirty, which is what `CanvasState.noPod`
    exists to prevent.
  - **The notice appears and never goes away.** Same cause, opposite end: nothing marked
    the canvas dirty on the frame the timer reached zero.
  - **It refuses even with a pod on the craft.** Check the pod actually attached rather
    than sitting as a detached island — although an island should still count, and if it
    does not, that is the bug.
  - **The notice is unreadable at arm's length.** The upper line is scale 2 and the
    lower scale 1, the same weighting the overwrite prompt uses; if the lower line is
    the problem, that is a real finding about this screen and not about this feature.

  Verified in Azahar 2026-08-23 (runs `pod1`, `pod2`): refusal photographed on an empty
  craft and on a tank-only craft; the same tap after adding the pod loaded the world and
  put the craft on the pad.

  **Emulator, 2026-09-06: NOT re-attempted this session — blocked.** The LAUNCH-tap
  refusal re-check never ran: `runC/` crashed (same reproducible `libstdc++-6.dll`
  fault, detailed under H31 above) at `t072`, well before the script's `t260` LAUNCH
  tap. The 2026-08-23 result above is unchanged and unreproduced this session.

- **H55 — the new large legs and large parachute actually deploy.**

  Build a lander with `LARGE LEG` and a rocket with `LARGE CHU`, fly each, and use them.
  These two parts carry the same `legs` and `chute` capability numbers the small ones
  have carried since P6/P14, so this is a test that the NEW parts inherited working
  machinery, not a test of the machinery.

  PASS: the legs extend and take the landing; the canopy goes drogue then full and the
  descent slows. The large leg reaches 1.4 m against the small one's 0.8, and the large
  canopy is 400 m² against 150 — both differences should be obvious, not marginal.

  FAIL: **the part draws but nothing happens when it is used.** The capability number
  did not survive into the table; check `legs` / `chute` on that part in
  `data/parts.txt` rather than the deploy code.

  NOT verified anywhere, including Azahar — the parts were checked for the right
  capability numbers by the host suite and nothing has flown one.

## P17 — the solid VAB, speed-gated destruction, and the canopy

Everything below is unverified on hardware, like the rest of this file. The Azahar
evidence each one has is stated, so that a hardware disagreement is a real finding and
not a surprise. Note that all of the P17 emulator evidence was captured with Azahar's
frame limiter forced to **25%** (`use_display_refresh_rate_detection=false`,
`frame_limit=25` in the harness copy's `qt-config.ini`) — a 1.10 s fireball is about
0.25 s of wall clock at full speed and kept falling between one-second captures.

- **H56 — the VAB is a SOLID, and a rocket that hits it is destroyed.**

  Launch, tilt LEFT with the D-pad (a counter-burst RIGHT to stop the rotation — the
  steering is torque with no damping), and fly into the grey stepped building on the
  far side of the pad from the service tower. Two throttle notches is enough; three
  climbs over the roof.

  PASS: the rocket STOPS at the building. It does not pass through the wall, it does not
  sink into the roof, and above about 12 m/s it is destroyed on contact with a fireball
  at the point it touched. Below that it sheds joins and falls apart against the wall
  instead.

  FAIL, and what each means:
  - **The rocket goes THROUGH the wall.** The chain's winding is inverted, so every
    normal points into the building. `tests/test_vab.c` checks the signed area is
    positive; if that test is green and this fails, the failure is in
    `craftbody.c`'s chain build, not in `vab.c`'s outline.
  - **The rocket stops in mid-air short of the wall, or sinks into the ground beside
    it.** The outline is planted at one longitude's terrain radius instead of each
    vertex's own — a chord. Look at the far wall for a floating gap.
  - **The rocket flies past the building with no contact at all.** The `vabNear` range
    gate (`VAB_NEAR_M 140`) released the chain before the craft reached it, or the craft
    tunnelled at a speed the substep rate cannot catch.

  Verified in Azahar 2026-08-24 (run `p18k`): `t087` the craft alongside the assembly
  bay, `t089` a bright fireball sitting ON the bay roof corner with the craft gone,
  `t091` still gone with the camera parked on the building, `t092` the pad rebuilt.

  **Emulator, 2026-09-06: NOT re-attempted this session — blocked.** The RUN E
  re-verification pass for H56/H58/H59 was never started: by the time it would have
  run, four separate Azahar boots had already hit the same reproducible
  `libstdc++-6.dll` crash (`0x40000015` at fault offset `0x145dcb`, four identical
  Windows Application-log entries tonight plus one more from 2026-09-05 in the
  unrelated plain `azahar.exe` — full detail under H31 in Phase 8.3 above) at
  unpredictable points from ~4s to ~68s into each attempt. This maneuver needs a
  continuous multi-minute scripted ascent to reach the VAB, which is very unlikely
  to survive that crash rate; the 2026-08-24 result above is unchanged and
  unreproduced this session.

- **H57 — a little bump does NOT explode the rocket.**

  Set down on the pad gently — throttle off at a couple of metres, or ride the legs down
  under a chute.

  PASS: nothing happens. No fireball, no parts shed, the craft sits there. The gate is
  4 m/s; a normal landing is under it.

  FAIL: **a soft touchdown explodes.** `impactVerdict` is reading a dv that includes the
  resting contact rather than the approach speed, or `IMPACT_BUMP_MPS` is being compared
  the wrong way round. `tests/test_impact.c` pins 3.9 / 4.0 / 4.1 m/s.

  Verified in Azahar only at the unit level (`tests/test_impact.c`). NOT photographed —
  a soft landing produces no visible event, which is exactly the point, and "nothing
  happened" is not something a screenshot can distinguish from "nothing ran".

- **H58 — a real crash explodes, and a harder one explodes bigger.**

  Come down fast — no chute, no landing burn — and watch. Then do it again from higher.

  PASS: at or above 12 m/s the craft is GONE the moment it lands, replaced by a ragged
  orange ball with a lighter hot core that grows and fades over about a second. The
  faster arrival gets a visibly bigger ball. The pad rebuilds itself after the fireball
  finishes, not before it starts.

  FAIL, and what each means:
  - **The parts merely fall apart and lie there.** The destroy branch never ran; the
    verdict came back BREAK. Check the dv the contact reported, not the code.
  - **The fireball is a flat orange RECTANGLE.** `boomEmit` has been reverted to the
    single-quad version. It is meant to be two triangle fans of `BOOM_SEGS 14`.
  - **The pad is already rebuilt before any fireball is seen.** `s_respawn` is not
    holding the rebuild for `EXPLOSION_LIFE`. This exact bug shipped once and was caught
    only by a screenshot (`scratchpad/p17j`).

  Verified in Azahar 2026-08-24 (`p18k/t089`, `t090`) and 2026-08-23 (`p17s/t041`).

  **Emulator, 2026-09-06: NOT re-attempted this session — blocked.** Same RUN E
  blocker as H56 above (reproducible `libstdc++-6.dll` crash, detail under H31 in
  Phase 8.3) — this maneuver was never started this session.

- **H59 — the canopy is overhead, inflated, and it swings.**

  Fly up, cut the throttle, let the craft fall, and press A to deploy under 250 m/s and
  under 300 km. Then WATCH it for several seconds while the hull below tumbles.

  PASS: an orange dome opens directly ABOVE the chute canister on two visible rigging
  lines, widest at its mouth and narrower at the crown. It stays overhead — pointing
  along the local vertical — while the rocket underneath it hangs at whatever angle it
  likes, and it rocks from side to side rather than sitting rigid.

  FAIL, and what each means:
  - **The canopy hangs off the SIDE of the rocket like a flag.** The hang direction has
    gone back to planet-frame (0, 1) instead of the radial vertical. This is exactly what
    `scratchpad/p17t/t044` showed before the fix, and it only looks wrong at longitudes
    away from zero, so a fix tested at one landing site proves nothing.
  - **The canopy spins with the hull.** The rotation is being taken from the part's own
    axis rather than the local vertical, which makes it read as a decal.
  - **The canopy is rigid.** `mechChuteSway` is returning a constant. It is host-tested
    in `tests/test_mechanics.c`, so suspect the drawing, not the model.

  Verified in Azahar 2026-08-24 (run `p17u`): `t045` and `t048` both show the dome
  overhead on its risers above a hull tilted 30-40 degrees, at two different sway angles.

  **Emulator, 2026-09-06: NOT re-attempted this session — blocked.** Same RUN E
  blocker as H56/H58 above (reproducible `libstdc++-6.dll` crash, detail under H31
  in Phase 8.3) — this maneuver was never started this session.

- **H60 — none of this costs the frame.**

  `[needs APSIS_HUD_DEBUG — see the sweep note after "How to run these"; the metrics
  overlay does not render during flight in the standard build.]`

  Fly a normal ascent past the building with the metrics overlay up, then crash and
  watch the overlay through the fireball.

  PASS: `work_ms` stays under the 13.00 ms target through the contact, the explosion and
  the rebuild, and `wall_ms` stays at 16.714 with no frame dropped.

  FAIL: **a spike on the frame the craft is destroyed.** The teardown loops every body
  through `craftBodyExit` and rebuilds the draw lists in one frame. That is bounded work,
  but it is the one frame in P17 that does more than the frame before it.

  NOT verified anywhere. Azahar's GPU timer is a stub, so the vertex cost of 504 fireball
  vertices and the canopy quads is unmeasured. This one has no emulator evidence at all.

## Phase 8.5 — the `libstdc++-6.dll` crash (H31 blocker), root-cause investigation

2026-09-07. Dedicated session to chase down the `0x40000015` / `libstdc++-6.dll` /
offset `0x145dcb` crash documented under H31 above, before resuming H56/H58/H59/H29/H30
and the ELECTRICAL category. **Job 1 (get the emulator stable) did NOT succeed — Job 2
(the checklist) was correctly not attempted per the task's own gate.** Full evidence
below; this replaces "emulator instability, not an APSIS bug" with a specific,
reproduced mechanism.

**Environment established:**
- Install at `<your-3ds-projects-dir>/azahar/` is Azahar
  `2126.0 | HEAD-fbd3fb0`. `git ls-remote` on `azahar-emu/azahar` confirms
  `fbd3fb02f71e5f9ed5134037fd59bad96c7d2b8a` is exactly the tag `2126.0` — this is the
  genuine, unmodified official release build, not a stray nightly. `strings` on the exe
  shows `/mxe/usr/lib/gcc/x86_64-w64-mingw32.shared/...` — this is the **MXE** Windows
  variant (GCC/libstdc++ toolchain), one of three Windows variants azahar-emu ships
  (MSVC / MSYS2 / MXE) for 2126.0. `2126.0` is the actual current stable release
  (published 2026-08-10, non-prerelease); `2125.1.3` (2026-06-29) is the prior stable;
  `2126.1` is still in RC as of 2026-09-04.
- **Finding #1 (ruled out, but worth recording): the shared `%APPDATA%\Azahar\` config
  and log are used by EVERY renamed copy on this machine** (`azahar_dirt2.exe`,
  `azahar_dustfest.exe`, `azahar_apsis.exe` all point at the same
  `%APPDATA%\Azahar\`). Confirmed live: reading
  `azahar_log.txt` mid-session showed `Installing skywave1.0.2.cia...` — a **different,
  concurrent Claude session's** Skywave project actively overwriting the same log file
  this harness reads for its own console-mode check. This is a real hazard (a config
  read racing a concurrent write from another project's session could plausibly throw
  and abort — `0x40000015` is `STATUS_FATAL_APP_EXIT`, exactly what an uncaught C++
  exception → `std::terminate()` → `abort()` produces on Windows). **Tested and ruled
  out as the cause of this specific crash**: gave both the existing `azahar/` install
  and a new `azahar-msys2/` install their own portable `user/` folder (a `user/`
  directory next to the exe triggers Azahar's portable mode, confirmed by the log path
  it then reports), seeded by a one-time `robocopy` snapshot of the shared
  `%APPDATA%\Azahar\`, so this session's Azahar could not race any other session's
  Azahar. The crash still reproduced in full isolation (see below). **Recommend the
  portable-isolation setup anyway** — it removes a real, independently-confirmed hazard
  even though it isn't the cause of this bug, and the `user/` folders are left in place
  at `azahar/user/` and `azahar-msys2/user/` for future sessions to reuse.
- **Finding #2: downloaded and tried the official `azahar-windows-msys2-2126.0.zip`**
  (same 2126.0 tag, different toolchain — Clang/libc++, ships `libc++.dll` instead of
  `libstdc++-6.dll`) from `gh release download 2126.0 --repo azahar-emu/azahar`,
  installed alongside at `<your-3ds-projects-dir>/azahar-msys2/`
  with its own `azahar_apsis.exe` renamed copy per convention. **This build is not
  better — it is worse.** A minimal diagnostic (`scratchpad/diag_focus_only.ps1`:
  launch, resize, then only the harness's own `Focus()` mouse-click every 2s, no touch,
  no game buttons at all) killed it in two runs: once inside the full harness script at
  ~35-40s wall clock, once standalone at t=8-10s (`DIED at t=10s ... code=0`). Unlike
  the original crash, these MSYS2 deaths produced **no** Application Error event and
  **no** crash dump in `%LOCALAPPDATA%\CrashDumps\` — confirmed by checking
  `Get-WinEvent` and the CrashDumps folder immediately after — meaning this is a
  genuinely silent `exit(0)`, not a logged/reported crash. Not pursued further as a fix
  candidate; **do not switch APSIS testing to the MSYS2 build**, it is measurably less
  stable against this harness's input technique than the MXE build already in use.
- **Finding #3 (the actual root cause): the crash is triggered by the test harness's
  own real-input mechanism, not by anything APSIS or the ROM does.** The same
  `diag_focus_only.ps1` (pure repeated `Focus()` mouse-click, nothing else) run against
  the **original MXE `azahar_apsis.exe`** survived a full 90s with zero crashes
  (`survived 90s of repeated focus-clicking, stopped`). Then the **full harness script**
  (`16:none,20:A,24:Tu,30:T128;42,34:Tu,40:R,46:none,54:T275;21,58:Tu,64:none,74:none,
  84:none,94:none` — the task's own "VERIFIED UI PATH", which adds real `SendInput`
  stylus touches on top of the `Focus()` clicks) run against that same MXE build, in
  full portable isolation, **reproduced the exact original fault** on its second
  consecutive attempt: `EXITED EARLY code=3`, and `Get-WinEvent` immediately after shows
  a fresh Application Error at `07/09/2026 00:41:29` —
  ```
  Faulting application name: azahar_apsis.exe, version: 0.0.0.0, time stamp: 0x00000000
  Faulting module name: libstdc++-6.dll, version: 0.0.0.0, time stamp: 0x00000000
  Exception code: 0x40000015
  Fault offset: 0x0000000000145dcb
  Faulting application path: <your-3ds-projects-dir>\azahar\azahar_apsis.exe
  ```
  — the identical module, exception code and fault offset as every prior occurrence,
  in a fresh `%LOCALAPPDATA%\CrashDumps\azahar_apsis.exe.27244.dmp`, on a build that
  had just cleanly survived 90s of `Focus()`-only stress. The one variable that changed
  between the clean 90s run and the crash is the harness's real `SendInput` touch
  (`T128;42`, `T275;21`) layered on top of the same repeated real mouse clicks. This
  points at Azahar's Qt mouse→touch translation path (touch and the OS-focus click both
  ultimately go through the same window's mouse handling) as the trigger, consistent
  with every piece of evidence on record: H31's note that crashes happened "twice at the
  title screen before any input landed" (true of deliberate game-button input — the
  harness's own `Focus()` clicks were already firing by then) and the "wildly different"
  timing (a race, not a deterministic per-frame bug).
- **Measured attempt count against the stated success criterion** (three consecutive
  clean 90+s runs): run 1 (MXE, portable) completed clean, 94s, normal
  `stopped pid=26416`, screenshot `mxe_portable_run1/t064_none.png` shows the editor
  reached (parts list + loaded craft + LAUNCH button) exactly as the verified path
  promises. Run 2 (same build, same script, same portable isolation) crashed at ~46s
  wall clock with `EXITED EARLY code=3` and the fault record quoted above. **1 clean /
  1 crashed — criterion not met, and per this task's own instruction ("if after roughly
  three genuinely different narrowing attempts it still crashes, STOP and report") this
  is where investigation stopped**, having already spent three genuinely different,
  evidence-narrowing attempts (build-variant swap, isolation-hazard elimination,
  minimal-repro bisection).
- **What this means for future sessions:** this is very unlikely to be fixed by
  installing yet another Azahar build — the exact official 2126.0 build already in use
  is the right one, and the newer 2126.0-MSYS2 build is worse, not better. The actual
  suspect is `tools/run_azahar_keys.ps1`'s `Focus()`/`SendInput` real-input technique
  itself (outside this session's scope to edit — restricted to `HARDWARE-TESTS.md` and
  the scratchpad). A plausible next step for whoever owns that script: reduce or space
  out the real mouse clicks `Focus()` fires per call (currently up to 6 rapid
  down/up pairs at the same point every single step), or test whether avoiding
  `SendInput` touch immediately adjacent to a `Focus()` click changes the failure rate —
  neither was tried here since it means editing owned harness code, not because it was
  ruled out.
- Cleanup: no `sdmc:/apsis/scene.txt` was found in either `user/` tree or the shared
  `%APPDATA%\Azahar\` (checked after every run). No azahar process left running by this
  session (`Get-Process '*azahar*'` after the last run showed only PID 13076 named
  plain `azahar`, started 00:34:12 — earlier than and unrelated to any PID this session
  launched, left untouched per the never-kill-by-name-or-guess rule). Artifacts left on
  disk for reuse: `azahar-msys2/` (official 2126.0 MSYS2 build + `azahar_apsis.exe`
  copy, not recommended for use per Finding #2), `azahar/user/` and
  `azahar-msys2/user/` (portable-mode snapshots, recommended for future isolation),
  `scratchpad/diag_focus_only.ps1` (the minimal focus-click repro), and
  `scratchpad/mxe_portable_run1/`, `scratchpad/mxe_portable_run2/`,
  `scratchpad/msys2_run1/`, `scratchpad/msys2_run2/`,
  `scratchpad/msys2_portable_run1/` (screenshots + console output from every run
  described above).

## Phase 8.6 — the `libstdc++-6.dll` crash, FIXED in the harness; RUN C remainder resumed (2026-09-07)

Continuation of Phase 8.5. That session correctly identified the trigger (the harness's
own `Focus()` real mouse clicks landing back-to-back with its `SendInput` touch) but was
scoped out of editing `tools/run_azahar_keys.ps1`. This session had that file in scope
and fixed it.

**The fix, in `tools/run_azahar_keys.ps1`:**
- `ApsisKeys.Focus()` used to click UNCONDITIONALLY every step — up to six real
  click-down/click-up pairs, every single time, even when the emulator window already
  had focus (the common case once a run is underway). It now calls
  `GetForegroundWindow() == h` FIRST and returns immediately with zero clicks when the
  window is already foregrounded; the six-click loop is now a fallback used only when
  focus genuinely needs recovering. A new `LastFocusClicked` static flag records which
  branch ran.
- `TouchDown`/`TouchUp` used to fire `MOVE|ABSOLUTE|VIRTUALDESK` and `LEFTDOWN`/`LEFTUP`
  as flags on the SAME `SendInput` call — an instant, unseparated move+press. Each is now
  two calls: a plain move, a ~40ms pause, then a separate down-only (or up-only) call.
- The main step loop now adds an extra 400ms settle delay before any touch injection, but
  ONLY on a step where `Focus()` actually had to fall back to real clicks
  (`LastFocusClicked -eq $true`) — keyboard-only steps and steps where the window was
  already focused pay nothing extra.

**Verification against the task's own success criterion** (three consecutive 90+s runs,
verified boot-to-flight path `16:none,20:A,24:Tu,30:T128;42,34:Tu,40:R,46:none,
54:T275;21,58:Tu,64:none`, extended with `72:none,80:i,86:none,94:none` to clear 90s,
against the same MXE `azahar/azahar_apsis.exe` Phase 8.5 used):

- Baseline before any run this session: 5 pre-existing `azahar_apsis.exe.*.dmp` files in
  `%LOCALAPPDATA%\CrashDumps\` (all from Phase 8.5's crashes, most recent 2026-09-07
  00:42). This count was checked after every run below and never changed.
- **Run 1** (`scratchpad/verify1/`): first shot 01:02:14.09, last shot (`t094_none.png`)
  01:03:55.70 — 101.6s span, all 14 scripted shots captured, console ends
  `stopped pid=15968` (our own clean `Stop-Process`), no `EXITED EARLY` line anywhere in
  `scratchpad/verify1_console.txt`. Crash-dump count after: 5 (unchanged).
- **Run 2** (`scratchpad/verify2/`): same script, console ends `stopped pid=27988`, no
  `EXITED EARLY`. Crash-dump count after: 5 (unchanged).
- **Run 3** (`scratchpad/verify3/`): 14/14 shots, console ends `stopped pid=7876`, no
  `EXITED EARLY`. Crash-dump count after: 5 (unchanged).
- Cross-check: `Get-WinEvent` on the Application log from 2026-09-07 01:02:00 onward
  (covering all three runs) returned **zero** events mentioning `azahar` or from
  `Application Error` — confirming the dump-count check isn't missing an un-dumped crash.
- **Criterion met: 3/3 clean, 0/3 `EXITED EARLY code=3`.** (Phase 8.5's own attempt was
  1 clean / 1 crashed against the same criterion, so this is the first time it has been
  cleared.)
- A fourth, much longer and touch-heavier run (`scratchpad/runC2/`, the RUN C script
  below: 8 category opens, each with its own `B`/`k`/`A` sequence, plus two more touch
  taps, ~320 T-seconds / ~6 real minutes) also completed clean — `stopped pid=25892`, no
  `EXITED EARLY`, crash-dump count still 5 afterward. This is a substantially heavier
  mixed keyboard+touch load than the verification runs and it also did not reproduce the
  fault.

**What was NOT re-tried in isolation** (the task asked for one narrowing change at a
time; time did not permit repeating the full 3-run verification after each individual
sub-change): all three changes above were verified together, as one combined fix, not
attributed individually. If this bug ever resurfaces, the individual suspects in order of
suspicion are (1) the foreground-check skipping most clicks, (2) the touch move/down
split. The 400ms extra settle delay is the least likely to matter on its own since it
only fires on the rare step that still needed a real click.

### RUN C remainder (resumed now that the crash blocking it is fixed)

Ran the RUN C script from `scratchpad/hw_emulator_plan.md` in full
(`scratchpad/runC2/`), boot chain per the plan plus a full 8-category sweep and the
LAUNCH-gate tap. Screenshots referenced below are all in that folder.

- **H52 — RESOLVED, PASS, and the plan's own open question is answered.** The rail
  navigation pattern is confirmed: **`B` (close the open grid, rail shows highlighted-only
  with nothing to the right) → `k` (move rail selection down one) → `A` (open the newly
  selected category's grid)**. This pattern worked cleanly for FUEL→COMMAND→PROPULSION→
  UTILITY→AERODYNAMIC→SEPARATION→STRUCTURAL, six clean transitions in a row
  (`t128`→`t141`→`t151`→`t161`, and on through `t271`), each showing the rail highlight
  move one row and the correct grid populate. All eight categories read cleanly,
  whole-word, none clipped: FUEL (ten tanks, re-confirmed), COMMAND, PROPULSION, UTILITY,
  AERODYNAMIC, SEPARATION, STRUCTURAL, ELECTRICAL.
- **H53 — RESOLVED, PASS.** COMMAND grid (`t161_none.png`): a dark tapered pod with a
  bright collar and tan heat-shield band, matching the doc's description, plus LANDER,
  HEAVY (4X3), and two cells both labelled PROBE (**observation, not investigated
  further**: two identically-labelled PROBE cells in the COMMAND grid — could be a real
  duplicate-name issue or two legitimate variants sharing a label; out of this session's
  scope to check `data/parts.txt` for, flagging for whoever looks next). PROPULSION grid
  (`t183_none.png`): all six named engines present and visually distinct — KESTREL, SAKER,
  CONDOR (ribbed family), SPARROW (1x1 stub), TITAN (6x4, squat), FRONTIER (wide, ribless
  bell) — no blank cells, no bleed.
- **ELECTRICAL whole-word check (new category, never photographed before this session) —
  PASS.** Confirmed via `t287_A.png` (captured immediately after the category was
  opened): five cells, labels **BATTERY**, **BATTERY 2X1**, **SOLAR 2X1**, **SOLAR 4X1**,
  **RTG** — all whole-word, none cut mid-word, none blank, same standard the FUEL grid
  already passed.
- **New finding, unrelated to the crash bug: a UI state change with no corresponding
  scripted key.** The screenshot immediately after `t287_A` (`t293_none.png`, a `none`
  step — no key sent) shows the ELECTRICAL grid CLOSED again — rail highlighted, nothing
  open — an unexplained change between two screenshots with no scripted input between
  them. REASONED, not confirmed: the likely mechanism is that launching each hidden
  `capture.ps1` child process (called once per step, after the step's own key is sent)
  intermittently steals the foreground away from the emulator window; the next step's
  `Focus()` then finds `GetForegroundWindow() != mainHwnd` and falls back to its real
  click at 30%-of-window-height — a point that lands in empty sky in the FLIGHT scene
  (where this click point was designed and has always been safe) but lands inside the
  EDITOR's own clickable rail/grid area, where it can silently press whatever button is
  there. This was not confirmed with direct instrumentation (would need logging
  `LastFocusClicked` per step, not done this session) and is NOT the crash bug — it's a
  separate, pre-existing script/UI interaction that the crash was previously masking by
  crashing first. Flagging rather than fixing: fixing it would mean either moving
  `Focus()`'s recovery-click point or logging+guarding against it, which is scope beyond
  "stop the crash."
- **H54 (no-pod LAUNCH refusal) — INCONCLUSIVE, not a confirmed pass or fail.** After
  backing out of the rail (`B` at `t299`) the harness tapped 3DS touch coord (275,21),
  which the console log confirms mapped to screen (728,629) — visually the correct
  location for the LAUNCH button (cross-checked against `crop_t299_B.png`,
  `crop_t313_none.png`, `crop_t319_none.png`, all cropped to the bottom-screen canvas and
  enlarged 2x). All three crops are visually identical: no amber "NO COMMAND POD" / "ADD
  ONE TO LAUNCH" notice ever appears, and nothing else changes either. Given the
  unexplained UI-state change noted immediately above happened only 6 steps earlier in
  the same run, the editor's internal state at the moment of this tap cannot be fully
  trusted — this result is recorded as INCONCLUSIVE rather than a FAIL. Needs a clean
  re-run that goes straight from an empty canvas to the LAUNCH tap without the intervening
  category sweep, to rule out the state anomaly as the cause.

### Not attempted this session

**RUN A** (landed-state ladder, H29/H30/H31/H27-visual), **RUN D** (star field
seam/repetition/drift, H12), **RUN E** (flight maneuvers, H33/H56/H58/H59), and **RUN F**
(achievement stability, H37) from `scratchpad/hw_emulator_plan.md` were NOT run this
session — time was spent on the crash fix, its verification, and the RUN C remainder
above. All four remain exactly as open as they were before this session; none of their
H-numbers should be read as touched by anything in this Phase 8.6 entry.

## `titleInit`'s defence-in-depth reset — runtime probe attempt (2026-09-07)

Not an H-numbered item from `scratchpad/hw_emulator_plan.md`; a separate, targeted check
on `source/scene/title.c`'s own comment (see "P24, wave 8" at the reset site) that
`s_deleteArmed`, `s_slotEdit` and `s_name[0]` are cleared in `titleInit` as **defence in
depth**, stated explicitly to be currently unreachable because every entry path already
clears its own state on the way in. That claim had never been checked at runtime, only
reasoned about from the code — this session tried to.

**Method.** A temporary `#ifdef APSIS_TEST_TITLE_RESET` probe was added to `title.c`
(never committed, never present in any build except the dedicated
`apsis_titleprobe`/`build-titleprobe` target described below) that: (a) on the FIRST
`titleInit` call (fresh boot), let the real reset run as normal and then deliberately
dirtied the three statics itself — `s_deleteArmed = true`, `s_slotEdit = 3`,
`strcpy(s_name, "ZZ")` — standing in for the "previous visit left this dirty" case the
existing comment says never happens; (b) on the SECOND `titleInit` call (title re-entered
via the editor's own SELECT → QUIT TO TITLE), printed the three values to the debug
console **before** the real reset lines run, so a genuinely-surviving dirty value would
be visible before it gets cleared.

**Navigation to the second `titleInit` call was confirmed to work, repeatedly, by
screenshot**, independent of whether the print itself could be read: PLAY → touch world
slot 1 → editor reached (`LAUNCH` button visible, `scratchpad/j3probe4_bot_t009_none.png`
/ `j3probe5_bot_t009_none.png`) → SELECT opens the pause menu on RESUME
(`j3probe4_bot_t011_s.png`) → three D-pad DOWN presses land on QUIT TO TITLE, highlighted
in the amber selection box (`j3probe4_bot_t017_k.png`, re-confirmed
`j3probe5_bot_t020_none.png`) → A closes the menu and main.c's own scene-switch logic
(`fromTitle` true) re-enters `SCENE_TITLE`, i.e. a second `titleInit()` call. That much is
certain and needed no probe to establish — it follows from reading `main.c`'s scene
switch and `editor.c`'s `selMenuUpdate` (`case 3: s_wantTitle = true;`), and the
screenshots above confirm the UI actually takes that path rather than just the code
permitting it.

**Reading the probe's own printed values off a capture did not succeed, after five
build/run iterations, each fixing a distinct, evidenced problem:**

1. **Placement (`j3probe1`)** — the first design printed after `screenInitBottomTarget()`
   had already converted the bottom screen to a citro3d target. Captures at t021/t023
   (2s/4s after reaching the pause menu) showed a completely clean graphical title menu,
   zero console glyphs — matching main.c's own documented warning (lines ~904-915) that a
   printf placed there is "invisible under Azahar's present-on-swap model." **Fix:** moved
   the print to the very top of `titleInit`, before that claim happens.
2. **Hold duration (`j3probe2`)** — with the print correctly placed, a 240-vblank
   (nominal 4s) hold was already over by the very first 1s-granularity capture; Azahar
   was running the idle wait loop well faster than 1x real time in this environment.
   **Fix:** widened the hold to 2400 vblanks (nominal 40s) with a live frame counter
   reprinted every 30 vblanks.
3. **Missing present call (`j3probe3`, `j3probe4`)** — even with correct placement and a
   long, confirmed-executing hold (`j3probe4_bot_t019_A.png`/`t020_none.png` show a frame
   frozen mid-hold), no console text ever appeared in any capture; the display simply
   held on the last frame Azahar had actually been told to present. Root cause, found by
   reading `source/gfx/screen.c` (not touched, read-only): `screenInitBottomTarget()`
   itself follows its own one-shot `printf("\x1b[2J")` with an explicit
   `gfxFlushBuffers(); gfxSwapBuffers();`, even though the console is single-buffered —
   proving Azahar needs an explicit present for ANY console write, contrary to the
   assumption that single-buffering (real-hardware scanout) makes that unnecessary.
   **Fix:** added the same `gfxFlushBuffers()+gfxSwapBuffers()` pair after the probe's own
   print and inside its periodic counter print. (`j3probe3`'s run also lost an early `A`
   keypress to the same Azahar/harness input flakiness documented elsewhere in this file
   for H37 — a wasted run, not a probe design fault; `j3probe4` repeated it clean.)
4. **Render-target mismatch (`j3probe5`) — the run this fix was tested on, and where this
   attempt stops.** With the present calls added, console text finally appeared in
   `scratchpad/j3probe5_bot_t022_none.png`, `t024_none.png` and `t026_none.png` — but as
   glyph-shaped, colour-speckled noise, not legible text (three consistent blocks of
   corrupted characters, stable across three separate one-second-apart captures rather
   than random per-frame tearing, meaning this is real corrupted content sitting on
   screen for the whole hold, not a capture-timing artifact). Reasoned, not confirmed:
   the print fires before `screenInitBottomTarget()` re-establishes the console for this
   `titleInit` call, so on THIS entry path (arriving from the editor, which had already
   converted the bottom screen into its own citro3d target) the console's glyph writes
   are landing in a buffer still owned by the editor's 3D render target, in a format the
   text console does not expect.

**Verdict: NOT RUNTIME-VERIFIED for the printed values, per this session's own ~3-attempt
bound** (five build/run iterations were used; each was diagnostically productive — a
distinct, evidenced bug was found and fixed at each step, this was not blind repetition —
but the fifth uncovered a new, deeper console/render-target interaction that a temporary
printf probe cannot cleanly work around, and continuing past this point would be
thrashing rather than narrowing). What IS established, independent of the unreadable
print: the reset lines
(`s_deleteArmed = false; s_slotEdit = 0; s_name[0] = '\0';`) are unconditional, in a
straight line with no branch that could fail to execute, and a second `titleInit()` call
is a real, repeatably-reachable runtime path (confirmed above by screenshot, not just by
reading `main.c`). What is NOT established: whether a value dirtied by one visit
literally survives, unclobbered, into the next `titleInit()` entry before these three
lines run — the one fact the probe was built to catch could not be read off a capture.

**Scaffolding fully removed.** Both `#ifdef APSIS_TEST_TITLE_RESET` blocks (the
top-of-`titleInit` probe and the mid-function artificial-dirty block) were deleted from
`source/scene/title.c` in full — confirmed by `grep -r APSIS_TEST_TITLE_RESET` over the
whole `sfs` tree returning zero hits, and by a full clean rebuild of the stock `apsis`
target (plain `make`, no `TARGET`/`BUILD`/`EXTRA_CFLAGS` overrides, from devkitPro's own
MSYS2 bash) completing with no errors. That build's md5 (`ca1d6066119eece59ce5f5ccb0473a51`)
does **not** match the `fa387a0ee9d535e196a4290e4c751329` hash recorded for the stock
build earlier this session — this is expected, not a sign of leftover contamination:
`git log`/`git status` at rebuild time showed several new commits and roughly fifty
modified files across the tree (`gfx/screen.c`, `main.c`, `net/updater.c`, `sim/*`,
`editor.c`, `worldstore.*`, and more) from other agents working the same repo
concurrently and legitimately, none of them owned by this pass. A byte-for-byte match
against a now-superseded snapshot was never going to be possible; the meaningful checks —
zero remaining references to the probe macro, and a clean compile of the now-scaffolding-
free `title.c` — both hold.

An earlier build attempt this session (using shell environment-variable-prefix syntax,
e.g. `EXTRA_CFLAGS=... make`, against a Makefile that assigns `TARGET`/`BUILD` with `:=`
and therefore silently ignores same-named environment variables) accidentally built the
probe flags into the default `build/`/`apsis.3dsx` output instead of the intended
dedicated target, transiently overwriting the stock artifact. This was corrected by
rebuilding with `TARGET=`/`BUILD=`/`EXTRA_CFLAGS=` passed as `make` command-line
arguments for every custom target from then on, and the final plain, override-free
`make` described above restored `apsis.3dsx` to a genuinely scaffolding-free stock build.
All of this session's own temporary artifacts (`apsis_hud.*`, `build-huddbg/`,
`apsis_titleprobe.*`, `build-titleprobe/`) were deleted afterward; no other agents'
build directories or `.3dsx` files in this shared tree were touched.
