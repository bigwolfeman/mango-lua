# Agent Note: find_animation_curve_at never returns zero

Status: implemented

## Problem

`research.md` D-08 derives, by hand-tracing the binary search in
`find_animation_curve_at()` (`src/animation/common.h:80`), that a negative `t`
returns `baked_points[1].y` rather than zero. The whole decoration settle delay
design rests on that: if negative elapsed eased to zero, the delay could be
folded into the progress value, and if it does not, the delay must gate before
the easing call or every delayed transition opens with a visible jump.

The derivation had never been executed. `tasks.md` T082 exists to settle it.

## Decision

`tools/probe/` builds a standalone probe. `build-curve-probe.sh` splices
`calculate_animation_curve_at`, `init_baked_points` and
`find_animation_curve_at` out of `src/animation/common.h` with `awk`, byte for
byte, and compiles them against minimal stand-ins for `struct dvec2` and the
`config` curve arrays. It asserts each of the three functions landed in the
splice, so a rename upstream fails the build rather than silently testing
nothing. The probe therefore exercises shipped code, not a re-implementation.

Measured, with the default move curve `(0.46, 1.0, 0.29, 0.99)`:

```
baked_points_move[1] = (0.0053827900, 0.0117181705)
find_animation_curve_at(-1.0,   MOVE) = 0.011718170538
find_animation_curve_at(-1e-9,  MOVE) = 0.011718170538
find_animation_curve_at( 0.0,   MOVE) = 0.011718170538
find_animation_curve_at( 0.5,   MOVE) = 0.947074488093
find_animation_curve_at( 1.0,   MOVE) = 1.000000000000
```

D-08 is confirmed. The settle delay gates before the easing call.

## Consequences

The probe found something the derivation did not predict: the function returns
`0.0117` at `t = 0.0` as well. `up` starts at `BAKED_POINTS_COUNT - 1` and the
loop returns `baked_points[up].y`, so `up` can never reach index 0. Every
animation in the compositor therefore begins 1.17% of the way along its curve
rather than at its start.

That is pre-existing, applies to every animated property, and is out of scope
for `001-scriptable-decorations`. It is recorded because it is a second,
independent reason the settle delay must gate before easing: there is no input
value that makes this function return zero.

## Alternatives considered

**Trust the hand trace.** Rejected; that is what T082 exists to stop. The trace
was right about negative `t` and missed the `t = 0` case entirely, which is the
argument for executing derivations rather than reading them.

**Link the probe against the real `config` struct.** Rejected. `config` is
defined in `src/config/parse_config.h`, which is part of `mango.c`'s inlined
header set and drags in the whole compositor. The spliced functions read only
seven `double[4]` fields, so a stand-in with those fields tests the same code
with none of the coupling.

**Add a meson `test()` target.** Deferred. This repository has no test
infrastructure and adding one target implies a suite that does not exist. The
probe is a shell script that exits non-zero on failure and can be wired into a
suite the day one exists.
