# AwesomeWM → mango-lua Decoration Theft Manifest

**Date:** 2026-09-03
**Status:** Research / design document
**Scope:** Enumerate AwesomeWM's decoration / drawing / animation Lua API surface, function by
function, and map each entry onto the planned mango-lua two-tier decoration model
(Tier 1 = per-edge border rects; Tier 2 = Cairo canvas decorations on `wlr_scene_buffer`).

**Sources consulted (fetched live):**

- `https://awesomewm.org/apidoc/theme_related_libraries/gears.shape.html` (current `master` docs)
- `https://awesomewm.org/doc/api/libraries/gears.shape.html` (stable 4.3 docs, cross-check)
- `https://awesomewm.org/doc/api/libraries/gears.color.html`
- `https://awesomewm.org/apidoc/libraries/gears.surface.html`
- `https://awesomewm.org/apidoc/core_components/gears.timer.html`
- `https://awesomewm.org/doc/api/classes/gears.matrix.html`
- `https://awesomewm.org/apidoc/popups_and_bars/awful.titlebar.html`
- `https://awesomewm.org/doc/api/classes/wibox.html`
- `https://awesomewm.org/doc/api/classes/wibox.container.margin.html`
- `https://awesomewm.org/apidoc/core_components/client.html` (client `shape`, `border_*`, `request::border`, `request::titlebars`)
- `https://raw.githubusercontent.com/awesomeWM/awesome/master/LICENSE` (license verification)

**mango-lua ground truth used:**

- `src/lua_plugin.h` — `lua_mango_api[]` (line 1878), hooks (`on_client_map` … `on_tag_view`,
  lines 672–680), `mango.timer` / `mango.timer_cancel` (lines 804–816), `mango.set_config` /
  `mango.get_config` (lines 894–942).
- `src/mango.c` — `Client` border is a single `wlr_scene_rect` (`c->border`, created ~line 4256)
  plus one `wlr_scene_shadow` (`c->shadow`).
- `src/animation/client.h` — per-frame border rect size/position from `c->animation.current`
  geometry (lines 402–446), `clipped_region` with per-corner radius.

**Verdict legend:**

- **STEAL** — port the AwesomeWM Lua source file nearly as-is (pure Lua on top of Cairo).
- **ADAPT** — port the semantics/API shape, but needs new C bindings in mango-lua and/or
  nontrivial rework.
- **SKIP** — X11-specific or redundant with what mango already does better; do not port.
- **DEFER** — worth having eventually, but explicitly out of the fast-path plan.

---

## 1. Source inventory

### 1.1 `gears.shape` — `lib/gears/shape.lua` (pure Lua; only dependency is `gears.matrix`)

All functions take a Cairo context `cr` first, then `width, height`, then shape-specific
parameters, and **only append to the current path** — the caller decides between
`cr:fill()`, `cr:stroke()`, `cr:clip()`, `cr:mask()`. This is exactly the model our Tier 2
canvas context will expose.

| AwesomeWM API | Signature | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `gears.shape.rectangle` | `(cr, width, height)` | Simple rectangle path. | STEAL | `mango.deco.shape.rectangle` |
| `gears.shape.rounded_rect` | `(cr, width, height, radius)` | Rounded rect; radius clamped to half-side. | STEAL | `mango.deco.shape.rounded_rect` |
| `gears.shape.rounded_bar` | `(cr, width, height)` | Rect terminated by two 180° arcs (pill). | STEAL | `mango.deco.shape.rounded_bar` |
| `gears.shape.partially_rounded_rect` | `(cr, width, height, tl, tr, br, bl, rad)` | Rounded rect with per-corner on/off flags. | STEAL | `mango.deco.shape.partially_rounded_rect` — also the reference model for Tier 1 per-corner radius |
| `gears.shape.squircle` | `(cr, width, height, rate, delta)` | Squircle (superellipse-ish); `rate>1` = squareness, `delta>0.01` = smoothness. | STEAL | `mango.deco.shape.squircle` |
| `gears.shape.partial_squircle` | `(cr, width, height, tl, tr, br, bl, rate, delta)` | Squircle with selective rounded corners. | STEAL | `mango.deco.shape.partial_squircle` |
| `gears.shape.circle` | `(cr, width, height [, radius=min(w,h)/2])` | Circle shape. | STEAL | `mango.deco.shape.circle` |
| `gears.shape.arc` | `(cr, width, height [, thickness [, start_angle=0 [, end_angle=pi/2 [, start_rounded=false [, end_rounded=false]]]]])` | Rounded arc segment, centered in area. | STEAL | `mango.deco.shape.arc` |
| `gears.shape.pie` | `(cr, width, height [, start_angle=0 [, end_angle=pi/2 [, radius=min(w,h)/2]]])` | Pie slice, centered. | STEAL | `mango.deco.shape.pie` |
| `gears.shape.radial_progress` | `(cr, w, h, percent, hide_left)` | Partial rounded bar by percent; not closed (stroke-only). | STEAL | `mango.deco.shape.radial_progress` |
| `gears.shape.octogon` | `(cr, width, height, corner_radius)` | Chamfered-corner rect (sharp corners cut at 45°). | STEAL | `mango.deco.shape.octogon` |
| `gears.shape.hexagon` | `(cr, width, height)` | Squeezed hexagon filling the rect. | STEAL | `mango.deco.shape.hexagon` |
| `gears.shape.cross` | `(cr, width, height [, thickness=width/3])` | Plus-sign (`+`) shape. | STEAL | `mango.deco.shape.cross` |
| `gears.shape.star` | `(cr, width, height [, n=5])` | n-pointed star (default pentagram), sized to `min(w,h)`. | STEAL | `mango.deco.shape.star` |
| `gears.shape.losange` | `(cr, width, height)` | Diamond/rhombus. | STEAL | `mango.deco.shape.losange` |
| `gears.shape.parallelogram` | `(cr, width, height [, base_width=width/3])` | Diagonal parallelogram, bottom-left at x=0, top-right at x=width. | STEAL | `mango.deco.shape.parallelogram` |
| `gears.shape.isosceles_triangle` | `(cr, width, height)` | Isosceles triangle. | STEAL | `mango.deco.shape.isosceles_triangle` |
| `gears.shape.arrow` | `(cr, width, height [, head_width [, shaft_width=width/2 [, shaft_length=height/2]]])` | Simple arrow with configurable head/shaft. | STEAL | `mango.deco.shape.arrow` |
| `gears.shape.rectangular_tag` | `(cr, width, height [, arrow_length=height/2])` | Rect terminated by an arrow tip (tag-style). | STEAL | `mango.deco.shape.rectangular_tag` |
| `gears.shape.infobubble` | `(cr, width, height [, corner_radius=5 [, arrow_size=10 [, arrow_position=width/2 - arrow_size/2]]])` | Rounded rect with a triangle on top (speech bubble). | STEAL | `mango.deco.shape.infobubble` |
| `gears.shape.powerline` | `(cr, width, height [, arrow_depth=height/2])` | vim-powerline double-arrow separator. | STEAL | `mango.deco.shape.powerline` |
| `gears.shape.solid_rectangle_shadow` | `(cr, width, height [, x_offset=5 [, y_offset=5]])` | Two overlapping rects to fake TWM/MS-DOS shadows. | STEAL (but note: scenefx `wlr_scene_shadow` already gives real shadows — shape is still useful on canvas) | `mango.deco.shape.solid_rectangle_shadow` |
| `gears.shape.transform` | `(shape_fn) -> transformation handle` | Wraps a shape fn in a `gears.matrix` chain: `:translate(x,y) : scale(sx,sy) : rotate(a) : rotate_at(x,y,a)`; the handle is itself a shape function. | STEAL | `mango.deco.shape.transform` (requires porting `gears.matrix`) |

**Total: 23 functions — 23 STEAL.**

Implementation note: `shape.lua` itself touches Cairo only through the `cr` argument
(`cr:move_to/line_to/curve_to/arc/rectangle/close_path`); its only `require()` is
`gears.matrix`. Once our canvas exposes those context methods, the file drops in verbatim
modulo the `require` path.

### 1.2 `gears.matrix` — `lib/gears/matrix.lua` (pure Lua 2D affine math; needed by `shape.transform`)

| AwesomeWM API | Signature | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `gears.matrix.identity` | constant | Identity matrix singleton. | STEAL | `mango.deco.shape.matrix.identity` (internal) |
| `gears.matrix:create` | `(xx, yx, xy, yy, x0, y0)` | Raw matrix constructor. | STEAL | internal |
| `gears.matrix:create_translate` | `(x, y)` | Translation matrix. | STEAL | internal |
| `gears.matrix:create_scale` | `(sx, sy)` | Scaling matrix. | STEAL | internal |
| `gears.matrix:create_rotate` | `(angle)` | Rotation matrix (radians). | STEAL | internal |
| `gears.matrix:create_rotate_at` | `(x, y, angle)` | Rotation about a custom pivot. | STEAL | internal |
| `gears.matrix:translate` | `(x, y)` | Post-multiply translation. | STEAL | internal |
| `gears.matrix:scale` | `(sx, sy)` | Post-multiply scale. | STEAL | internal |
| `gears.matrix:rotate` | `(angle)` | Post-multiply rotation. | STEAL | internal |
| `gears.matrix:rotate_at` | `(x, y, angle)` | Post-multiply pivot rotation. | STEAL | internal |
| `gears.matrix:invert` | `()` | Inverse matrix. | STEAL | internal |
| `gears.matrix:multiply` | `(other)` | Matrix product (also `a * b` metamethod). | STEAL | internal |
| `gears.matrix:equals` | `(other)` | Equality (also `==` metamethod). | STEAL | internal |
| `gears.matrix:tostring` | `()` | Debug string. | STEAL | internal |
| `gears.matrix:transform_distance` | `(x, y)` | Transform a vector (ignores translation). | STEAL | internal |
| `gears.matrix:transform_point` | `(x, y)` | Transform a point. | STEAL | internal |
| `gears.matrix:transform_rectangle` | `(x, y, w, h)` | Bounding rect of a transformed rect. | STEAL | internal |
| `gears.matrix:to_cairo_matrix` / `:from_cairo_matrix` | `(mat?)` | lgi `cairo.Matrix` interop. | ADAPT | map to our canvas bridge's matrix userdata (or keep pure-Lua and apply via `cr:transform(xx,yx,xy,yy,x0,y0)`) |

**Total: 18 entries — 17 STEAL, 1 ADAPT.** (Not exposed as public API; internal
dependency of `mango.deco.shape.transform`.)

### 1.3 `gears.color` — `lib/gears/color.lua` (pure Lua; deps: lgi Cairo patterns, `gears.string`/`gears.table` small helpers)

| AwesomeWM API | Signature | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `gears.color(col)` (module call) | `(col: string|table|pattern) -> cairo pattern` | Dispatcher: hex/name → solid, `"linear:..."`/`"radial:..."` strings or `{type=...}` tables → gradients, path → PNG pattern. **Cached** — returned patterns must not be mutated. | STEAL | `mango.deco.color.pattern` |
| `gears.color.parse_color` | `(col) -> r, g, b, a` (table of 4, each in `[0,1]`, or nil) | Parses `#rgb`, `#rrggbb`, `#rrggbbaa` (up to 4 hex chars per channel) and X11 color names (`red`, …). | STEAL | `mango.deco.color.parse` |
| `gears.color.create_solid_pattern` | `(col)` | Solid Cairo pattern from anything `parse_color` accepts. | STEAL | `mango.deco.color.solid` |
| `gears.color.create_linear_pattern` | `(arg)` — string `"x0,y0:x1,y1:<stops>"` or `{type="linear", from={x0,y0}, to={x1,y1}, stops={{off,color},…}}` | Linear gradient pattern. | STEAL | `mango.deco.color.linear` |
| `gears.color.create_radial_pattern` | `(arg)` — string `"x0,y0,r0:x1,y1,r1:<stops>"` or table form | Radial gradient pattern. | STEAL | `mango.deco.color.radial` |
| `gears.color.create_png_pattern` | `(file)` | `cairo_pattern_create_for_surface` over a loaded PNG. | ADAPT | `mango.deco.color.png_pattern` — needs the C image loader |
| `gears.color.create_pattern` | `(col)` | Public cached dispatcher (same as module call). | STEAL | `mango.deco.color.pattern` |
| `gears.color.create_pattern_uncached` | `(col)` | Same, no cache; caller may mutate (e.g. `:set_matrix()`). | STEAL | `mango.deco.color.pattern_uncached` |
| `gears.color.create_opaque_pattern` | `(col) -> pattern|nil` | Returns pattern only if provably opaque (perf optimization for OVER compositing). | SKIP | — (our renderer composites everything anyway) |
| `gears.color.recolor_image` | `(image, new_color)` | Fill non-transparent pixels of an image surface with a color (icon tinting). | ADAPT | `mango.deco.surface.tint` — needs C pixel loop or Cairo OPERATOR_IN via bridge |
| `gears.color.ensure_pango_color` | `(check_color, fallback="black") -> string` | Validate a color string for Pango markup. | SKIP (no Pango in fast path) | — |
| `gears.color.types` | table `{solid, png, linear, radial}` | Extensible dispatcher registry. | STEAL | internal to `mango.deco.color` |
| `gears.color.transparent` | field | Canonical `"#00000000"`. | STEAL | `mango.deco.color.transparent` |

**Total: 13 entries — 9 STEAL, 2 ADAPT, 2 SKIP.**

### 1.4 `gears.surface` — `lib/gears/surface.lua` (thin Lua over lgi Cairo surfaces + `gears.cache`)

| AwesomeWM API | Signature | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `gears.surface(surface)` (module call) | `(surface) -> cairo surface` | Cached coercion: PNG path, SVG path/content (librsvg), existing surface → lgi cairo surface. | ADAPT | `mango.deco.surface.load` (PNG via new C loader; SVG deferred) |
| `gears.surface.load_uncached` | `(surface) -> surface|nil` | Same, no cache. | ADAPT | `mango.deco.surface.load_uncached` |
| `gears.surface.load_silently` | `(surface, default) -> surface, err` | Cached, errors returned not logged. | ADAPT | fold into `load` returning `nil, err` |
| `gears.surface.load_uncached_silently` | `(surface, default) -> surface, err` | Uncached, errors returned. | ADAPT | fold into `load_uncached` |
| `gears.surface.get_size` | `(surf) -> w, h` | Surface dimensions. | STEAL | `mango.deco.surface.get_size` |
| `gears.surface.duplicate_surface` | `(s) -> copy` | Deep copy (cached loads must not be mutated). | STEAL (via bridge `copy_surface`) | `mango.deco.surface.duplicate` |
| `gears.surface.load_from_shape` | `(width, height, shape, shape_color="#000000", bg_color="#00000000") -> cairo.surface` | **Key function:** render any `gears.shape` fn into a standalone image surface. | STEAL (on canvas bridge) | `mango.deco.surface.from_shape` |
| `gears.surface.apply_shape_bounding` | `(drawable_or_client, shape, ...)` | Rasterizes shape and sets the X11 shape mask of a client/wibox. | SKIP | — (Wayland has no server-side window shape masks; see §1.7) |
| `gears.surface.crop_surface` | `{left=0, right=0, top=0, bottom=0, ratio=nil, surface=}` | Edge crop / center-ratio crop of a surface. | STEAL (on bridge) | `mango.deco.surface.crop` |
| `gears.surface.widget_to_svg` | `(widget, path, w, h)` | Render widget tree to SVG. **Deprecated.** | SKIP | — |
| `gears.surface.widget_to_surface` | `(widget, w, h [, format=ARGB32])` | Render widget tree to surface. **Deprecated.** | SKIP | — |

**Total: 11 entries — 4 STEAL, 4 ADAPT, 3 SKIP.**

### 1.5 `gears.timer` — `lib/gears/timer.lua` (pure Lua class over the C `timer` object / GLib main loop)

mango-lua already has `mango.timer(seconds, fn[, repeat]) -> id` and
`mango.timer_cancel(id)` (`lua_plugin.h` lines 804–816), driven by the wlroots event loop.
Awesome's value-add on top is the object API (start/stop/again, signals, delayed_call).

| AwesomeWM API | Signature | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `gears.timer{args}` | `{timeout, autostart=false, call_now=false, callback=nil, single_shot=false}` | Constructor; callback connects to `timeout` signal. | ADAPT | pure-Lua wrapper `mango.deco.timer` (shipped util module) over `mango.timer` |
| `gears.timer.start_new` | `(timeout, callback) -> timer` | Repeating timer; stops when callback returns `false` or errors. | ADAPT | same wrapper (`mango.timer(s, fn, true)` nearly covers it) |
| `gears.timer.weak_start_new` | `(timeout, callback) -> timer` | `start_new` that also stops if the callback got GC'd. | SKIP | — (Lua-ref lifetime is explicit in mango API) |
| `gears.timer.delayed_call` | `(callback, ...)` | Defer to end of current main-loop iteration. | ADAPT | `mango.timer(0, fn)` or a small C `wl_event_loop_add_idle` binding — **worth adding**, avoids re-entrancy from hooks |
| `gears.timer.run_delayed_calls_now` | `()` | Flush pending delayed calls early. | SKIP | — |
| `timer:start()` | method | Start countdown. | ADAPT | wrapper |
| `timer:stop()` | method | Stop. | ADAPT | `mango.timer_cancel` |
| `timer:again()` | method | Stop + start (retriggerable debounce). | ADAPT | wrapper |
| `timer.started` | property (bool, read-only) | Is running. | ADAPT | wrapper state |
| `timer.timeout` | property (number, seconds) | Interval. | ADAPT | wrapper state |
| signals `start` / `stop` / `timeout` | `:connect_signal(name, fn)` | Lifecycle signals. | ADAPT (optional) | simple callback fields in wrapper; full signal machinery unnecessary |

**Total: 11 entries — 0 STEAL, 9 ADAPT (all satisfiable by ~60 lines of pure Lua over `mango.timer`), 2 SKIP.**

**`awful.animation` — does not exist.** AwesomeWM mainline has no animation module at all;
animations are hand-rolled over `gears.timer` in user configs, or via the external
[rubato](https://github.com/andOrlando/rubato) library. This is a place where mango-lua
**already exceeds AwesomeWM**: `src/animation/` has a real per-frame animation system with
easing, and Tier 2's plan (per-frame canvas repaint hooks fed with `progress` + easing) is
strictly beyond anything upstream awesome ships.

### 1.6 `awful.titlebar` — `lib/awful/titlebar.lua` (+ `lib/awful/titlebar/widget.lua`)

The model: `awful.titlebar(c, args)` creates a **wibox** (real X window) sized to the client,
positioned on one edge, marked as owned by `c`; layout is deferred to a `property::geometry`
callback that repositions all four side-bars whenever the client moves/resizes. Up to four
bars per client (one per side); re-calling the constructor for the same `(c, position)`
replaces the old one.

| AwesomeWM API | Signature | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `awful.titlebar` | `(c, args)` — args: `{size=font.height*1.5, position="top"|"left"|"right"|"bottom", bg_normal, bg_focus, bg_urgent, bgimage_normal, bgimage_focus, fg_normal, fg_focus, fg_urgent, font}` | Create/replace a per-client edge bar; returns `wibox.drawable`. | ADAPT | `mango.deco.bar(client, spec)` — spec: `{position, size, standoff, bg, paint=fn(cr,w,h,state)}` backed by a Tier 2 canvas, no X window needed |
| `awful.titlebar:setup{...}` | declarative widget hierarchy | Fills the bar with the widget tree (icon | title | buttons). | DEFER | minimal pure-Lua flex/margin layout inside `mango.deco.bar` (see §1.7, §3) |
| `awful.titlebar.widget.titlewidget` | `(c)` | Textbox bound to `c.name`. | ADAPT | text needs Pango → DEFER; initially allow `title` string in bar spec, painted only if a text binding lands |
| `awful.titlebar.widget.iconwidget` | `(c)` | Imagebox bound to `c.icon`. | ADAPT | `mango.deco.surface` image region (icon source = app-id → XDG icon lookup, C or Lua helper) |
| `awful.titlebar.widget.button` | `(c, name, selector, action)` | Generic image button; theme key `titlebar_[name]_button_[normal/focus]_[state]`; caller redraws via `:update()`. | ADAPT | `mango.deco.bar` button region spec: `{rect or x/w, paint=fn(cr,w,h,state), on_click=fn(btn), selector=fn(client)->state}` |
| `awful.titlebar.widget.closebutton` | `(c)` | Close button (kills client). | ADAPT | preset region calling `mango.close(client)` |
| `awful.titlebar.widget.minimizebutton` | `(c)` | Minimize button. | ADAPT | preset → mango dispatch (mango has minimize-equivalent dispatchers; map to `mango.dispatch`) |
| `awful.titlebar.widget.maximizedbutton` | `(c)` | Maximize toggle. | ADAPT | preset → `mango.set_fullscreen`/maximize dispatch |
| `awful.titlebar.widget.floatingbutton` | `(c)` | Floating toggle. | ADAPT | preset → `mango.set_floating` |
| `awful.titlebar.widget.ontopbutton` | `(c)` | Keep-above toggle. | ADAPT | preset → mango dispatch (ontop/zoom equivalent) |
| `awful.titlebar.widget.stickybutton` | `(c)` | Show-on-all-tags toggle. | ADAPT | preset → `mango.set_tags(client, all-tags)` |
| `awful.titlebar.show` | `(c [, position="top"])` | Show (create if needed). | ADAPT | `mango.deco.bar_show(client[, position])` |
| `awful.titlebar.hide` | `(c [, position="top"])` | Hide. | ADAPT | `mango.deco.bar_hide(client[, position])` |
| `awful.titlebar.toggle` | `(c [, position="top"])` | Toggle visibility. | ADAPT | `mango.deco.bar_toggle(client[, position])` |
| `awful.titlebar.enable_tooltip` | property (bool) | Button tooltips. | DEFER | — (tooltips are their own canvas popup later) |
| `awful.titlebar.fallback_name` | property (string) | Title if client has no name. | STEAL (trivial) | field in bar spec |

Supporting machinery referenced by the module: client signal `request::titlebars` and rule
property `titlebars_enabled` (per-client default), `requests_no_titlebar` (MOTIF hints —
Wayland equivalent is xdg-decoration `TILED`/server-side negotiation), and ~100
`beautiful.titlebar_*` theme variables (a 4D matrix of normal/focus × active/inactive ×
hover/press per button) — **we deliberately replace this theme matrix with per-state paint
callbacks in the bar spec; one Lua closure beats 100 theme keys.**

**Total: 16 entries — 1 STEAL, 13 ADAPT, 2 DEFER.**

### 1.7 The wibox drawing model — essential subset only

Awesome's full widget system (`wibox.layout.*`, `wibox.container.*`, `wibox.widget.*`,
`wibox.hierarchy`, the declarative `:setup{}` system) is ~30 modules. We steal the *ideas*,
not the tree.

| AwesomeWM API | Signature (essentials) | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `wibox{args}` | `{x,y,width,height,visible,ontop,bg,fg,bgimage,shape,…}` | Real X window hosting a widget tree; draws itself to a pixmap with Cairo each damage cycle. | SKIP | not needed — Tier 2 canvas *is* the drawable, parented into the client's scene subtree |
| `wibox.shape` / `shape_bounding` / `shape_clip` / `shape_input` | properties | XShape masks on the wibox window. | SKIP | no Wayland equivalent; alpha in the canvas buffer plays this role |
| `wibox.container.margin` | `(widget [, left, right, top, bottom, color, draw_empty])` + `margins`/`color` props | Uniform/per-side padding, optionally painted (that's how "colored borders" around widgets are made). | ADAPT | pure-Lua layout helper `mango.deco.layout.margin(child, l, r, t, b)` operating on rect tables |
| `wibox.container.background` | `bg`, `fg`, `bgimage`, `shape`, `clip_shape`, `shape_border_width`, `shape_border_color` props | Paints bg color/pattern clipped to a `gears.shape` behind a child. | ADAPT | canvas paint fn does this directly (`shape` + `clip` + `set_source` + `fill`) |
| `wibox.layout.fixed.horizontal/vertical` | `()` ctor; `:add/:insert/:remove`, `spacing`, `spacing_widget` | Sequential box packing. | DEFER | `mango.deco.layout.fixed(dir, children, spacing)` — ~80 lines of Lua when needed |
| `wibox.layout.flex.horizontal/vertical` | `()` ctor; same child API + `expand`, `max_widget_size` | Space-sharing box packing (titlebar uses this: buttons right, title flexible). | DEFER | `mango.deco.layout.flex(dir, children)` — needed for a real titlebar; port when bar ships |
| `wibox.layout.align.horizontal/vertical` | `set_left/middle/right` (or first/second/third) | Three-slot layout. | DEFER | — |
| `wibox.widget.imagebox` | `image`, `resize`, `clip_shape` props | Draws a surface. | ADAPT | `mango.deco.canvas:draw_surface(surf, x, y[, w, h])` covers it |
| `wibox.widget.textbox` | `text`/`markup`, `font`, `align`, `ellipsize` | Pango text. | DEFER | needs a Pango binding; out of fast path |
| `awful.widget.button` | `{image=…}` ctor | Imagebox + `awful.button` bindings + press/release image swap. | ADAPT | covered by `mango.deco.bar` button regions (§1.6) |
| widget signals `button::press`, `button::release`, `mouse::enter`, `mouse::leave` | `:connect_signal` | Per-widget input routing via `find_widgets` hit-test. | ADAPT | new C: input routing into deco subtree → hit-test canvas regions → Lua `on_click`/`on_enter`/`on_leave` |
| Cairo drawing via lgi (`cr:move_to`, `:line_to`, `:curve_to`, `:arc`, `:rectangle`, `:set_source_rgba`, `:set_source` (pattern/surface), `:fill`, `:stroke`, `:clip`, `:paint`, `:save/:restore`, `:translate/:scale/:rotate`, `:set_line_width`, `:set_operator`, `push_group/pop_group`) | — | The actual drawing vocabulary every module above uses. | ADAPT | **the core C binding**: `mango.deco.canvas` context methods (§2) |

### 1.8 Client shape / border integration (what AwesomeWM does to the window itself)

| AwesomeWM API | Signature | Semantics | Verdict | mango-lua counterpart |
|---|---|---|---|---|
| `client.shape` | property: `gears.shape` function | Rasterized via `apply_shape_bounding` and applied as the client's XShape **bounding+clip+input** masks; re-applied on every resize. E.g. `c.shape = gears.shape.rounded_rect`. | ADAPT (concept) | Wayland has no server-side window mask. Visual equivalent: scenefx corner radius on client content (already in mango via `border_radius` + `clipped_region`), plus a canvas overlay under/over the client for arbitrary outlines. Arbitrary per-pixel clipping of client content would need a shader — out of scope. |
| `client.shape_bounding` / `shape_clip` / `shape_input` | properties (cairo surface) | The raw mask surfaces. | SKIP | — |
| `client.border_width` / `client.border_color` | properties | **Uniform** 4-edge X11 border; color accepts gradients/patterns. | exists | mango: `c->bw` + single `wlr_scene_rect c->border` (focus/urgent colors). **Tier 1 exceeds this** with per-edge rects. |
| `request::border` signal | — | Fired whenever the border might need an update. | exists | mango hooks `on_client_map` / `on_focus_change` cover the triggers; a `on_client_resize` hook may be worth adding for deco repaint |
| `request::titlebars` / `titlebars_enabled` rule / `requests_no_titlebar` | signal + rule + MOTIF hint | Declarative per-client titlebar policy. | ADAPT | `mango.on("on_rule", …)` + a per-client `deco` policy table; Wayland equivalent of the MOTIF hint is xdg-decoration server-side mode |

**Per-edge border control in AwesomeWM: does not exist.** Borders are one uniform width +
one color (pattern allowed). Per-side variation is only achievable by bolting a titlebar
wibox onto each edge. mango-lua Tier 1 (per-edge thickness/standoff/enable/color + per-corner
radius) is therefore **new capability, not a port** — and Awesome's titlebar-per-side hack is
the evidence that users want it.

---

## 2. Proposed mango-lua API surface

Namespace: `mango.deco` (subtable registered alongside `mango.ui` in `lua_register_mango_api`,
`src/lua_plugin.h`). Client-facing handles reuse the existing client table/pointer scheme used
by `mango.get_clients()`.

### 2.1 `mango.deco.shape.*` — pure Lua port of `lib/gears/shape.lua` (+ `gears/matrix.lua` internally)

All 23 functions from §1.1, identical signatures, with `cr` = a mango canvas context.
Maps from: `gears.shape.*`. **Implementation: pure-Lua port** (drop in the two GPL files,
adjust `require` paths). No C needed beyond the canvas context methods it calls
(`move_to/line_to/curve_to/arc/rectangle/close_path`).

### 2.2 `mango.deco.color.*` — pure Lua port of `lib/gears/color.lua`

| Proposed | Maps from | Implementation |
|---|---|---|
| `mango.deco.color.parse(col) -> {r,g,b,a}` | `gears.color.parse_color` | pure Lua |
| `mango.deco.color.pattern(col)` / `.pattern_uncached(col)` | module call / `create_pattern` / `create_pattern_uncached` | pure Lua dispatcher; gradient arms need C pattern constructors |
| `mango.deco.color.solid(col)` | `create_solid_pattern` | C binding (cairo solid pattern userdata) |
| `mango.deco.color.linear{from=, to=, stops=}` / `.radial{...}` | `create_linear/radial_pattern` (table form; keep string form for compat) | C binding |
| `mango.deco.color.png_pattern(file)` | `create_png_pattern` | C binding (image loader) |
| `mango.deco.color.transparent` | `gears.color.transparent` | constant |

### 2.3 `mango.deco.surface.*` — adapted `lib/gears/surface.lua`

| Proposed | Maps from | Implementation |
|---|---|---|
| `mango.deco.surface.load(path_or_surf)` / `.load_uncached(...)` | `gears.surface()` / `load_uncached` | C: PNG decode (stb_image header or pixman) → image surface userdata; SVG deferred (librsvg) |
| `.get_size(surf)` | `get_size` | C (trivial) |
| `.duplicate(surf)` | `duplicate_surface` | C via cairo bridge |
| `.from_shape(w, h, shape_fn, shape_color, bg_color)` | `load_from_shape` | pure Lua on canvas bridge |
| `.crop{left,right,top,bottom,ratio,surface}` | `crop_surface` | pure Lua on bridge |
| `.tint(surf, color)` | `gears.color.recolor_image` | C or bridge (`OPERATOR_IN` fill) |

### 2.4 `mango.deco.canvas` — the new C binding (the heart of Tier 2)

`local cv = mango.deco.canvas.new(width, height)` → userdata wrapping a Cairo image surface
backed by a `wl_shm` ARGB8888 pool buffer. Methods (Cairo subset, named after lgi since the
ported `gears.*` files expect that vocabulary):

`set_source_color(col)`, `set_source_pattern(pat)`, `set_source_surface(surf, x, y)`,
`move_to/line_to/curve_to/rel_move_to/rel_line_to`, `arc/arc_negative`, `rectangle`,
`close_path`, `new_path`, `fill/fill_preserve`, `stroke/stroke_preserve`, `clip/clip_preserve/reset_clip`,
`paint/paint_with_alpha`, `mask`, `save/restore`, `translate/scale/rotate/transform`,
`set_line_width`, `set_line_cap`, `set_line_join`, `set_dash`, `set_operator`,
`push_group/pop_group`, `copy_path` (optional), `set_antialias`.

Buffer lifecycle: `cv:commit()` hands the buffer to the compositor which uploads it to the
canvas's `wlr_scene_buffer` node (damage = full buffer is fine initially; track dirty region
later). This is the only part of the whole plan with no AwesomeWM analogue — awesome's
`drawable` C object plays this role against X pixmaps.

### 2.5 `mango.deco.attach(client, spec)` / Tier-1 borders / bars

| Proposed | Maps from | Notes |
|---|---|---|
| `mango.deco.attach(client, spec) -> handle` | `awful.titlebar(c, args)` + `wibox` anchoring | spec: `{position="top"|"bottom"|"left"|"right"|"overlay", size, standoff=0, z="below"|"above", paint=fn(cr, w, h, state), state=fn(client)->table (optional), on_click=fn(region_id_or_nil, button, x, y), on_enter/on_leave, animate=fn(progress)->needs_repaint }`. Creates a `wlr_scene_buffer` parented into the client's scene tree; repositioned from the same per-frame path that currently sizes `c->border` (`src/animation/client.h` ~402-446), so decorations track animations for free. |
| `mango.deco.repaint(handle)` | widget `:emit_signal("widget::redraw_needed")` | Explicit repaint. Automatic repaint on resize/state-change. |
| `mango.deco.detach(handle)` | replacing a titlebar / `wibox.visible=false` + destroy | |
| `mango.deco.border(client, spec)` | — (**exceeds awesome**) | Tier 1: `{edges={top={thickness,standoff,enable,color}, bottom=…, left=…, right=…}, corners={tl,tr,br,bl}}` → up to 4 `wlr_scene_rect` + per-corner radius, all per-client overridable, animated by the existing system. |
| `mango.deco.bar(client, spec)` | `awful.titlebar` + `widget.*` | Convenience wrapper over `attach`: preset button regions (`close/maximize/minimize/ontop/sticky/floating` → `mango.dispatch`/`mango.set_floating`/…), pure-Lua margin+flex mini-layout, per-state paint via a single closure (replaces the 100-variable `beautiful.titlebar_*` matrix). |
| `mango.deco.bar_show/bar_hide/bar_toggle(client[, position])` | `awful.titlebar.show/hide/toggle` | |

### 2.6 Timers

Reuse `mango.timer` / `mango.timer_cancel`. Ship a pure-Lua
`require("mango.util.timer")` wrapper mimicking `gears.timer{timeout, autostart, call_now,
callback, single_shot}` with `:start/:stop/:again` (~60 lines, maps to §1.5). Add one small C
`mango.idle(fn)` (wl_event_loop idle) covering `gears.timer.delayed_call`.

---

## 3. Coverage checklist / port order

**Fastest path to full coverage, in order:**

1. **C: Cairo canvas bridge** (`src/lua_deco_canvas.h`, registered from `lua_plugin.h`):
   image-surface userdata + the §2.4 context method subset + `canvas:commit()`.
   *Gate: Lua can rasterize a rounded rect to a PNG via `cairo_surface_write_to_png`.*
2. **C: deco scene node + attachment**: `wlr_scene_buffer` creation, parenting into the
   client scene tree, anchor math next to the existing border-resize code in
   `src/animation/client.h`; destroy on client unmap; `mango.deco.attach/repaint/detach`.
   *Gate: a solid-color canvas tracks a client through move/resize/open/close animations.*
3. **Lua: drop in `lib/gears/shape.lua` + `lib/gears/matrix.lua`** (pure Lua, zero C deps
   beyond the context methods from step 1) as `lua/deco/shape.lua`, `lua/deco/matrix.lua`.
   All 23 shape functions + `transform` chaining come online at once.
   *Gate: paint every shape from §1.1 into a canvas on a client.*
4. **Lua: port `lib/gears/color.lua`** with tiny shims for `gears.string`/`gears.table`
   (or inline the 3 helpers used). Gradient arms need C pattern constructors added in step 1.
   *Gate: gradient + alpha colors on canvas; `mango.deco.surface.from_shape` works (pure Lua
   port of `load_from_shape`).*
5. **C: image loader** (stb_image, single header, MIT) → `mango.deco.surface.load/duplicate/
   get_size/crop/tint` (§2.3, adapted `lib/gears/surface.lua`).
6. **C: input routing** — hit-test the deco subtree before forwarding pointer events to the
   client; expose region rects from the bar layout; dispatch `on_click/on_enter/on_leave`.
   *Gate: a close button drawn on a canvas kills the client.*
7. **Lua: `mango.deco.bar`** + mini margin/flex layout + preset buttons (§2.5) — pure Lua on
   steps 3–6. This is the `awful.titlebar` replacement.
8. **Tier 1 per-edge borders** (independent C work, no Lua dep): split `c->border` into 4
   rects in `mapnotify`/`src/animation/client.h`, per-edge config in `config.h` +
   `mango.set_config`, per-client overrides via `mango.deco.border`.

**Deliberately deferred:** the full wibox widget/layout tree (`wibox.hierarchy`,
declarative `:setup{}`, `align`/`stack`/`ratio` layouts), textbox/Pango text rendering,
SVG via librsvg, tooltips, `widget_to_svg`/`widget_to_surface` (deprecated upstream anyway),
`create_opaque_pattern`, `ensure_pango_color`, all XShape machinery.

---

## 4. Licensing note

- **mango-lua**: `LICENSE` in the repo root is the full **GPL v3** text, with the standard
  "either version 3 of the License, or (at your option) any later version" grant
  (© 2025 DreamMaoMao). Ancillary licenses: `LICENSE.dwl` (dwl, GPL-family), `LICENSE.dwm`,
  `LICENSE.sway`, `LICENSE.tinywl`, `LICENSE.wlroots` (MIT/X11 family).
- **AwesomeWM**: `LICENSE` in `awesomeWM/awesome` is **GPL v2** with the
  "either version 2 of the License, or (at your option) any later version" grant — i.e.
  **GPL-2.0-or-later**, not GPL-3.0+ as sometimes assumed.
- **Compatibility**: GPL-2.0+ code may be combined into a GPL-3.0+ project; the combined work
  is distributed under GPL v3. This is satisfied automatically since mango-lua is already
  GPL-3.0+. No relicensing permission from awesome's authors is needed (the "or later" clause
  covers it).
- **Required actions when porting `lib/gears/shape.lua`, `lib/gears/matrix.lua`,
  `lib/gears/color.lua`, `lib/gears/surface.lua`, `lib/gears/timer.lua`:**
  1. Keep each file's original copyright header intact (e.g. `Copyright 2011-2016 Emmanuel
     Lepage Vallee`, `Copyright 2010 Uli Schlachter`, `Copyright 2015 Uli Schlachter`).
  2. Add a prominent modification notice (GPL §5a) stating the file was adapted for mango-lua,
     with date.
  3. Add a `LICENSE.awesome` attribution file in the repo root referencing AwesomeWM
     (mirroring the existing `LICENSE.dwl`/`LICENSE.dwm` convention) and note the import in
     the main `LICENSE` preamble ("See also the files …").
  4. User configs that *use* the API are unaffected (no copyleft propagation through Lua API
     usage at runtime); only the vendored/ported library files carry the obligations.

---

## Appendix: totals

| Module | Entries enumerated | STEAL | ADAPT | SKIP | DEFER |
|---|---|---|---|---|---|
| `gears.shape` | 23 | 23 | 0 | 0 | 0 |
| `gears.matrix` | 18 | 17 | 1 | 0 | 0 |
| `gears.color` | 13 | 9 | 2 | 2 | 0 |
| `gears.surface` | 11 | 4 | 4 | 3 | 0 |
| `gears.timer` | 11 | 0 | 9 | 2 | 0 |
| `awful.titlebar` (+ widgets) | 16 | 1 | 13 | 0 | 2 |
| wibox subset (§1.7) | 12 | 0 | 6 | 2 | 4 |
| client shape/border (§1.8) | 5 | 0 | 2 | 1 | 0 (2 already exist in mango) |
| **Total** | **109** | **54** | **37** | **10** | **6** |
