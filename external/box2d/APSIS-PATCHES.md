# APSIS patches to vendored Box2D 2.4.1

This directory is upstream Box2D with the changes below applied. **Anything that
re-vendors or updates the library must re-apply them**, or the symptom returns and
looks like a physics bug rather than a missing patch.

---

## 1. `b2_maxTranslation`: 2.0 m -> 256.0 m

**File:** `include/box2d/b2_common.h`
**Added:** Phase 4.4, 2026-08-18.

### What

```c
// before
#define b2_maxTranslation  (2.0f * b2_lengthUnitsPerMeter)
// after
#define b2_maxTranslation  (256.0f * b2_lengthUnitsPerMeter)
```

`b2_maxTranslationSquared` derives from it and needed no separate change. The constant
is read in exactly one file, `src/dynamics/b2_island.cpp`, at four places — the two
velocity-integration clamps in `b2Island::Solve` and `b2Island::SolveTOI`.

### Why

Box2D's stock value is a **hard speed cap** of `2.0 / dt`. APSIS steps at a fixed
1/60 s (`CRAFTBODY_STEP`), so the cap is **120.0 m/s**, and Box2D applies it by
silently scaling the velocity down — no warning, no flag, nothing on any counter.

It was found by measurement, not by reading: the Phase 4.4 ascent readout showed a
rocket at **TWR 8.65** holding **exactly +120.0 m/s** from t=20 s to t=70 s while its
altitude climbed linearly (1697 m -> 7844 m, which is 120 m/s to three figures). Thrust,
fuel burn and mass loss were all correct on the same rows; only the integrator was
wrong.

A rocket is precisely the body this cap cannot be applied to. With the placeholder
surface gravity of 9.81 m/s^2 and a reference radius of 318,550 m, circular orbital
velocity is `sqrt(g*R)` = **1768 m/s**, which is 29.5 m per step — fifteen times over
the stock limit. PLAN.md 6.1 hands the craft to the on-rails Kepler solver only above
the atmosphere and only with no thrust, so Box2D has to carry a thrusting craft through
the whole 50 km of atmosphere and past the speed of sound to get there.

### Why 256, and why 64 was not enough

The first attempt was 64 m/step = **3840 m/s**, reasoned from escape velocity
(`sqrt(2) * 1768` = 2500 m/s) plus margin. Measurement killed it: the same two-part test
rocket flown straight up at full throttle burned out at **+3804.4 m/s** — 99% of the new
cap. Reasoning about the ceiling was not enough; the rocket had to be flown into it.

256 m/step is **15,360 m/s**, which is far past anything a craft can reach in a 1:20-scale
system, and `b2Dot(translation, translation)` at that size is ~65,000 — nowhere near float
trouble in `b2_island.cpp`. It is still a bound, so a numerical blow-up is still contained;
it is just a bound no rocket can touch. A round power of two so that nobody reads it as a
tuned number.

### What was given up — and what it turned out not to be

The clamp is described as a numerical guard, and the worry was that it was also doing
real work: stopping a fast body tunnelling through thin static geometry in one step.

**It was not.** Box2D runs continuous collision against static geometry unconditionally.
Both gates are `||` against "the other body is not dynamic":

```cpp
// b2_world.cpp:660, b2World::SolveTOI
bool collideA = bA->IsBullet() || typeA != b2_dynamicBody;
bool collideB = bB->IsBullet() || typeB != b2_dynamicBody;
if (collideA == false && collideB == false) continue;
// and b2_world.cpp:800, b2World::Solve — same rule, other way round
if (other->m_type == b2_dynamicBody && body->IsBullet() == false && other->IsBullet() == false)
	continue;
```

A static chain makes `collideB` true on its own, so the craft is swept whatever the
bullet flag says. This was measured, not assumed: `CRAFT_DROP` was temporarily set to
20,000 m so the craft strikes the ground at **626 m/s** — 10.4 m per 1/60 s step, five
times the stock clamp — and the run was flown twice, once with `b2cBodySetBullet(body,
true)` and once with `false`. Both ended identically, resting on the terrain:

| | `alt` | `v` | `clr` |
|---|---|---|---|
| bullet on | 42 m | −0.8 m/s | +0.009 m |
| bullet off | 44 m | −0.9 m/s | +0.009 m |

No tunnelling either way. **The red check could not go red**, which is the honest
result: nothing was given up here, and the raised clamp costs no collision robustness
against terrain.

`b2cBodySetBullet(body, true)` is kept in `phys/craftbody.c` anyway, for the case the
flag *does* govern — dynamic-vs-dynamic. A booster separated at 2 km/s falling past the
craft (PLAN.md Phase 5) is exactly that case, and it is not covered by the static rule
above.

### How to verify it is still applied

Launch, hold D-pad up, and read the `alt`/`v` row on the bottom screen. A vertical
speed that parks at exactly `+120.0` and stays there under thrust means the patch is
gone.
