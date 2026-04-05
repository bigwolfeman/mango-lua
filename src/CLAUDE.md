# MangoWC src/ — Architecture Notes

## Single Translation Unit Pattern
ALL .h files under src/ are `#include`d directly into `mango.c`. There is NO
separate compilation of these headers. Never create .c files here — use .h only.
The build system only compiles `src/mango.c` (plus `common/util.c` and
`ext-protocol/wlr_ext_workspace_v1.c` for separate reasons).

## Include order in mango.c
1. System headers (wlr, wayland, xkb, etc.)
2. `common/util.h`
3. Optional: `lua.h / lauxlib.h / lualib.h` (ifdef LUA_PLUGIN)
4. Macros, enums, struct declarations (Client, Monitor, Layout, Pertag...)
5. Static global variables (`clients`, `fstack`, `mons`, `selmon`, etc.)
6. `client/client.h` — client helper inline functions
7. `config/preset.h`, `config/parse_config.h`
8. `Pertag` struct definition (between client.h and parse_config.h)
9. `animation/*.h`, `dispatch/bind_define.h`
10. **`#ifdef LUA_PLUGIN` forward-decl of `static lua_State *L;`** — must be BEFORE ext-protocol/all.h so dwl-ipc.h can reference it
11. `ext-protocol/all.h`
12. `fetch/fetch.h`, `layout/*.h`
13. `lua_plugin.h` (ifdef LUA_PLUGIN) — must come LAST after all globals are defined

## Lua Plugin (lua_plugin.h)
- `lua_plugin_init()` called at end of `setup()`
- `lua_plugin_shutdown()` called at start of `cleanup()`
- Hook call sites:
  - `mapnotify()` → `lua_fire_hook(HOOK_CLIENT_MAP, c)`
  - `unmapnotify()` → `lua_fire_hook(HOOK_CLIENT_UNMAP, c)`
  - `destroynotify()` → `lua_fire_destroy_hook(appid, title, pid)` + `lua_handle_free(c)`
  - `focusclient()` → `lua_fire_focus_hook(c, last_focus_client)`
  - `printstatus()` → `lua_fire_hook_status()`
  - `keybinding()` → `lua_check_keybinding(mods, sym)` returns 1 if consumed
  - `applyrules()` → `lua_fire_rule_hook(c)` (Tier 1)
  - config reload → `lua_fire_config_reload_hook()` (Tier 1)
- Handle table: fixed 512-slot array mapping uint64 → Client*. Invalidated in destroynotify.
- Timer system: LUA_TIMER_MAX (16) slots, wl_event_loop-based. IDs are 1-based.
- IPC->Lua bridge: `mmsg -s -d lua,<global_fn_name>[,arg2,...]` calls a Lua global
- All Lua calls use `lua_pcall` — errors go to stderr, never crash compositor.
- User script: `~/.config/mango/lua/init.lua`
- Build: `luajit` preferred, falls back to `lua-5.4`. Enabled with `-DLUA_PLUGIN`.

## Tier 2/3 Lua API (added in lua_plugin.h)
- `mango.timer(secs, fn [, repeat])` — schedule a callback; returns timer_id
- `mango.timer_cancel(id)` — cancel a timer by id
- `mango.get_config(key)` — read a config field at runtime
- `mango.set_config(key, value)` — mutate a config field + re-arrange if needed
- `mango.get_client_by_pid(pid)` — find client by process ID
- `mango.set_opacity(handle, fo, uo)` — per-window opacity override (pass -1 to skip)
- `mango.setenv(key, value)` — setenv(3), affects spawned children
- `mango.get_clients_by_appid(app_id)` — array of all clients matching app_id

## Key Globals
- `clients` — `wl_list` tiling order
- `fstack` — `wl_list` focus order
- `mons` — `wl_list` of monitors
- `selmon` — currently selected monitor
- `layouts[]` — `Layout` array defined in `layout/layout.h`
- `tags[]` — tag array from config (LENGTH(tags) = number of tags)

## Key Functions
- `spawn(Arg*)` — fork+exec a command
- `focusclient(Client*, int lift)` — focus a client
- `arrange(Monitor*, bool anim, bool from_view)` — re-tile
- `setmon(Client*, Monitor*, uint32_t tags, bool focus)` — move client to monitor/tag
- `printstatus()` — emit status signal (fires Lua hook too)
- `parse_func_name(name, arg, ...)` — resolve dispatch command name to function ptr
- `applyrules(Client*)` — apply window rules
- `client_get_appid(c)`, `client_get_title(c)`, `client_get_pid(c)` — client helpers
