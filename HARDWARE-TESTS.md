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

- **H28 — a touchdown really happens on hardware.** Boot the world scene and do
  nothing for ten seconds. Row 21 of the bottom screen must go from
  `clr +0.005m AWAKE I 63559  --  0/0` to `... LAND1/0` within about half a second
  of the rocket settling. PASS = `LAND` appears and the touchdown counter reads 1.
  FAIL = it stays `--` (the policy is too tight for the real solver's contact
  residual), or it flickers between `LAND` and `--` (the dwell is being reset by
  noise the emulator does not produce). Azahar claims touchdown on frame 31, exactly
  thirty 1/60 s frames after boot.

- **H29 — the parked craft does not creep.** With `LAND` showing, leave it alone for
  two minutes. `clr` must not drift and the rocket must not slide down the slope it
  is on. PASS = `clr` identical at the start and the end. FAIL = any drift at all;
  the fix is meant to be the authority for position, so drift means Box2D is still
  being stepped underneath it.

- **H30 — full warp while landed, at real frame times.** With `LAND` showing, press
  SELECT eight times. Row 18 must read `x100000` and `8/8`, and the frame must stay
  inside budget while it does. PASS = the ladder reaches the top and the rocket does
  not move. FAIL = the level stops short (Azahar reads 7 without the parked rule, so
  a hardware reading of 7 means the flag is not reaching `warpMaxLevel`), or the
  craft sinks/jumps while warped. Azahar: `0/8` parked, `0/7` with the rule disabled.

- **H31 — lift-off is immediate and does not teleport.** From `LAND`, hold D-pad up.
  PASS = `LAND` becomes `--` and the counter goes `1/0` → `1/1` on the SAME frame the
  throttle first reads non-zero, and the rocket rises from exactly where it was
  standing with no visible jump. FAIL = a frame of nothing happening before it moves,
  or any positional jump on the first thrusting frame — that is the fix being handed
  back wrong through `craftBodySetState`. Azahar: `clr+18.928m ... --  1/1`.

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
  entry (kill RCS with Y, do not steer). PASS = the fireball stays put ahead of the
  craft along the flight path while the rocket rotates inside it. FAIL = the glow
  rotates with the rocket, which would mean `heatDrawBuild` is being handed a craft
  rotation rather than the velocity. Not reproducible in Azahar: the probe zeroes the
  spin so the measurement is not confounded by the default craft's uncommanded roll, so
  this specific behaviour has NEVER been seen, only reasoned about from the code.

- **H34 — a burn-up destroys the craft on hardware and does not hitch.** Reenter steeply
  enough to pass 1800 K (HUD row 26, right-hand `*NNNNK`). PASS = the craft comes apart
  over a handful of frames, `bodies` climbs, row 29's `bNN` counter climbs, `brk` stays
  at **0** (proving it was heat and not drag load), and the frame counter does not visibly
  stutter. FAIL = a stall of more than a frame or two, or `brk` climbing — that would be
  5.3's drag-load path firing instead. Azahar: bodies 1→5 over four frames at 1.468 /
  1.488 / 1.523 / 1.562 ms against a 1.317 ms quiet median, `brk 0` throughout.

- **H35 — the whole entry stays inside budget on the real ARM11.** Run the entry with the
  metrics overlay up. PASS = `work` stays under **13.00 ms** for the entire descent,
  including the frames where several glowing fragments are on screen at once. FAIL = any
  frame over budget — record which, and whether it coincides with the burn-up. Azahar
  (which does NOT reproduce the real core's cache behaviour) measured +0.015 ms for one
  glowing body and p50 1.483 ms with five, both far inside budget, so this test is
  looking for a hardware-only cost rather than confirming a known one.

- **H36 — the mission readout is legible on the real 3.0-inch panel.** Boot the flight
  scene and look at the RIGHT-HAND END OF ROW 15 on the bottom screen, immediately after
  `log sdmc:/apsis/frames.csv`. PASS = ` MA-L-  2/32` is readable as four flag letters and
  a fraction, with a visible gap between the CSV path and the `M`. FAIL = the two fields run
  together, or the four flag characters cannot be told apart at arm's length — the console
  is 40 columns on a 320 px screen, and this is the ONLY field on it that is a string of
  single characters rather than a number, so it is the one most likely to be unreadable.
  Azahar (which renders the console at 2.75x) shows it cleanly, which is not the same test.

- **H37 — an achievement is earned once and does not flicker.** Fly anything to a stable
  orbit, or simply sit on the pad and watch the `L` appear. PASS = the letter appears once
  and stays, and the score steps by exactly 1. FAIL = a letter that blinks, or a score that
  climbs while nothing new is happening — that would mean `missionEarn` is returning true
  more than once, which is the single assumption everything else in `sim/mission.h` rests
  on. Host-tested (240 consecutive frames of the same earn score once) and seen in Azahar
  over 2,940 frames, but never on hardware.

- **H38 — LANDED on a body that is not Earth.** Land on the Moon and check the flag string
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

- **H42 — the restored world is not quietly wrong.** After a restore, watch the HUD for
  ten seconds. PASS = `bodies` matches what was saved, `brk 0`, `dsp 0`, `b0`, and the
  altitude and speed continue from where they left off. FAIL = the craft coming apart, a
  body count that climbs on its own, or a burn-up counter that moves. This is exactly the
  failure the heat-policy bug produced (`bodies 5 ... b9` two seconds after a load), and
  the shape of it — a scene-wide constant left at zero on one of two paths — is the shape
  any other one would take.

- **H43 — START is the only way out, and the player will find it.** PASS = pressing START
  leaves the scene and the next boot resumes. FAIL = the player powers off in flight and
  loses the session, which is the current design and not a bug. This is here because it is
  a judgement about the game and not about the code: there is no free button on the 3DS
  face for a manual save, and whether APSIS should autosave periodically is a decision
  PLAN.md does not make.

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
  (`source/scene/world.c:3595`) and not a measurement — on hardware the honest check is
  whether removing the terrain draw moves `gpu_ms` by roughly a quarter.

- **H45 — 2.460 MB of linear and 0.732 MB of VRAM, on a console that really only has
  them.** Azahar reports `envGetLinearHeapSize()` as 33,554,432 B and `OS_VRAM_SIZE` as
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
