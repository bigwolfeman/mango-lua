# Lua hooks: `mango.on` and `mango.off`

`mango.on(event, fn)` registers a handler for a compositor event. This page
covers the multi-handler behaviour and the one breaking change that came with
it.

## Breaking change

`mango.on` used to keep **one** handler per event. Registering a second handler
for the same event silently threw the first one away.

```lua
-- old behaviour
mango.on(event, fn)   -- returns nil; replaces any previous handler
```

It now appends, and returns a handle you can use to remove that one handler.

```lua
-- current behaviour
local handle = mango.on(event, fn)   -- returns a handle; ADDS a handler
mango.off(handle)                    -- removes that handler
```

### Semantics

- Handlers fire in registration order.
- Each handler runs under its own protected call. An error in one handler is
  logged with the event name and **does not stop the handlers after it**.
- At most 16 handlers per event. The 17th prints
  `[lua] on: all 16 handler slots for '<event>' in use`, returns `nil`, and
  registers nothing.
- The handle is opaque. It packs the event and a per-event counter. Do not do
  arithmetic on it, and do not store it across a config reload: a reload
  rebuilds the Lua state and every handle from before it is stale.
- `mango.off` returns `true` when it removed a handler and `false` for a stale,
  already-removed or out-of-range handle. It never removes an unrelated
  handler. It raises on an argument that is not a number, the way every other
  `mango.*` call that takes a handle does.
- Removing a handler compacts the list, so the handlers after it keep their
  relative order and a handler registered later still fires last.
- Removing a handler while its event is being dispatched takes effect from the
  next dispatch. The dispatcher snapshots the handler list before it starts.
- `mango.on` also returns `nil` for an unknown event name, and prints
  `[lua] on: unknown event '<name>'`.

## Migrating the unregister idiom

The old way to unregister was to register a do-nothing handler, which worked
only because registration replaced:

```lua
-- BROKEN NOW: this adds a permanent no-op handler and leaves the real one
-- running.
mango.on("on_rule", function(_) return nil end)
mango.on("on_client_map", function(_) end)
```

Keep the handle instead:

```lua
local h = mango.on("on_rule", on_restore_rule)
-- later
mango.off(h)
h = nil
```

Two more things to check while you are in there.

**Re-registering no longer replaces.** Code that ran `mango.on(event, fn)` a
second time to refresh a handler now has two handlers, and both fire. Call
`mango.off` on the old handle first.

```lua
local h
local function arm()
    if h then mango.off(h) end
    h = mango.on("on_client_map", on_map)
end
```

**Guard flags are no longer the only protection.** A pattern like
`if not active then return end` at the top of a handler still works, but a
handler you meant to remove is now genuinely removable, so prefer `mango.off`
where the handler has nothing left to do.

`assets/plugins/session.lua` is converted this way; read
`restore_hooks_release()` there for a working example.

## Two bugs this repairs

`assets/util/rules.lua` and `assets/plugins/session.lua` both register
`on_rule`. `assets/util/spawn_target.lua` and `session.lua` both register
`on_client_map`. Plugin load order is raw directory order, so under the old
semantics whichever file loaded last silently unregistered the other, and which
one that was depended on the filesystem. Both pairs now coexist.

## Several handlers on `on_rule`

`on_rule` is the only event whose return value the compositor consumes, so it
needs a rule for combining several answers.

- Every handler runs and may return an override table or `nil`.
- The tables are merged field by field. A later handler's field wins.
- `geom` and `float_geom` are replaced **whole**, not deep-merged. A partial
  geometry table from a later handler replaces the earlier one entirely, so a
  table carrying only `w` and `h` leaves `x` and `y` at the client's current
  values, not at the earlier handler's.
- The merged result is applied once. There is exactly one `setmon()` and one
  `arrange()` regardless of handler count.

```lua
mango.on("on_rule", function(c)
    if c.app_id == "kitty" then return { tags = 2, monitor = "DP-1" } end
end)

mango.on("on_rule", function(c)
    if c.app_id == "kitty" then return { monitor = "DP-2" } end
end)

-- kitty lands on tag 2 of DP-2: `tags` from the first handler survives,
-- `monitor` from the second wins.
```

A handler that returns `nil` contributes nothing and does not clear fields an
earlier handler set.

## `on_client_resize`

```lua
mango.on("on_client_resize", function(c)
    mango.log(c.title .. " settled at " .. c.geom.w .. "x" .. c.geom.h)
end)
```

Fires once a window's geometry has stopped changing, never while it is still
changing. Two limits hold it back, both in C:

- **One event per gesture.** Every frame of the motion marks the event owed;
  only a frame on which the window is not animating, not being dragged and has
  no decoration settle running delivers it. A 60-step drag is one event.
- **A floor of 100 ms per window.** Structure alone does not cover a held
  keybind, where every repeat is its own completed gesture. An event inside the
  floor is held, not dropped: it goes out on the first frame past it, carrying
  the geometry the window ended up with.

A rate limiter written in Lua could not do either job. The cost the limit exists
to bound is crossing into Lua, and that has already been paid by the time a
Lua-side limiter runs.

The handler gets the same client table every other event uses, so `c.geom` is
the box that settled. Unlike a decoration paint callback, it may call the whole
`mango.*` surface: the event is queued during the frame and delivered after the
render loop has finished walking the client list.

See [Lua decorations](/docs/lua-decorations) for the rest of `mango.deco`.
