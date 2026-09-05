# Contract: Lua API surface

**Feature**: `001-scriptable-decorations` | **Date**: 2026-09-04

> **On the template's REST/OpenAPI instruction.** This feature has no network
> surface, no request/response cycle, and no serialisation boundary. Its public
> contract is the `mango.*` table exposed to `~/.config/mango/lua/init.lua`, and
> the compositor's stability obligations attach to that. Writing an OpenAPI
> document here would be a decorative artifact describing something that does not
> exist. The two real contracts are this file and `config-keys.md`.

Stability: **unstable** until the shape settles, per the spec's Assumptions. Every
entry below is new or changed by this feature; the existing 39 entries are
untouched except where noted.

---

## 1. Breaking change: `mango.on`

### Before

```lua
mango.on(event, fn)   -- returns nil; replaces any previous handler for `event`
```

### After

```lua
handle = mango.on(event, fn)   -- returns an opaque handle; ADDS a handler
mango.off(handle)              -- removes that handler; returns true, or false if stale
```

**Semantics**

- Handlers fire in registration order.
- Each handler runs under its own `lua_pcall`. **An error in one handler does not
  prevent later handlers from running**, and is logged with the event name.
- At most 16 handlers per event. The 17th prints
  `[lua] on: all 16 handler slots for '<event>' in use`, returns `nil`, and
  registers nothing — matching how `mango.timer` reports slot exhaustion.
- `handle` is opaque. It encodes a slot and a generation. Do not do arithmetic on
  it. It is meaningless after a config reload.
- `mango.off` on a stale or already-removed handle returns `false` and does nothing.
  It never removes an unrelated handler.

**Migration.** The idiom `mango.on(event, function() end)` used to unregister. It no
longer does; it adds a permanent no-op handler. Replace with:

```lua
local h = mango.on("on_rule", on_restore_rule)
-- later
mango.off(h)
```

Shipped assets are converted in the same change. Three sites in
`assets/plugins/session.lua` and, outside the repository, four sites in the
operator's own `init.lua`.

**Two bugs this repairs.** `assets/util/rules.lua` and `assets/plugins/session.lua`
both register `on_rule`; `assets/util/spawn_target.lua` and `session.lua` both
register `on_client_map`. Under the old semantics whichever loaded last silently
unregistered the other, and load order is raw readdir order.

### `on_rule` with multiple handlers

`on_rule` is the only event whose return value the compositor consumes. With several
handlers:

- Every handler runs and may return an override table or `nil`.
- Tables are **merged field by field**; a later handler's field wins.
- `geom` and `float_geom` are **replaced whole**, not deep-merged. A partial
  geometry table from a later handler replaces the earlier one entirely.
- The merged result is applied once, producing one `setmon()` and one `arrange()`
  regardless of handler count.

---

## 2. New event

```lua
mango.on("on_client_resize", function(client) ... end)
```

Fires once a client's geometry has stopped changing, **not** during motion. The
handler is given the same client table every other event uses, so `client.geom`
carries the box that settled.

Held back on two independent grounds, both in C (`src/client/resize_notify.h`):

1. **One event per gesture.** Every frame of the motion marks the event owed;
   only a frame on which nothing is moving delivers it. "Nothing is moving" means
   no animation running, not the drag target, and no decoration settle in flight.
   Measured: 0 events 0.5 s into a 1500 ms move, 1 event once it finished.
2. **A floor of 100 ms between two events on one client.** Structure alone does
   not bound the case where each repeat of a held keybind is its own completed
   gesture. An event inside the floor is held, not dropped: it goes out on the
   first frame past it, carrying the geometry it ended up with. Measured: 40
   moves paced 25 ms apart deliver 11 events, and 40 without the floor.

A throttle written in Lua could not do either job. The cost the limit exists to
bound is crossing into Lua, and that has already been paid by the time a Lua-side
limiter runs.

The event is queued during the frame and delivered after it. `client_draw_frame()`
runs inside `wl_list_for_each(c, &clients, link)` — not the `_safe` variant — so a
handler that destroys a window from inside that walk frees the cursor (T068). The
queue holds client handles rather than pointers, so a handler that destroys some
*other* queued client leaves an entry that no longer resolves and is skipped.
Handlers therefore get the full `mango.*` surface, unlike a paint callback.

Gate: `tools/probe/hook-resize.sh`.

---

## 3. `mango.deco` — decorations

### `mango.deco.attach(client, spec) -> handle | nil, err`

`client` is a client handle from `mango.get_clients()` or a hook argument.

`spec` fields:

| Field | Type | Default | Meaning |
|---|---|---|---|
| `anchor` | `"top"`, `"right"`, `"bottom"`, `"left"`, `"overlay"` | required | Where it sits relative to the window. |
| `extent` | number | required | Thickness along the anchored axis, logical pixels. |
| `standoff` | number | `0` | Gap between the window edge and the decoration. |
| `layer` | `"below"`, `"above"` | `"below"` | Behind or over window content. |
| `stretch` | `"none"`, `"x"`, `"y"`, `"both"` | `"none"` | Axes along which the node may be scaled without repainting. |
| `min_w`, `min_h` | number | `0` | Below this, stretching is replaced by a repaint. |
| `paint` | function | required | `paint(cr, w, h, state)`. See §4. |
| `settle` | table | `nil` | `{delay=, duration=}`, overriding the global settle keys for this decoration alone. `curve` is refused, see below. |
| `blur` | `true` or table | `nil` | `{strength=, alpha=, radius=}`. Backdrop blur behind the decoration, as a `wlr_scene_blur` node beneath it. Added after the feature shipped; see `.agents/notes/implemented/feature/2026-09-05-deco-backdrop-blur.md`. Out-of-range values and unknown keys are refused. |
| `on_click`, `on_enter`, `on_leave` | function | `nil` | **Accepted and rejected.** See below. |

**Pointer interaction is not implemented in this release.** These three fields are
part of the documented shape so that adding interaction later is additive rather
than a redesign. Supplying one produces
`nil, "on_click: pointer interaction not yet supported"` from `attach`. It is
rejected explicitly, never silently ignored.

**`layer = "above"` decorations are hidden while the window is fullscreen.** This is
unconditional and not overridable in this release.

**`settle` shapes one decoration's share of the client's clock.**

```lua
mango.deco.attach(client, {
  anchor = "bottom", extent = 24, paint = paint,
  settle = { delay = 500, duration = 200 },
})
```

The clock itself belongs to the client: `client_settle_arm()` records one
`time_started`, one `initial` box and one `target` box for the window. What a
decoration owns is the shaping applied to that clock, so two decorations on one
window start together and arrive apart. A decoration with no `settle` table takes
`deco_settle_delay` and `deco_settle_duration`.

Ranges match the config keys of the same name: `delay` is `0..500` ms and
`duration` is `0..2000` ms. Either may be given alone; the other keeps its global
value. Out of range is an error naming the key, not a silent clamp — a script that
asks for 2000 ms of delay and quietly gets 500 has no way to find that out.

Three things are refused, each by name:

| Supplied | Result |
|---|---|
| `settle.curve` | `nil, "settle.curve: a per-decoration curve is not supported. The curve names a baked table; set deco_settle_curve instead"` |
| any other key | `nil, "settle: unknown key; expected delay or duration"` |
| a non-table `settle` | `nil, "settle: expected a table of {delay=, duration=}"` |

`curve` cannot be per-decoration because a curve is not four numbers at run time:
`parse_config.h` bakes each `animation_curve_*` into a 256-point table once, and
`find_animation_curve_at()` binary-searches that table. Baking one table per
decoration is not worth what it buys, and four numbers stored but never baked
would be the exact failure this field is documented to avoid.

**History, and why the wrong version of this paragraph shipped for a day.** Two
leaves ran in parallel. The bindings leaf refused `settle` outright, correctly,
because at the time no task gave a decoration its own shaping. The motion leaf
then built `Decoration.settle_{override,delay,duration}` and taught
`client_settle_window_box_for()` and `client_settle_still_running()` to read them.
Each was right on its own and the capability ended up unreachable from Lua. The
binding is `lua_deco_read_settle()` in `src/lua_canvas.h`; the measurement that
says the two halves compose is `tools/probe/settle-override.sh`.

### `mango.deco.detach(handle) -> boolean`

Removes the decoration. Returns `false` for a stale handle.

### `mango.deco.redraw(handle) -> boolean`

Marks the decoration dirty. The paint callback runs on the next frame, subject to
the per-frame budget.

### `mango.deco.damage(handle, x, y, w, h) -> boolean`

As `redraw`, but only the given rectangle is **damaged**. Coordinates are in the
decoration's logical space.

**Corrected 2026-09-04 during implementation.** This originally said the
rectangle is "repainted and damaged". Only the damage half is achievable. The
paint callback is a Lua closure, and C cannot re-run part of a closure: there is
no way to ask a script to redraw only its top-left corner. The callback is
therefore invoked for the whole surface exactly as `redraw` does, and the
rectangle narrows the buffer upload and the compositing step.

That is still worth having — it is the difference between uploading a 24px strip
and a whole window-width buffer every frame — but it is not a saving in script
time, and a script author budgeting on "only my damaged region gets painted"
would be budgeting against something the implementation cannot provide.

### Lifetime

A decoration is destroyed when its client is destroyed, when `detach` is called, or
**on config reload**. Reload destroys every decoration; the new script re-creates
what it wants. A handle held across a reload is stale and every call on it returns
`false` or `nil, "stale handle"`.

---

## 4. The paint callback

```lua
paint = function(cr, w, h, state) ... end
```

- `cr` is a drawing context, valid **only for the duration of this call**. Storing
  it and using it later raises `"cairo context used outside its paint callback"`.
- `w`, `h` are the decoration's size in **logical** pixels. The context is already
  scaled for the output, so a script never multiplies by scale itself.
- `state` is a table: `{ focused = bool, urgent = bool, fullscreen = bool,
  floating = bool, maximized = bool }`.

**Error behaviour.** The callback runs under `lua_pcall` with a traceback handler.
On error the compositor logs once (rate-limited), **leaves the previously drawn
pixels in place**, and continues. It does not clear the decoration, because a blank
decoration is indistinguishable from one the author deliberately removed. After 10
consecutive failures the decoration's callback is disabled and a single message is
logged.

**Forbidden inside paint.** Calls that mutate compositor scene or layout state
raise an error rather than being silently dropped: `mango.focus`, `mango.set_tags`,
`mango.resize`, `mango.close`, `mango.view_tag`, `mango.set_floating`,
`mango.set_fullscreen`, `mango.set_layout`, `mango.move_to_monitor`,
`mango.set_master`, `mango.swap_clients`, `mango.insert_after`, `mango.dispatch`,
`mango.spawn`. Pure queries remain allowed. The reason is concrete: the render loop
iterates clients with `wl_list_for_each`, not the `_safe` variant, so a
script-triggered destroy from inside paint is a use-after-free of the iterator.

**Four more, added 2026-09-04 during implementation.** `mango.spawn_pid` is
`mango.spawn` with a return value and belongs in the same list; leaving one open
while closing the other is a hole, not a distinction. `mango.deco.attach` and
`mango.deco.detach` mutate the decoration list `client_draw_decorations()` is
walking with the same non-`_safe` iterator, and `detach` frees the node it is
standing on. `mango.deco.redraw` and `mango.deco.damage` are refused **only** for
the decoration currently being painted: the canvas layer clears the dirty flag
after the callback returns, so marking it from inside would look like it worked
and never repaint. Marking a different decoration from inside paint is allowed.

---

## 5. Drawing context methods

All coordinates are numbers (doubles). Every method returns the context, so calls
chain.

**Path**: `move_to(x,y)`, `line_to(x,y)`, `rel_line_to(dx,dy)`,
`arc(xc,yc,r,a1,a2)`, `arc_negative(xc,yc,r,a1,a2)`, `rectangle(x,y,w,h)`,
`close_path()`, `new_sub_path()`, `new_path()`

**Paint**: `fill()`, `fill_preserve()`, `stroke()`, `stroke_preserve()`,
`clip()`, `clip_preserve()`, `reset_clip()`, `paint()`, `paint_with_alpha(a)`,
`mask(pattern)`

**Source**: `set_source_rgba(r,g,b,a)`, `set_source(pattern)`

**State**: `save()`, `restore()`, `set_line_width(w)`, `set_line_cap(s)`,
`set_line_join(s)`, `set_dash(table, offset)`, `set_operator(s)`,
`set_antialias(s)`

**Transform**: `translate(tx,ty)`, `scale(sx,sy)`, `rotate(a)`,
`transform(matrix_or_six_numbers)`, `identity_matrix()`

`transform` accepts either a **plain table with the six named components** or six
numbers `(xx, yx, xy, yy, x0, y0)`, because the vendored shape library passes the
former while hand-written scripts find the latter easier.

**Corrected 2026-09-04 during implementation.** This originally said "a matrix
object". There is no matrix object to pass: vendoring removed `matrix.lua`'s
Cairo constructor, so `matrix:to_cairo_matrix()` returns a plain Lua table with
the keys `xx, yx, xy, yy, x0, y0`, and `shape.lua:945` calls
`cr:transform(self.matrix:to_cairo_matrix())` with that table. The binding reads
the six keys by name and raises naming the offending key if one is missing.

**`save`/`restore` are checked.** An unbalanced `restore` raises
`"restore without matching save"`. Leftover saves are unwound after the callback
returns. This exists because an over-restore otherwise latches the context into an
error state where **every subsequent operation is silently ignored and cannot be
reset**, producing a blank decoration with no diagnostic.

Enum-valued setters take strings, mapped in C: `set_line_cap("butt"|"round"|
"square")`, `set_line_join("miter"|"round"|"bevel")`, `set_operator("over"|
"source"|"in"|"out"|"atop"|"clear"|"add"|"multiply"|"screen")`,
`set_antialias("default"|"none"|"gray"|"subpixel"|"best")`. An unrecognised string
raises.

**Not exposed**: `cairo_create` and surface objects. Exposing them would let a
script allocate arbitrary image surfaces inside the compositor process. Where a
surface is genuinely needed, a narrow entry point does the work in C.

---

## 6. Patterns

```lua
p = mango.deco.pattern.solid(r, g, b, a)
p = mango.deco.pattern.linear(x0, y0, x1, y1)
p = mango.deco.pattern.radial(cx0, cy0, r0, cx1, cy1, r1)
p:add_color_stop(offset, r, g, b, a)
p:set_extend("none"|"repeat"|"reflect"|"pad")
```

Pattern objects are garbage-collected. `cr:set_source(p)` takes its own reference, so a
pattern stays valid after use; `cr:mask(p)` uses the pattern only for the
duration of the call and needs none. Measured, not assumed: a pattern's
reference count reads 1 before `cairo_set_source`, 2 after, and 1 again after
`cairo_pattern_destroy`, which is what `__gc` calls.

---

## 7. Shapes

```lua
local shape = require("deco.shape")
shape.rounded_rect(cr, w, h, radius)
shape.octogon(cr, w, h, corner_radius)
shape.hexagon(cr, w, h)
-- ... 23 shape functions total
shape.transform(shape.hexagon):translate(10, 0):rotate(math.pi/4)(cr, w, h)
```

**Module name, corrected 2026-09-04 while writing the install rules.** This
section first spelled the import `require("mango.deco.shape")`. The shipped
modules are `deco`, `deco.shape` and `deco.color`, installed at
`<prefix>/share/mango/lua/deco/`, and that is the name the code uses:
`assets/deco/shape.lua` is literally `return require("deco").shape`. A second
spelling would mean either a rename across a tested surface at the last moment
or two aliases for one module. `deco` also matches the two module trees mango
already ships, `util.*` and `plugins.*`, neither of which carries a `mango.`
prefix. A user's own `~/.config/mango/lua/deco.lua` still wins: the user
directory comes first on `package.path`.

Ported from AwesomeWM `lib/gears/shape.lua` under GPL-2.0-or-later. Every function
takes the context first, then width and height, then shape-specific parameters, and
**appends to the current path without painting** — the caller chooses `fill`,
`stroke`, or `clip`.

**One documented exception**: `shape.radial_progress` paints directly, with ten
`stroke` calls. This is inherited from upstream and is noted rather than silently
inconsistent.

---

## 8. Config keys reachable from Lua

`mango.get_config` and `mango.set_config` gain the border and settle keys from
`config-keys.md`. Per-edge values are read and written as four separate keys
(`borderpx_top` and siblings) rather than as a table, so the existing flat
`strcmp` chain and the return type of `get_config` are unchanged.

**A pre-existing defect is fixed as part of this**: `mango.set_config` currently
bypasses both the `0..200` clamp and `reapply_property()`, so a value set from Lua
is unclamped and existing windows never pick it up. Both are corrected for every
key on that path, not only the new ones.
