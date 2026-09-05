# Agent Note: backdrop blur for scripted decorations

Status: implemented

## Problem

A script could make a decoration translucent but not frosted. Asked for an
"Apple glassmorphic" look, the honest answer was that `mango.deco` could not
produce one, and the reason is structural rather than a missing convenience.

A paint callback receives a Cairo context over the decoration's own surface.
It can never sample what is behind that surface, so the defining feature of
glassmorphism, a blur of the backdrop, is unreachable from Lua no matter how
the callback is written. Translucency and a lit top edge are the only cues
that survive, and together they read as tinted plastic, not glass.

scenefx does provide blur, and mango already uses it: `wlr_scene_blur_create`
at `src/mango.c:5101` for clients and `:3091` for layer surfaces. But it is a
scene NODE type. There is no blur setter for `wlr_scene_buffer`, and a
decoration is a `wlr_scene_buffer`. So the capability existed in the
compositor and was simply not reachable for decorations.

## Decision

`mango.deco.attach` accepts `blur = true` or
`blur = {strength=, alpha=, radius=}`. When present, `decoration_attach()`
creates a `wlr_scene_blur` node and places it directly beneath that
decoration's own scene buffer.

Three choices inside that are worth recording.

**`place_below` against its own buffer, not `lower_to_bottom`.** The parent
tree is shared with the client's other decorations on the same layer.
Lowering to the bottom would bury this blur under all of them, so a decoration
would frost the backdrop of its siblings rather than its own.

**The blur follows the visible box, not the painted size.** A decoration being
stretched between repaints has pixels of one size covering a region of
another. The blur samples the screen, so it must match the region covered.
Sizing it from `last_paint_w/h` would frost the wrong strip whenever a window
was mid-gesture, which is exactly when it would be most visible.

**Enablement is tied to the decoration's.** A blur node left enabled under a
hidden decoration keeps blurring a strip of screen with nothing drawn over it,
which reads as a smear rather than as nothing.

Values are refused rather than clamped, matching `settle`. A script asking for
`alpha = 3` and silently receiving 1 has no way to learn that from Lua.

Blur is opt-in. Each blurred decoration costs a scene node and a position and
size update per frame, and most decorations do not want it.

## Alternatives considered

**Fake it in Cairo: translucent fill, vertical gradient, specular hairline.**
Built and measured first, on a real desktop. It does look better than a flat
fill, and it needs no compositor change at all. Rejected as the answer, though
kept as a complement, because it cannot frost: over a busy wallpaper it reads
as tinted plastic. It is what the shipped demo plugin paints *on top of* the
blur.

**Blur the decoration's own pixels inside the paint callback.** Would have
needed no new node, and is wrong on its face: blurring the shape's own fill is
not what glass does. The backdrop is the thing that has to blur.

**Give every decoration a blur node and let `strength = 0` disable it.**
Simpler to wire, and it removes a branch. Rejected on cost: a node and a
per-frame update for every decoration on screen, to serve the minority that
want blur.

**Expose the scene-wide blur parameters per decoration** (`num_passes`,
`radius`, `noise`). Rejected because `wlr_scene_set_blur_data` is scene-wide
in scenefx, so a per-decoration value would silently become a global one. The
same reasoning already refuses a per-decoration settle `curve`.

## Consequences

A script can produce real frosted glass. `docs/lua-decorations.md` gains a
"Backdrop blur" section and the contract in
`specs/001-scriptable-decorations/contracts/lua-api.md` gains the row.

Blur works regardless of the `blur` config key. That key gates per-window and
per-layer blur; `wlr_scene_set_blur_data` runs unconditionally at startup
(`src/mango.c:6866`), so the scene-wide parameters a decoration's blur samples
are always live. A user with `blur=0` still gets blurred decorations if a
script asks for them, which is a deliberate split and is documented.

The paint callback's contract does not change. Nothing new is passed to it and
it still cannot see the backdrop; the blur happens beneath it in the scene.
