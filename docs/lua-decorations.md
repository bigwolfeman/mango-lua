---
title: Lua decorations
description: mango.deco — script-drawn window decorations, the paint context, patterns and shapes.
---

# Lua decorations: `mango.deco`

A decoration is a rectangle of script-drawn pixels that keeps station on a
window. You give it an anchor, a thickness and a paint function; the compositor
gives it a Cairo context and calls the function when the pixels need to change.

```lua
local deco = require("deco")

mango.on("on_client_map", function(c)
    mango.deco.attach(c.handle, {
        anchor = "top",
        extent = 24,
        standoff = 4,
        paint = function(cr, w, h, state)
            cr:set_source_rgba(state.focused and 1 or 0.3, 0.2, 0.6, 1)
            deco.shape.rounded_rect(cr, w, h, 6)
            cr:fill()
        end,
    })
end)
```

Decorations follow their window for free. A move, a resize, a tag animation and
an open animation all carry the decoration along without calling the paint
function again: only the scene node moves.

## `mango.deco.attach(client, spec)`

Returns a handle, or `nil` plus a message. `client` is a handle from
`mango.get_clients()` or the `handle` field of a client table a hook was given;
both forms work.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `anchor` | `"top"` `"right"` `"bottom"` `"left"` `"overlay"` | required | Where it sits relative to the window. |
| `extent` | number | required unless `overlay` | Thickness along the anchored axis, logical pixels. At least 1. |
| `standoff` | number | `0` | Gap between the window edge and the decoration. |
| `layer` | `"below"` `"above"` | `"below"` | Behind or over the window content. |
| `stretch` | `"none"` `"x"` `"y"` `"both"` | `"none"` | Axes the node may be scaled along instead of repainted. |
| `min_w`, `min_h` | number | `0` | Below this, stretching is replaced by a repaint. |
| `settle` | table | `nil` | `{delay=, duration=}`, this decoration's share of the settle clock. |
| `blur` | `true` or table | `nil` | Backdrop blur behind this decoration. `{strength=, alpha=, radius=}`, or `true` for the defaults. |
| `paint` | function | required | `paint(cr, w, h, state)`. |

A `layer = "above"` decoration is hidden while its window is fullscreen, and it
never takes pointer input: without that, an `above` decoration covering a window
would swallow every click meant for it.

`on_click`, `on_enter` and `on_leave` are part of the spec shape so that adding
pointer interaction later is an addition rather than a redesign. Supplying one
today returns `nil, "on_click: pointer interaction not yet supported"`. It is
refused by name, never ignored.

### The other three calls

```lua
mango.deco.detach(handle)              -- true, or false for a stale handle
mango.deco.redraw(handle)              -- mark dirty; paint runs next frame
mango.deco.damage(handle, x, y, w, h)  -- as redraw, but upload only that box
```

`damage` narrows the buffer upload and the compositing step. It does **not**
narrow the paint call: the callback is a Lua closure and C cannot re-run part of
one, so your function is invoked for the whole surface either way. Budget
accordingly.

A decoration dies with its client, on `detach`, and on config reload. Reload
destroys every decoration and the new script re-creates what it wants; a handle
held across a reload is stale and every call on it returns `false` or `nil`.

## The paint callback

```lua
paint = function(cr, w, h, state) end
```

`w` and `h` are logical pixels. The context is already scaled for the output, so
never multiply by the scale yourself. `state` is
`{ focused, urgent, fullscreen, floating, maximized }`, all booleans.

`cr` is valid **only for the duration of the call**. Stashing it in an upvalue
and using it on the next frame raises
`"cairo context used outside its paint callback"`.

If the callback raises, the compositor logs once with a traceback, keeps the
pixels that were already on screen, and carries on. It does not blank the
decoration: a blank decoration is indistinguishable from one you removed on
purpose. Ten consecutive failures disable that decoration's callback, with one
more line saying so. Repeated errors inside one second collapse into a single
log line plus a suppressed count.

### What you may not call from inside paint

Anything that mutates compositor scene or layout state **raises**:
`mango.focus`, `mango.set_tags`, `mango.resize`, `mango.close`,
`mango.view_tag`, `mango.set_floating`, `mango.set_fullscreen`,
`mango.set_layout`, `mango.move_to_monitor`, `mango.set_master`,
`mango.swap_clients`, `mango.insert_after`, `mango.dispatch`, `mango.spawn`,
`mango.spawn_pid`, `mango.deco.attach`, `mango.deco.detach`.

Queries stay allowed. The reason is concrete rather than cautious: the render
loop walks clients with `wl_list_for_each`, not the `_safe` variant, so a
script-triggered destroy from inside paint frees the node that loop is standing
on. Raising tells you; dropping the call silently would leave you believing the
window moved.

`mango.deco.redraw` and `mango.deco.damage` are refused only for the decoration
being painted right now. Marking a different one is fine.

## Drawing context methods

Every method returns the context, so calls chain.

Path: `move_to` `line_to` `rel_line_to` `arc` `arc_negative` `rectangle`
`close_path` `new_sub_path` `new_path`

Paint: `fill` `fill_preserve` `stroke` `stroke_preserve` `clip` `clip_preserve`
`reset_clip` `paint` `paint_with_alpha` `mask`

Source: `set_source_rgba(r,g,b,a)` `set_source(pattern)`

State: `save` `restore` `set_line_width` `set_line_cap` `set_line_join`
`set_dash(table, offset)` `set_operator` `set_antialias`

Transform: `translate` `scale` `rotate` `transform` `identity_matrix`

The enum setters take strings: `set_line_cap("butt"|"round"|"square")`,
`set_line_join("miter"|"round"|"bevel")`, `set_operator("over"|"source"|"in"|
"out"|"atop"|"clear"|"add"|"multiply"|"screen")`,
`set_antialias("default"|"none"|"gray"|"subpixel"|"best")`. An unknown string
raises.

`transform` takes either a table with the six named components
`{xx, yx, xy, yy, x0, y0}` or six numbers in that order. The shape library
passes the table; hand-written code usually finds the numbers easier.

An unbalanced `restore` raises `"restore without matching save"` before Cairo
sees it, and leftover saves are unwound after the callback returns. Cairo answers
an over-restore by latching an error state in which every later operation is
discarded in silence and cannot be reset, which would give you a blank
decoration and no diagnostic.

There is no way to create a context or a surface. Exposing those would let a
script allocate arbitrary image surfaces inside the compositor process.

## Patterns

```lua
local p = mango.deco.pattern.linear(0, 0, w, 0)
p:add_color_stop(0, 1, 0, 0, 1)
p:add_color_stop(1, 0, 0, 1, 1)
cr:set_source(p)
cr:rectangle(0, 0, w, h)
cr:fill()
```

`mango.deco.pattern.solid(r,g,b,a)`, `.linear(x0,y0,x1,y1)` and
`.radial(cx0,cy0,r0,cx1,cy1,r1)`. Also `p:set_extend("none"|"repeat"|"reflect"|
"pad")`. Patterns are garbage-collected; `cr:set_source(p)` takes its own
reference, so the pattern stays valid after use. `add_color_stop` on a solid
pattern is refused.

## Shapes and colours

```lua
local deco  = require("deco")
local shape = require("deco.shape")   -- the same table as deco.shape
local color = require("deco.color")
```

23 shape painters, ported from AwesomeWM's `lib/gears/shape.lua` under
GPL-2.0-or-later. Each takes the context first, then width and height, then its
own parameters, and **appends to the current path without painting** — you
choose `fill`, `stroke` or `clip`.

```lua
shape.rounded_rect(cr, w, h, radius)
shape.octogon(cr, w, h, corner_radius)
shape.transform(shape.hexagon):translate(10, 0):rotate(math.pi / 4)(cr, w, h)
```

One exception, inherited from upstream and left alone rather than silently
"fixed": `shape.radial_progress` paints as it goes, with ten `stroke` calls. Set
your source and line width before calling it and do not stroke afterwards.
`deco.shape_paints_directly` names it so a script can check rather than
remember.

`deco.color` parses colour specs into plain numbers:

```lua
local r, g, b, a = color.parse_color("#0066cc")          -- 0, 0.4, 0.8, 1
local spec = color.parse("linear:0,0:0,32:0,#000:1,#fff")
```

Accepted forms are `#rgb`, `#rgba`, `#rrggbb`, `#rrggbbaa`, `solid:<hex>`,
`linear:x0,y0:x1,y1:<off>,<hex>:...` and
`radial:x0,y0,r0:x1,y1,r1:<off>,<hex>:...`. Named colours and `png:` patterns
are rejected: there is no Pango and no surface loader here. A malformed input
returns `nil` plus a message and never falls back to black, because a bad colour
rendered as black is invisible in a screenshot.

Installed at `<prefix>/share/mango/lua/deco/`, already on `package.path`. Your
own `~/.config/mango/lua/deco.lua` would shadow it: the user directory is
searched first.

## Backdrop blur

A decoration can have the screen behind it blurred, which is the difference
between glass and mere translucency.

```lua
mango.deco.attach(c.handle, {
    anchor = "top", extent = 5,
    blur = { strength = 1.0, alpha = 0.9, radius = 3 },
    paint = function(cr, w, h, state) ... end,
})
```

`blur = true` takes the defaults: strength 1, alpha 1, radius 0.

| Key | Range | Meaning |
|---|---|---|
| `strength` | 0..1 | How much of the blurred result is used. 0 is no blur. |
| `alpha` | 0..1 | Opacity of the blurred layer. |
| `radius` | 0..200 | Corner radius of the blurred region, in logical pixels. |

Out-of-range values are refused, not clamped, and an unknown key is refused,
the same way `settle` behaves. A script that asks for `alpha = 3` and silently
gets 1 has no way to learn that from Lua.

**Your paint callback cannot do this itself.** Cairo is handed the
decoration's own surface and can never sample what is behind it, so a paint
function can produce translucency and a lit edge but never a frosted pane.
The blur is a separate `wlr_scene_blur` node that the compositor places
directly beneath the decoration; scenefx has no blur setting for a
`wlr_scene_buffer`, which is what a decoration is.

The blurred region follows where the decoration *is*, not the size its pixels
were last drawn at. Those differ while a decoration is being stretched between
repaints, and blurring the drawn size there would frost the wrong strip of
screen.

Blur does not depend on the `blur` config key. That key gates per-window and
per-layer blur; the scene-wide blur parameters (`blur_params_radius`,
`blur_params_num_passes` and the rest) are applied at startup regardless, and
those are what this samples.

Each blurred decoration costs a scene node and a position and size update per
frame, which is why it is opt-in rather than always on.

## Motion: the settle

When a window stops moving, its decorations do not have to stop with it. The
settle is the transition over that stop. The window takes its final box at once,
the decorations keep the box they had, hold for `delay` milliseconds, then ease
into place over `duration`.

Global keys, in `config.conf`:

| Key | Default | Range |
|---|---|---|
| `deco_settle_duration` | `animation_duration_move` | 0..2000 ms |
| `deco_settle_delay` | `0` | 0..500 ms |
| `deco_settle_curve` | `animation_curve_move` | four bezier control points |
| `deco_repaint_threshold` | `25` | 1..100 percent |
| `deco_paint_budget` | `32` | 1..256 paint calls per frame |

One decoration can take a different share of that clock:

```lua
mango.deco.attach(c.handle, {
    anchor = "bottom", extent = 24, paint = paint,
    settle = { delay = 500, duration = 200 },
})
```

The clock belongs to the window: one `time_started`, one start box, one target
box. What a decoration owns is the shaping, so two decorations on one window
start together and arrive apart. Leave `settle` out and the global values apply.

`settle.curve` is refused by name. A curve is not four numbers at run time: the
config parser bakes each one into a 256-point table that the animation code
binary-searches, and baking a table per decoration is not worth what it buys.
Out-of-range `delay` or `duration` is an error naming the key, not a silent
clamp.

### Repaint limits

A `stretch`-able decoration is scaled by the scene graph during motion and costs
nothing. A non-stretchable one is repainted when its size has drifted past
`deco_repaint_threshold` percent of the size it was last drawn at, and at most
five times per gesture however long that gesture lasts. Whatever the threshold
and the cap refused is paid off in one repaint at the end of the settle, so the
final pixels are always drawn at the true size.

Past `deco_paint_budget` paint calls in one frame, the rest are deferred to a
later frame and a warning names the decoration that was held back. Frame rate
wins over freshness.

## `on_client_resize`

```lua
mango.on("on_client_resize", function(c)
    mango.log(c.title .. " settled at " .. c.geom.w .. "x" .. c.geom.h)
end)
```

Fires once a window's geometry has stopped changing, never during motion, and is
rate-limited in C on two independent grounds: at most one event per gesture, and
at most one event per 100 ms per window. An event held back by the floor is
delivered late rather than dropped, carrying the geometry the window ended up
with.

A throttle written in Lua could not do this job. The cost the limit exists to
bound is crossing into Lua, and that has already been paid by the time a
Lua-side limiter runs.

Unlike a paint callback, a resize handler may call the full `mango.*` surface.
The event is queued during the frame and delivered after the render loop has
finished walking the client list.

## See also

- [Lua hooks](/docs/lua-hooks) — `mango.on`, `mango.off`, and the other events.
- [Animations](/docs/visuals/animations) — the curve and duration keys the
  settle inherits from.
