# Design Note: Scriptable Window Decorations for mango-lua

**Status:** Seed document — to be expanded into a full spec by a stronger model.
**Date:** 2026-09-03
**Companion document:** `awesomewm-decoration-theft-manifest.md` (function-by-function API inventory, same directory).

---

## 1. Problem Statement

User wants window decorations that are fully scriptable from Lua, beyond what any
current config or the existing Lua API allows:

- Per-edge border control (e.g. border on top edge only, none elsewhere)
- Geometrically rich edges: standoff from the window (e.g. 3px gap), arbitrary
  thickness, angled corners, triangular notches, "handle"-style accents
- Scriptable animation of decorations (both following window animations and
  free-running custom animation)
- Per-view (per-tag) and per-window decoration policies, reactive to compositor
  events

### 1.1 What exists today (verified in source)

- Border = **one** `wlr_scene_rect` per client, created in `src/mango.c` (~line 4256),
  lowered to bottom of client scene tree, sized/positioned per animation frame in
  `src/animation/client.h` (~lines 402–446). Uniform `c->bw` on all four sides.
- Config knobs: `borderpx` (global, 0–200), `bordercolor`/`focuscolor`/`urgentcolor`,
  `border_radius`, `border_radius_location` (corner rounding, not edge visibility),
  `no_render_border` (per-tag on/off, `mango.c:951`), `isnoborder` (window rule),
  `no_border_when_single`, `toggle_render_border` dispatch.
- Lua API (`src/lua_plugin.h`, `lua_mango_api[]` ~line 1878): control-plane only.
  `set_config`/`get_config` whitelist includes `borderpx`, `border_radius`
  (~lines 894–942). Hooks: `on_client_map`, `on_client_unmap`, `on_client_destroy`,
  `on_focus_change`, `on_status_change`, `on_rule`, `on_config_reload`,
  `on_before_reload`, `on_tag_view` (~lines 672–680). `mango.timer` exists.
- **No rendering primitives are exposed to Lua. No vector/path primitive exists in
  the render stack** — wlroots scene graph + scenefx gives rects (with corner
  radius, blur, shadows) only.

### 1.2 The fundamental technical leap

Arbitrary geometry (notches, chamfers, handles) is not expressible as a scene rect.
The design therefore requires a second node type: **`wlr_scene_buffer`** backed by a
shm pixel buffer painted by Lua via Cairo. The WM's role reduces to: *where the
decoration lives relative to the window, and when it needs repainting.* This is the
AwesomeWM model (wibox + gears.shape), which is the proven prior art.

---

## 2. Design Overview — Two Tiers

### Tier 1: Structured edges (rect-based, no Cairo)

Four independent border rects per client instead of one. Per-edge parameters:
`enabled`, `thickness`, `standoff` (gap between window and border), `color`
(inheriting focus/urgent state logic). Plus existing per-corner radius.

- Covers: top-only border, single-edge handle with 3px standoff, angled *corners*
  (via existing `corner_location` mask), per-tag/per-window policies.
- Does NOT cover: notches, non-rectangular geometry, gradients. Those need Tier 2.
- C work: replace `c->border` with `c->border[4]` (or a small struct), rework the
  per-frame geometry math in `animation/client.h`, plumb config + Lua setters.
- **Decision point for spec:** whether layout geometry reclaims space from disabled
  edges (invasive — `c->bw` participates in layout/arrange/fullscreen math across
  `mango.c` and `src/layout/`) or whether disabled edges simply don't render while
  space is still reserved (safe, visual-only). Recommend visual-only for v1.
- **Note:** AwesomeWM has no per-edge border control at all — Tier 1 exceeds upstream.

### Tier 2: Canvas decorations (Cairo-painted buffers)

Lua-owned canvases attached to clients, displayed as `wlr_scene_buffer` nodes in the
client's scene tree. Full 2D drawing: paths, gradients, images, text (deferred).

- Covers: everything — notches, handles with arbitrary shape, per-pixel control.
- Model: decoration spec = geometry anchor (how it sits relative to window) +
  `paint(cr, w, h)` callback + optional `animate(progress)` callback.

---

## 3. Components That Must Come Together

### 3.1 C: Cairo canvas bridge

- Image-surface userdata exposed to Lua with a cairo-context method subset
  (~30 methods: path construction, fills, strokes, gradients, source patterns,
  save/restore, transform ops). Exact method list should be driven by what
  `gears/shape.lua` and `gears/color.lua` actually call (they use lgi-style Cairo —
  our binding must present a compatible-enough surface, or the Lua files get a thin
  adapter shim).
- `canvas:commit()` → uploads pixels to a wlroots shm/dmabuf buffer.

### 3.2 C: Decoration scene nodes

- `wlr_scene_buffer` node per decoration, parented into the client scene tree.
- Attachment/layout engine: decoration spec declares anchor (top/bottom/left/right/
  overlay) + extent (standoff/thickness); C computes the node's rect each frame from
  `c->animation.current` — decorations track window animations **for free** by
  construction (this is the key advantage over AwesomeWM, which has no animation
  system).
- Damage discipline: reposition without repaint when only geometry changed; repaint
  (re-invoke Lua `paint`) only on resize, state change (focus/urgent), or explicit
  `repaint()`. HiDPI/output-scale awareness required.
- API: `mango.deco.attach(client, spec)` → handle; `handle:repaint()`;
  `handle:detach()`; `handle:set_offset()`/`set_opacity()`.

### 3.3 Lua: vendored gears libraries (the "full theft")

Per the theft manifest, these AwesomeWM files are pure Lua over Cairo paths and can
be ported nearly as-is once 3.1 exists:

- `lib/gears/shape.lua` — all 23 shape generators (rounded_rect variants, chamfer,
  parallelogram, isosceles/right triangle, arrow, hexagon, octogon, cross, star, arc,
  pie, squircle, losange, solid_rectangle_shadow, ...) + `transform` chaining
- `lib/gears/matrix.lua` — 17 of 18 functions (transform dependency)
- `lib/gears/color.lua` — 9 steal / 2 adapt (pattern constructors need C gradient ctors)
- `lib/gears/surface.lua` — 4 steal / 4 adapt (PNG loading needs a C loader; stb_image
  suggested)
- `lib/gears/timer.lua` — adapt onto existing `mango.timer`

Proposed namespace: `mango.deco.shape.*`, `mango.deco.color.*`, `mango.deco.surface.*`.

### 3.4 Animation control (exceeds prior art)

- **Follow-geometry (default):** free via 3.2's per-frame layout from
  `animation.current`.
- **Scripted:** per-frame hook during client animations delivering
  `progress ∈ [0,1]` with the compositor's easing curve applied:
  `animate = function(deco, progress, eased) ... end`
- **Free-running:** existing `mango.timer` + `repaint()` (a pulsing handle, etc.).
- Spec must define: hook firing cost budget (Lua call per frame per decoration),
  batching, and whether eased value is computed in C (recommended) or Lua.

### 3.5 Input routing

- Hit-testing into the decoration scene subtree; clicks/hover dispatched to Lua:
  `on_click`, `on_enter`, `on_leave` on the decoration spec.
- Needed for titlebar-style buttons (close/maximize/minimize — the
  `awful.titlebar` equivalents in the manifest).
- Can be deferred past v1 of Tier 2 (decorations initially non-interactive), but the
  node ownership design must not preclude it.

### 3.6 Titlebar/bar layer (pure Lua, built on 3.1–3.5)

- `mango.deco.bar` — the titlebar replacement: a decoration with button widgets,
  text (deferred — needs Pango or a bitmap-font stopgap), layout (minimal subset of
  wibox containers: margin, background, flex/fixed row, align).
- Per manifest: 16 titlebar APIs enumerated, 13 ADAPT, 2 DEFER. Full wibox widget
  tree deliberately out of scope.

### 3.7 Policy/scripting layer (pure Lua, already possible)

- Per-view and per-window decoration policies using existing hooks:
  `on_tag_view`, `on_client_map`, `on_focus_change` + the new setters.
- Config integration: new keys in `set_config`/`get_config` whitelist; optional
  `tagrule`/`windowrule` keys (`border_edges=...`) alongside `no_render_border`.

---

## 4. API Shape Constraint (forward compatibility)

Tier 1's `set_border(client, spec)` table must be shaped so it degrades gracefully
into Tier 2: an edge spec that can later grow a `paint` function. I.e. Tier 2 is an
additive upgrade, not a redesign. Sketch:

```lua
-- Tier 1
mango.set_border(client, {
    top    = { thickness = 6, standoff = 3, color = 0xc66b25ff },
    bottom = { enabled = false },
    corner_radius = 4, corners = "top-left|top-right",
})

-- Tier 2 (later): same table, edges gain paint/animate
mango.deco.attach(client, {
    anchor = "top", extent = 9,
    paint   = function(cr, w, h) --[[ cairo path with notch ]] end,
    animate = function(deco, progress) deco:set_offset(0, -9 * (1 - progress)) end,
})
```

---

## 5. Port Order (fastest path to coverage)

1. C: Cairo canvas bridge (3.1)
2. C: deco scene node + attach/repaint/detach (3.2)
3. Lua: drop in `gears/shape.lua` + `gears/matrix.lua` → all 23 shapes at once (3.3)
4. Lua: port `gears/color.lua` + `surface.from_shape`
5. C: PNG loader (stb_image) → `mango.deco.surface.*`
6. C: input routing → Lua `on_click`/`on_enter`/`on_leave` (3.5)
7. Lua: `mango.deco.bar` titlebar (3.6)
8. Tier 1 per-edge border rects — **independent C workstream**, can land first or in
   parallel; answers the original top-only-border question on its own

---

## 6. Licensing

- AwesomeWM is **GPL-2.0-or-later** (verified from its LICENSE). Combines into
  mango-lua's GPL-3.0 via the "or later" clause.
- Obligations: retain copyright headers in ported files, add modification notices,
  add `LICENSE.awesome` attribution file matching the existing convention
  (`LICENSE.dwl`, `LICENSE.dwm`, `LICENSE.sway`, `LICENSE.tinywl`, `LICENSE.wlroots`).
- Cairo itself: LGPL-2.1 / MPL-1.1 dual — linking is fine.
- stb_image: public domain / MIT — fine.

---

## 7. Open Questions for the Spec Author

1. **Tier 1 layout semantics:** do disabled edges reclaim layout space (invasive,
   touches all `c->bw` sites) or is v1 visual-only? Recommend visual-only v1.
2. **Cairo binding strategy:** write a minimal custom binding (~30 methods) vs. an
   lgi-compatibility shim so vendored gears files run unmodified vs. patching the
   gears files to our binding. Tradeoff: binding size vs. vendored-file fidelity.
3. **Buffer transport:** wlroots shm pool vs. dmabuf. Shm is simpler and matches
   Cairo's CPU rasterization; dmabuf only if profiling demands it.
4. **Per-frame Lua animation cost:** hard budget needed (decorations × frames).
   Consider coalescing all decorations' `animate` into one Lua call per frame.
5. **Text:** defer Pango? A titlebar without text is still useful (buttons, shape
   accents); bitmap-font stopgap possible.
6. **Damage granularity:** repaint whole canvas vs. dirty-region tracking. Whole
   canvas is acceptable at decoration sizes; confirm with a perf note.
7. **Output scale:** decorations must repaint on scale change; spec must define the
   `paint` contract (logical vs. physical pixels passed to `w`/`h`).
8. **Z-order semantics:** decorations below/above the client surface; overlay
   decorations (e.g. a notch *over* the window content) vs. standoff decorations.
9. **Multi-monitor/per-output:** decoration buffers are per-client; moving across
   outputs with different scales triggers repaint — define the event.
10. **Reload safety:** `on_before_reload`/`on_config_reload` hooks exist; decoration
    handles must survive or be cleanly torn down across Lua state reload
    (`lua_load_init_script` creates a fresh state — handles are registry refs that
    will die; C side must own nodes and re-attach).
