# Agent Note: clip over-extension eats a visible border stripe near output edges

Status: proposed

## Problem

When a window slides partly off an output edge by less than one border
width, the visible surface clip grows to cover part of the border rect on
that edge, hiding a thin stripe of it.

`client_draw_border` (`src/animation/client.h:604-673`) clips the client's
surface node to `clipped_region.area`, built from `inner_surface_*` values.
Two adjustment blocks run in sequence. The first (verified unchanged,
`:658-661`) shrinks the inner surface when the client is clipped on its
left/top by more than its own border width:

```c
if (left > c->bw)
	inner_surface_width = inner_surface_width - left + bw;
if (top > c->bw)
	inner_surface_height = inner_surface_height - top + bw;
```

The second, at `src/animation/client.h:662-666` — confirmed at exactly this
line range, matching `tasks.md` with no drift — grows the inner surface
whenever the client is clipped at all on its right/bottom, with no lower
bound relating the growth to the border width:

```c
if (right > 0)
	inner_surface_width = MANGO_MIN(cur.width, inner_surface_width + right);
if (bottom > 0)
	inner_surface_height =
		MANGO_MIN(cur.height, inner_surface_height + bottom);
```

`right`/`bottom` here are `offsets.width`/`offsets.height`, the pixel amount
of the client that is clipped off-output on that edge (per `D-07`'s framing
of this function's call site in `client_draw_frame`). Unlike the left/top
case, this block fires for *any* `right > 0`, not only when `right` exceeds
the border width, and it unconditionally adds the full clip amount back onto
`inner_surface_width`/`_height`. When a window has slid off the right or
bottom output edge by an amount smaller than its own border width
(`0 < right < bw`), the inner surface region grows into space that the
border rect (`c->border`, positioned and sized separately at
`:673-676`) was still occupying, and the clip painted on top of the surface
now covers part of the border's visible pixels on that edge — a stripe of
border, up to `right` px wide, disappears while the window is between fully
on-output and clipped by a full border width.

## Proposal

Mirror the left/top block's threshold on the right/bottom block, so growth
only compensates for clipping beyond the border width, not any nonzero
amount:

```c
if (right > c->bw)
	inner_surface_width = MANGO_MIN(cur.width, inner_surface_width + right - bw);
if (bottom > c->bw)
	inner_surface_height =
		MANGO_MIN(cur.height, inner_surface_height + bottom - bw);
```

The exact arithmetic needs deriving against the same worked-example
discipline `research.md` D-04 used for the left/top block (it explicitly
calls out `:658` as a folded guard-plus-body pair for exactly this kind of
edge case) — this note identifies the asymmetry and its mechanism, not a
verified replacement formula.

## Alternatives considered

**Fix in this feature's diff.** Rejected per `PLAN.md`'s scope decision.
`L1-BW` owns this exact file and function for the per-edge border split, and
this site is directly adjacent to code the split touches (`c->bw` is read
three lines above, at `:645`). But the split's own resolution for this
region (`research.md` D-04, `animation/client.h:648/658/660`) explicitly
scopes itself to the *left*-side guard-and-body fold and says nothing about
the right/bottom block, meaning this asymmetry predates the split and isn't
one of the 182 catalogued sites. Fixing it inline would move pixels this
feature isn't meant to move and make the split's own diff harder to review
in isolation.

**Treat the asymmetry as intentional** (perhaps right/bottom clipping is
meant to reveal more of the surface as compensation, unlike left/top).
Rejected: nothing distinguishes the physical semantics of a window sliding
off the right edge from one sliding off the left edge that would justify
different thresholds, and the effect (an eaten border stripe) is a rendering
artifact, not a intentional design difference in behaviour.

## Acceptance criteria

None of the 7 current scenarios positions a client partially off an output
edge, so this would not show up in `tools/gate-baseline/manifest.txt`
unchanged as-is. It is the most directly provable of the six defects with
existing tooling: `tools/measure-border.py` already measures per-edge drawn
border width from a colour-tagged screenshot. Proof needs one new scenario
that positions a client so its right (or bottom) edge extends
`0 < N < borderpx` pixels past the output edge, then runs
`tools/measure-border.py` against it.

- Before the fix: the measured `right=` (or `bottom=`) value in the
  `measure-border.py` output is less than the configured `borderpx` for that
  edge — the stripe is visibly thinner or absent depending on `N`.
- After the fix: the measured value matches `borderpx` up until the client
  is clipped by a full border width or more, then degrades gracefully as
  expected.

## Risks

- The corrected formula proposed above is a first-pass mirror of the
  existing left/top logic and has not been checked against
  `MANGO_MIN`/`GEZERO` edge cases the way `research.md`'s D-04 checked the
  left/top fold; it should be re-derived with the same worked-example rigor
  before landing, not applied verbatim.
- This function also handles the `right > 0`/`bottom > 0` growth for
  reasons unrelated to a partially-offscreen window (any output-edge clip
  reason funnels through the same `offsets` parameter); confirming no other
  caller relies on today's unconditional growth is part of the fix.
