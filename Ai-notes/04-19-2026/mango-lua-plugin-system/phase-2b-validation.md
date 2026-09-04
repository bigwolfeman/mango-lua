# Phase 2b Validation Findings

Answers to spec §15. Read before implementing Phase 2b.

## 1. `applyrules()` timing vs. map/geometry

`applyrules(c)` fires **TWICE** per client lifecycle:

- `commitnotify()` on `initial_commit` — `mango.c:2608`, BEFORE geometry is settled.
  Followed by `setmon(c, NULL, 0, true)` at 2612 with the comment
  *"Make sure to reapply rules in mapnotify()"*.
- `mapnotify()` — `mango.c:4261`, AFTER `wl_list_insert` into `clients` and
  BEFORE `resize(c, c->geom, 0)` at `mango.c:4277`.

**Implications for Phase 2b:**
- Rule overrides for `geom` / `float_geom` CAN take effect at the mapnotify
  pass because `c->geom` is mutable there and `resize()` runs immediately after.
- For subsequent re-fires (appid/title change), we are past `resize()`, so the
  hook handler must **manually** apply geometry changes via
  `mango.resize(handle, ...)` rather than relying on fire-and-forget.
- Rule hook already fires 2x per client map (commit + map). Rule DSL needs
  `restick = true`-style idempotency or explicit match tracking to avoid
  double-applying reversible actions.

## 2. `set_app_id` listener status

- **NOT currently hooked.** Only `set_title` has a listener (`mango.c:3191`,
  `mango.c:6648` for Xwayland).
- `struct Client` (`mango.c:337-338`) has `set_title` but NO `set_app_id` field.
- `updatetitle()` (`mango.c:6331`) does NOT fire any Lua hook — it only updates
  the foreign-toplevel handle and prints status.

**Phase 2b work:**
- Add `struct wl_listener set_app_id;` to the Client struct near line 337
  (alongside `set_title`).
- Register `LISTEN(&toplevel->events.set_app_id, &c->set_app_id, updateappid);`
  in the xdg create path (near line 3191) and equivalent X11 path if
  applicable.
- Add `wl_list_remove(&c->set_app_id.link);` in destroynotify (mirror the
  existing `set_title` removal at `mango.c:3491`).
- Create `updateappid()` handler that:
  1. Checks `c->iskilling` and returns.
  2. Updates any cached appid state + foreign_toplevel_handle.
  3. `#ifdef LUA_PLUGIN` → `lua_fire_rule_hook(c);`
- Add `lua_fire_rule_hook(c)` inside `updatetitle()` too, guarded by
  `#ifdef LUA_PLUGIN`.

## 3. `set_fullscreen_notify` + `setmon()` reentrancy

- `fullscreennotify()` at `mango.c:3683` → calls `setfullscreen(c, client_wants_fullscreen(c))`.
- `setfullscreen()` at `mango.c:5302` itself calls
  `arrange(c->mon, false, false)` at the end (line 5356).
- `setmon()` at `mango.c:5459` ALREADY CALLS `setfullscreen(c, c->isfullscreen)`
  at line 5485 (comment: *"This will call arrange(c->mon)"*).

**Safe to call `setmon()` inside `fullscreennotify()`** — yes, but sequence
matters:

```c
// GOOD: setmon first, then fullscreen.
if (c->rule_target_monitor && c->mon != target_mon) {
    setmon(c, target_mon, c->tags, false);  // inner setfullscreen is no-op
                                             // because c->isfullscreen unchanged
}
setfullscreen(c, client_wants_fullscreen(c));  // real fullscreen request
```

The `lua_in_hook` guard already prevents a Lua handler from reentering the
hook-firing APIs, so rule re-fires during this path can't loop.

## 4. `arrange()` after `setmon()`

**Automatic.** No manual `arrange()` call needed in Phase 2b code paths that
call `setmon()`:
- `setmon()` calls `arrange(oldmon, false, false)` at `mango.c:5477` (old monitor).
- `setmon()` calls `setfullscreen(c, c->isfullscreen)` at `mango.c:5485`, which
  in turn calls `arrange(c->mon, false, false)` at `mango.c:5356` (new monitor).

Phase 2b rule-application code that mutates `geom` / tags / floating state
directly (without going through `setmon`) still needs `arrange(c->mon, false, false)`
manually — same pattern as existing `lua_api_set_tags` etc.

## Additional notes

- `lua_fire_rule_hook` is currently fired from `applyrules()` only
  (`mango.c:1641`). After Phase 2b it will also fire from `updateappid` and
  `updatetitle` — that's 4+ fire sites. Rule hook handlers must be cheap.
- A `char *rule_target_monitor` field on Client (per spec §7.1.3) needs a
  corresponding `free()` in destroynotify to avoid leaking.
- The Phase 2b `geom` / `float_geom` rule return fields should set both
  `c->geom` (for tiled position request) and `c->float_geom` (for floating
  state). Verify `float_geom` field exists on Client — grep before writing.
