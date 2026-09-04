# MangoWC src/ — Architecture Notes

## Single Translation Unit Pattern
Almost every .h file under src/ is `#include`d directly into `mango.c`, and
those headers are not separately compiled. A header in that set can reach
`mango.c`'s statics (`clients`, `fstack`, `mons`, `selmon`, `layouts[]`); a
separately compiled .c cannot, including not being able to see `lua_State *L`.

The build compiles exactly six translation units (see `meson.build`):

| File | Why it is separate |
|---|---|
| `src/mango.c` | the compositor, with the header set inlined |
| `src/common/util.c` | leaf helpers with no compositor state |
| `src/common/json_mini.c` | leaf JSON writer, plus the Lua 5.2 aux shims |
| `src/draw/cairo-node.c` | Cairo surface published on a `wlr_scene_buffer` |
| `src/draw/canvas.c` | script-driven drawing surface built on cairo-node |
| `src/draw/text-node.c` | self-contained Cairo drawing on a `wlr_buffer` |

`src/draw/` is the established home for drawing code that stands on its own.
Prefer adding a translation unit there over growing `mango.c`, so an upstream
rebase conflicts at a named call site rather than inside the main file. Add a
new .h to the inlined set only when it genuinely needs the statics.

## Include order in mango.c

**`./format.sh` will re-sort a contiguous `#include` run alphabetically.** The
order below is load-bearing and only *happens* to be alphabetical in places. A
new header whose path sorts ahead of its dependency must go in a block of its
own, separated by a blank line — that is what stops clang-format moving it.
`client/resize_notify.h` is the worked example: added beside
`config/parse_config.h` it was sorted in front of it and the build stopped with
`'config' undeclared`.

1. System headers (wlr, wayland, xkb, etc.)
2. `common/util.h`
3. Optional: `lua.h / lauxlib.h / lualib.h` (ifdef LUA_PLUGIN)
4. Macros, enums, struct declarations (Client, Monitor, Layout, Pertag...)
5. Static global variables (`clients`, `fstack`, `mons`, `selmon`, etc.)
6. `client/client.h` — client helper inline functions
7. `config/preset.h`, `config/parse_config.h`, then `deco/border.h`, then
   `deco/decoration.h`, then `deco/settle.h`, then `client/resize_notify.h`
   — border.h resolves per-state widths and corner radii and reads
   `config`, so it must follow parse_config.h. decoration.h follows border.h
   and must precede `animation/client.h`, which calls
   `client_draw_decorations()` from all four sites of the draw chain.
   settle.h follows decoration.h because it walks `Client.decorations`.
   resize_notify.h follows settle.h because it reads `c->settle.running`,
   and both must precede `animation/client.h`, which calls their per-frame
   ticks from `client_draw_frame()` **above** the `need_output_flush` gate.
8. `Pertag` struct definition (between client.h and parse_config.h)
9. `animation/*.h`, `dispatch/bind_define.h`
10. **`#ifdef LUA_PLUGIN` forward-decl of `static lua_State *L;`** — must be BEFORE ext-protocol/all.h so dwl-ipc.h can reference it
11. `ext-protocol/all.h`
12. `fetch/fetch.h`, `layout/*.h`
13. `lua_plugin.h` (ifdef LUA_PLUGIN) — after all globals are defined
14. `ui_client.h` (ifdef LUA_PLUGIN) — must come AFTER lua_plugin.h. It
    references the Lua `L` state, and lua_plugin.h forward-declares
    `ui_register_lua_api` / `ui_client_init` / `ui_client_shutdown` which
    ui_client.h defines.
15. `lua_canvas.h` (ifdef LUA_PLUGIN) — the `mango.deco.*` surface. Same rule
    as ui_client.h: it needs `L`, the `lua_in_paint` flag and the client
    handle table, so it comes after lua_plugin.h, which forward-declares
    `lua_canvas_register_api` / `lua_canvas_destroy_for_state`.
    `deco/decoration.h`, much earlier, forward-declares `lua_canvas_forget`
    and calls it from `decoration_destroy()`.

## Decorations (deco/decoration.h + draw/canvas.c)
- `MangoCanvas` (`src/draw/canvas.{c,h}`) is a paint callback on a
  `MangoCairoNode`. No Lua, no compositor globals, own translation unit.
  Explicit dirtying only: **no `cached_*` shadow copies**, because a canvas's
  inputs are script closure state C cannot hash.
- `Decoration` (`src/deco/decoration.h`) anchors a canvas to a `Client`.
  Geometry is derived per frame from `c->animation.current`, so decorations
  follow motion with no script involvement.
- `Client.deco_below` / `Client.deco_above` are scene trees created in
  `mapnotify()` straddling `c->scene_surface`. `deco_above` is hidden while
  fullscreen; `deco_below` follows `c->fake_no_border` and `c->isfullscreen`,
  the flags `client_draw_border()` settles.
- Decoration scene buffers set `point_accepts_input` to a function returning
  false. Without it an `above` decoration swallows every click meant for the
  window; `tools/probe/deco-canvas.sh` measures this both ways.
- Teardown: `decoration_destroy_all(c)` in `unmapnotify()` **before**
  `wlr_scene_node_destroy(&c->scene->node)`, and again in `destroynotify()`.
  The unmap call is load-bearing: without it destroynotify walks freed scene
  nodes, which ASan reports as a SEGV in `wlr_scene_node_destroy`.

## Lua decoration bindings (lua_canvas.h)
- `mango.deco.attach/detach/redraw/damage`, the drawing-context userdata, and
  `mango.deco.pattern.*`. Registered from `lua_register_mango_api()` the same
  way `mango.ui` is.
- A handle is `(slot << 32) | Decoration.generation` over a 256-slot table.
  Each slot records the owning `lua_State *`: a reload has two states open at
  once, and the teardown, the `luaL_unref` and the paint thunk all key off the
  owner rather than the global `L`. See
  `.agents/notes/implemented/architecture/2026-09-04-decoration-handles-own-their-lua-state.md`.
- `lua_in_paint` (declared in lua_plugin.h beside `lua_in_hook`) makes the 15
  mutating `mango.*` calls plus `mango.deco.attach/detach` **raise** during a
  paint callback. The draw loop iterates clients with `wl_list_for_each`, not
  `_safe`, so a script-triggered destroy there frees the iterator's cursor.
- The paint context is a fresh userdata per paint, never cached: a cached one
  would be the same Lua object across paints, so stamping the new epoch onto
  it would re-validate the stashed reference the epoch exists to reject.
- An unbalanced `cr:restore()` raises before Cairo sees it. Cairo answers an
  over-restore by latching `CAIRO_STATUS_INVALID_RESTORE`, after which the
  context discards every operation in silence and cannot be reset.
- Gates: `tools/probe/deco-lua.sh`, 54 assertions, script-driven end to end.

## Decoration settle and on_client_resize
- `deco/settle.h` owns the post-motion transition. Driven from
  `client_draw_frame()` **above** `if (!c->need_output_flush) return ...`,
  because that flag is cleared the instant motion ends, which is the instant a
  settle starts (research D-07). It raises the flag itself while running.
- The delay gates **before** the easing call, never as a negative `t`:
  `find_animation_curve_at()` returns 0.0117 rather than 0 for every `t <= 0`,
  so a folded delay would start every transition 1.2% of the way in.
- The clock belongs to the `Client`; the shaping may belong to the
  `Decoration` (`settle_override/_delay/_duration`, set from Lua's
  `attach{ settle = {...} }`). Two decorations on one window therefore start
  together and arrive apart. `curve` is not overridable: it names a baked
  256-point table.
- `set_arrange_hidden()` is a fourth motion-end path (D-09) and is deliberately
  **not** armed. See
  `.agents/notes/implemented/architecture/2026-09-04-settle-not-armed-from-set-arrange-hidden.md`.
- `client/resize_notify.h` is the `on_client_resize` tracker. It **queues** a
  client handle and `rendermon()` calls `lua_flush_client_resize()` after the
  client walk; firing in place would be the T068 hazard, and raising
  `lua_in_paint` around it would refuse the mutators the event exists to let a
  script call.
- Gates: `tools/probe/settle-motion.sh`, `settle-override.sh`,
  `settle-arrange-hidden.sh`, `hook-resize.sh`.

## Lua Plugin (lua_plugin.h)
- `lua_plugin_init()` called at end of `setup()`
- `lua_plugin_shutdown()` called at start of `cleanup()`
- Hook call sites:
  - `mapnotify()` → `lua_fire_hook(HOOK_CLIENT_MAP, c)`
  - `unmapnotify()` → `lua_fire_hook(HOOK_CLIENT_UNMAP, c)`
  - `destroynotify()` → `lua_fire_destroy_hook(appid, title, pid)` + `lua_handle_free(c)`
  - `focusclient()` → `lua_fire_focus_hook(c, last_focus_client)`
  - `printstatus(enum ipc_watch_type)` → `lua_fire_hook_status()` (never
    reintroduce the zero-arg printstatus form)
  - `keybinding()` → `lua_check_keybinding(mods, sym)` returns 1 if consumed
  - `applyrules()` → `lua_fire_rule_hook(c)` (Tier 1)
  - `updatetitle()` → `lua_fire_rule_hook(c)` (Phase 2b live rule re-fire, mapped clients only)
  - NOTE: upstream has **no `updateappid()`** (no `set_app_id` listener;
    app_id flows only via ext_foreign_toplevel). Only the title path
    re-fires rules. The map-time fire in applyrules is the load-bearing one.

### CRITICAL: pre-map rule fires (the window-placement bug class)
Apps like kitty set title/app_id BEFORE mapping. Without the mapped guard on
the updatetitle/updateappid re-fires, on_rule fired for unmapped clients whose
placement state gets wiped by the commit→map sequence (`commitnotify` resets
`c->mon = NULL` at initial_commit, deliberately, so mapnotify reapplies rules).
Any overrides applied pre-map are lost, and stateful Lua matchers (session
restore) consume their match entry for nothing — the real map-time fire then
returns nil and the client falls through to `setmon(c, selmon, 0)` →
`client_reset_mon_tags` puts it on selmon's currently-viewed tag. Symptom:
"all windows pile on the active workspace of the selected monitor."
Lua-side detection of a pre-map fire: `client.stack_index < 0` (the client
isn't in the `clients` list until mapnotify inserts it).
  - config reload → `lua_fire_config_reload_hook()` (Tier 1)
  - `rendermon()`, AFTER the `wl_list_for_each(c, &clients, link)` client walk
    → `lua_flush_client_resize()` → `lua_fire_hook(HOOK_CLIENT_RESIZE, c)`.
    The only hook fired from the render path, and the only one delivered from
    a queue rather than at the point it was decided.
- Handle table: fixed 512-slot array mapping uint64 → Client*. Invalidated in destroynotify.
- Timer system: LUA_TIMER_MAX (16) slots, wl_event_loop-based. IDs are 1-based.
- IPC->Lua bridge: `mmsg dispatch lua,<global_fn_name>[,arg2,...]` calls a Lua
  global (AF_UNIX socket, path from `$MANGO_INSTANCE_SIGNATURE`; the old
  `mmsg -s -d` dwl-ipc form is dead). Implemented as `lua_ipc_dispatch()` in
  lua_plugin.h, called from the `dispatch ` branch of `handle_command()` in
  ipc/ipc.h. Wrapped in the `lua_in_hook` guard.
- All Lua calls use `lua_pcall` — errors go to stderr, never crash compositor.
- User script: `~/.config/mango/lua/init.lua`
- Build: `luajit` preferred, falls back to `lua-5.4`. Enabled with `-DLUA_PLUGIN`
  (meson option `-Dlua_plugin=auto|enabled|disabled`).

## UI Client (ui_client.h, Phase 4a+4b)
- Talks to the `mango-ui` companion daemon over a unix socket at
  `$XDG_RUNTIME_DIR/mango-ui.sock` using NDJSON.
- Connect + handshake (`hello`) on `ui_client_init()` (called from
  `lua_plugin_init`). Daemon replies with version + supported list and emits
  a `ready` event that flips `ui_hello_done`.
- Auto-reconnects every 2s via `wl_event_loop_add_timer` while disconnected.
- In-flight requests correlate by monotonic `id` (starts at 1; id=0 reserved
  for hello) against a fixed 32-slot `ui_pending[]` table. Each pending entry
  carries a `UiMode` (blocking / async-callback / fire-and-forget) and an
  optional absolute `deadline_ms`. A 1s sweeper timer expires overdue
  entries with error code 4 "timeout".
- On response arrival the dispatcher parses the arbitrary JSON `result` with
  the new `JsonValue` tree in `json_mini.{h,c}` and pushes it onto the
  coroutine's stack as a Lua value (object→table, array→sequence, strings,
  numbers, bools, null→nil). Blocking mode resumes the coroutine via
  `lua_resume` (using a version-guarded wrapper `ui_resume`). Async-callback
  mode invokes `on_select`/`on_cancel` inside a saved Lua table. Fire-
  and-forget drops the response silently.
- On disconnect every pending coroutine is resumed with
  `nil, "ui disconnected"` so Lua doesn't deadlock.
- Write path is direct (heap-allocated up to 64 KiB per request — large
  enough for realistic menu/form payloads).
  TODO(4c): EAGAIN-aware outgoing queue with POLLOUT wait for extreme cases.
- JSON: extended `common/json_mini.{h,c}` — keeps the fixed-shape 4a frame
  recognizer and adds an arena-allocated `JsonValue` tree parser plus a
  Lua-table → JSON encoder (cycle-safe, depth 32). Cleaner than vendoring
  cJSON at this stage.

### `mango.ui.*` Lua surface
- `mango.ui.is_ready()` — non-blocking bool. True iff connected AND the
  daemon emitted the `ready` event.
- `mango.ui.ping()` — coroutine-only. Returns `true` on pong or
  `nil, err[, code]`.
- `mango.ui.menu{ items={{id,label[,icon]},...}, title?, filter?, cancellable?,
  monitor?, timeout_ms? }` — coroutine-only. Yields until user confirms
  (returns `{selected_id=..}` table) or cancels (returns `nil, msg, code`).
- `mango.ui.form{ fields={{name,label,kind[,choices][,default][,required]},...},
  title?, submit_label?, monitor?, timeout_ms? }` — coroutine-only. Yields
  until submit (returns `{values={name=val,...}}`) or cancel (`nil, msg, code`).
- `mango.ui.menu_async{ items=..., on_select=fn(result), on_cancel=fn(msg,code),
  ... }` — returns immediately; callbacks fire asynchronously.
- `mango.ui.form_async{ ... }` — same pattern.
- `mango.ui.toast{ text, level?, ttl_ms?, monitor?, position? }` — fire-and-
  forget. Returns `true` immediately; the `{"shown":true}` ack is dropped.
- `mango.ui.hud_show{ id, text, monitor?, position? }` — fire-and-forget.
  Same `id` updates in place; different ids coexist as separate surfaces.
- `mango.ui.hud_hide{ id }` — fire-and-forget.

### Patterns
- **Blocking on coroutine** (menu/form/ping) — yields the caller; requires
  `lua_isyieldable`. Returns result table on success, `nil, msg, code` on
  error. Default timeout 30s for interactive widgets, 5s for ping.
- **Fire-and-forget** (toast/hud_show/hud_hide) — returns `true` immediately;
  the daemon's ack response is silently consumed. Fast for keybind feedback.
- **Async-callback** (`*_async` variants) — non-blocking; supply `on_select`
  / `on_cancel` in the params table. Runs the callback in the main Lua
  thread under `lua_pcall`, so errors print to stderr without killing the
  compositor.

## Tier 2/3 Lua API (added in lua_plugin.h)
- `mango.timer(secs, fn [, repeat])` — schedule a callback; returns timer_id
- `mango.timer_cancel(id)` — cancel a timer by id
- `mango.get_config(key)` — read a config field at runtime
- `mango.set_config(key, value)` — mutate a config field + re-arrange if needed
- `mango.get_client_by_pid(pid)` — find client by process ID
- `mango.set_opacity(handle, fo, uo)` — per-window opacity override (pass -1 to skip)
- `mango.setenv(key, value)` — setenv(3), affects spawned children
- `mango.get_clients_by_appid(app_id)` — array of all clients matching app_id

## Key Client Fields (Lua-plugin-relevant)
- `id` (uint32_t, from generate_client_id() at map time) — compositor-stable,
  exposed read-only in Lua client tables alongside `handle`; correlates with
  `mmsg get client <id>` / IPC JSON
- `set_title` — wl_listener fed into updatetitle (there is no set_app_id
  listener upstream; see hook notes above)
- `rule_target_monitor` — char* set by on_rule's `monitor` field; read by fullscreennotify() to relocate before setfullscreen(). Freed in destroynotify.

## Key Globals
- `clients` — `wl_list` tiling order
- `fstack` — `wl_list` focus order
- `mons` — `wl_list` of monitors
- `selmon` — currently selected monitor
- `layouts[]` — `Layout` array defined in `layout/layout.h`
- `tags[]` — tag label array; count is DYNAMIC: `config.tag_num` (1..31),
  mask in global `tagmask`. Never hardcode 9; Lua side exposes
  `mango.tag_count()` and `monitor.tag_count`.

## Key Functions
- `spawn(Arg*)` — fork+exec a command; `spawn_with_pid(const char*)` (fork
  addition) returns the child pid for `mango.spawn_pid`
- `focusclient(Client*, int lift)` — focus a client
- `arrange(Monitor*, bool anim, bool from_view)` — re-tile
- `setmon(Client*, Monitor*, uint32_t tags, bool focus)` — move client to monitor/tag
- `printstatus(enum ipc_watch_type)` — emit status signal (fires Lua hook too)
- `parse_func_name(name, arg, ...)` — resolve dispatch name to `FuncType`
  (`void (*)(const Arg *)` — upstream changed from int32_t return)
- `applyrules(Client*)` — apply window rules
- `client_get_appid(c)`, `client_get_title(c)`, `client_get_pid(c)` — client helpers
