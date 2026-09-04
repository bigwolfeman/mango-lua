# Agent Note: shadow offset bias

Status: proposed

## Problem

Every drawn shadow sits `shadows_size` pixels down and to the right of the
window or layer it belongs to. At the default `shadows_size=10` this reads as
a light source coming from the top-left, which is probably not intended, and
is visible on every shadowed surface in the compositor.

`client_draw_shadow` (`src/animation/client.h:318-323`) builds the shadow's
scene box like this:

```c
struct wlr_box shadow_box = {
	.x = config.shadows_position_x + bwoffset,
	.y = config.shadows_position_y + bwoffset,
	.width = width + 2 * delta,
	.height = height + 2 * delta,
};
```

`delta` (line 309) reduces to `config.shadows_size` for a client with no
border, by the algebra in `research.md` D-03: the `bw` terms it carries
cancel against `client_actual_size()` having already stripped the border. So
`shadow_box` is `2 * shadows_size` wider and taller than the window box, but
its `x`/`y` origin is left at the window's own origin (`shadows_position_x`,
normally `0`) instead of being pulled back by `delta`. A box that grows by
`2*delta` in each dimension but keeps its top-left corner fixed grows only
down and right, not outward from centre.

The identical pattern is present, independently, in the layer-shell shadow
path — confirmed at `src/animation/layer.h:204-208`:

```c
struct wlr_box shadow_box = {
	.x = config.shadows_position_x,
	.y = config.shadows_position_y,
	.width = width + 2 * delta,
	.height = height + 2 * delta,
};
```

Layers have no border and no `bwoffset` term to obscure the bug, which is why
this is the cleaner of the two sites to reason from. Its presence there, on a
code path this fork has not touched, is why the defect is classed upstream
rather than a fork regression.

The GLSL side takes the CPU-computed box at face value and does not
compensate: `main()` in scenefx's `box_shadow.frag`
(`render/fx_renderer/shaders/box_shadow.frag:73`, pinned rev
`37ccd723bef49e6891156ffafce8f549f01446cc` per `flake.lock`) computes

```glsl
float shadow_alpha = v_color.a * roundedBoxShadow(
        position + blur_sigma,
        position + size - blur_sigma,
        gl_FragCoord.xy, blur_sigma * 0.5,
        corner_radius);
```

treating `position` as the shadow rectangle's literal top-left corner. There
is no shader-side recentring, so the CPU-side origin bug is the entire cause.
This `.frag` file is not vendored in this repository (scenefx ships as a
compiled system package here); the line was confirmed against the pinned
upstream revision via the GitHub API, not against a local checkout.

## Proposal

Shift the box origin back by `delta` on each axis so the growth is centred:

```c
struct wlr_box shadow_box = {
	.x = config.shadows_position_x - delta,
	.y = config.shadows_position_y - delta,
	.width = width + 2 * delta,
	.height = height + 2 * delta,
};
```

and the matching change in `layer.h`. The `intersection_box` compensation
that follows both blocks (`client.h:327-328`, `layer.h:213-214`) subtracts
`config.shadows_position_x`/`_y` without the `bwoffset`/`delta` term already
folded in, so it needs re-deriving alongside the box change, not copied
as-is.

## Alternatives considered

**Fix in this feature's diff.** Rejected per `tasks.md` assumption (a) and
`PLAN.md`'s scope decision: any pixel change to `client_draw_shadow` moves
every shadowed capture in `tools/gate-baseline/manifest.txt`, and none of the
182 border-split sites need this function to change. Bundling it would make
Gate 1 (`SC-003`, pixel-identical output) untestable as a check on the border
split alone.

**Leave it as intentional (a stylised drop-shadow look).** Considered and
rejected: nothing in `docs/` or `assets/config.conf` documents a directional
light source, `shadows_position_x`/`_y` already exist as the config surface
for a deliberate offset, and the bias exists identically in the borderless
layer path where there is no other geometry to blame it on.

**Fix only the client path, leave the layer path.** Rejected: the layer path
has the same formula and the same evidence; fixing one and not the other
would leave an inconsistency between window shadows and layer-surface (bar,
panel) shadows with no basis for the difference.

## Acceptance criteria

Not provable by the current 7-scenario suite as it stands: every config in
`tools/gate-conf/` sets `shadows=0`. Proof needs a new gate scenario (an
8th `tools/gate-conf/*.conf` with `shadows=1` and a non-default
`shadows_size`, plus a capture step that measures the shadow's rendered
pixel bounding box, not just the border colours `measure-border.py` already
detects). With that scenario:

- Before the fix: the shadow's bounding box, measured against the window's
  `box=` geometry already in the manifest, is offset by `+shadows_size` on
  the low edge and `+2*shadows_size` on the high edge (i.e. it only grows on
  two sides).
- After the fix: the shadow's bounding box is offset by `-shadows_size` /
  `+shadows_size` symmetrically on all four sides relative to the window box.

Until that scenario exists, this is confirmed by source reading and the
worked algebra above, not by a captured frame.

## Risks

- The `intersection_box` clipping logic downstream of the box change was not
  re-derived here; a naive `.x -= delta` fix without touching the
  `intersection_box` subtraction could reintroduce a related offset in the
  clipped/visible portion of the shadow near output edges.
- Low risk to other subsystems: `shadow_box` is local to
  `client_draw_shadow`/its layer equivalent and does not feed layout, the
  scene graph tree shape, or IPC.
