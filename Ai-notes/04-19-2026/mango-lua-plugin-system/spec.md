# mango-lua Plugin System — Full Spec

**Date:** 2026-04-19
**Author:** Claude (for Wolfe)
**Status:** Draft, awaiting approval before Phase 1 execution

---

## 1. Goals

1. **Folder-organized plugins.** `~/.config/mango/lua/plugins/<name>/init.lua` (or `plugins/<name>.lua`). Each plugin may span multiple Lua files.
2. **Hot reload on the existing config-reload hotkey.** No new key, no new dispatch — reuse `lua_fire_config_reload_hook` (already wired up and already rebuilds the Lua state from scratch).
3. **Robust window-rule control** that actually works for games launched via Steam/Proton (current symptom: games always land on leftmost monitor).
4. **Runtime display control** — select/change output mode (resolution, refresh rate) from Lua; support per-tag mode defaults.
5. **Native UI for modal pickers, HUDs, toasts, and forms** — shipped as a Rust + Iced daemon (`mango-ui`) rendering via `wlr-layer-shell`, driven from Lua via IPC.
6. **Screen arrangement** from Lua (`wlr_output_layout` — position, scale, transform, enabled).
7. **Keymode integration** — expose the modal-keybinding state that the Nix layer already knows about, so a mode picker can live in Lua.

## 2. Non-Goals

- In-compositor scene-graph overlays. All UI is drawn by the external daemon via layer-shell. Keeps the compositor simple and crash-isolates the UI.
- A plugin package manager (à la Neovim's lazy.nvim). Plugins are user-installed by copying into `~/.config/mango/lua/plugins/`.
- Sandboxing / capability restrictions between plugins. They share one `lua_State` and the full `mango.*` API.
- Windows/macOS support (Wayland-only).
- Backwards compatibility with a hypothetical older plugin API — nothing depends on this yet.

## 3. Current State Snapshot (what's already built)

Read from `src/lua_plugin.h` (1586 lines) and `src/CLAUDE.md`:

- **Hot reload works today.** `lua_fire_config_reload_hook` builds a fresh `lua_State` via `lua_load_init_script`, loads `~/.config/mango/lua/init.lua`, swaps only on success. All hooks/keybinds/timers in the old state die with `lua_close` — no per-plugin tracking needed.
- **Explicit registration APIs:** `mango.on(event, fn)`, `mango.bind("SUPER+S", fn)`, `mango.timer(sec, fn[, repeat])`.
- **Hooks fire:** `on_client_map`, `on_client_unmap`, `on_client_destroy`, `on_focus_change`, `on_status_change`, `on_rule`, `on_config_reload`.
- **`on_rule` already supports overrides** for `is_floating`, `tags`, `monitor`, `is_fullscreen`, `is_overlay`, `is_global`, `focused_opacity`, `unfocused_opacity`, `noblur`, `nofocus`. **Missing: `geom`, `float_geom`, and the re-fire behavior needed for late-appid apps.**
- **Client/monitor tables** expose the important state (`app_id`, `title`, `pid`, `tags`, `monitor`, `geom`, `float_geom`, flags). Monitor tables include `active_tags` and `client_count` but **not `current_mode`.**
- **Error isolation:** all Lua calls wrapped in `lua_pcall`. Compositor never crashes on plugin error.
- **Reentrancy guard:** `lua_in_hook` prevents hook → API → hook recursion.
- **Handle table:** 512-slot, generation-counter ABA-safe, O(1) resolve.
- **`package.path`** already appends `~/.config/mango/lua/?.lua` — does **not** include `?/init.lua`, so directory-based modules won't resolve.

What's missing to deliver goals 1–7:
- Directory listing (Lua has no portable `readdir`).
- `?/init.lua` in `package.path`.
- Pre-reload hook firing in the OLD state before teardown.
- Dedicated `on_tag_view` hook (status hook fires on everything).
- Output mode C API.
- Output layout C API.
- Keymode runtime API (needs code read).
- IPC machinery + daemon.
- Live (re-firing) window rules.
- Spawn-target correlation.

## 4. Architecture Overview

```
┌─────────────────────────────────────────────────────────────────┐
│  mango-lua compositor (C, single TU)                            │
│                                                                 │
│  ┌──────────────────────┐   ┌────────────────────────────────┐  │
│  │ mango.c event loop   │   │ lua_plugin.h                   │  │
│  │  map/unmap/fullscreen│◄──┤  hooks, keybinds, timers       │  │
│  │  applyrules          │   │  mango.* API (~40 functions)   │  │
│  │  arrange / setmon    │   │  handle table (512 slots)      │  │
│  │  parse_config reload │   │  lua_State lifecycle           │  │
│  └──────────┬───────────┘   └─────────────┬──────────────────┘  │
│             │                             │                     │
│             │                ┌────────────┴──────────────────┐  │
│             │                │ ui_client.c (new)             │  │
│             │                │  unix-socket client           │  │
│             │                │  NDJSON encode/decode         │  │
│             │                │  async request dispatch       │  │
│             │                └────────────┬──────────────────┘  │
└─────────────┼─────────────────────────────┼─────────────────────┘
              │ dwl-ipc protocol             │ /run/user/$UID/mango-ui.sock
              ▼                              ▼
       ┌──────────────┐         ┌───────────────────────────────┐
       │ mmsg (CLI)   │         │ mango-ui (Rust daemon)        │
       │  dispatch    │         │  iced + iced_layershell       │
       │  watch       │         │  widgets: menu, toast, hud,   │
       │  status      │         │           form                │
       └──────────────┘         │  one process, many surfaces   │
                                └───────────────────────────────┘
```

**Key boundaries:**
- Compositor never renders UI chrome itself. It delegates to `mango-ui` via socket.
- `mango-ui` is a long-lived daemon autostarted from `autostart.sh` (or by the compositor during `setup()` — TBD, see §12).
- Lua plugins call `mango.ui.*` — these build NDJSON frames and write them to the socket through the C client, awaiting reply via a coroutine/callback.
- If `mango-ui` isn't running, `mango.ui.*` calls return `nil, "ui daemon not available"` and plugins degrade gracefully.

## 5. Phase 1 — Plugin System Scaffolding

**Goal:** folder-organized multi-file plugins, hot-reloaded with the existing config-reload hotkey, with a pre-reload hook so plugins can clean up external resources.

### 5.1 `src/lua_plugin.h` changes

1. **Extend `package.path` in `lua_load_init_script`** (around line 1273):

    ```c
    snprintf(new_path, sizeof(new_path),
             "%s;%s/.config/mango/lua/?.lua;%s/.config/mango/lua/?/init.lua",
             old_path ? old_path : "", home, home);
    ```

2. **Add `mango.list_dir(path)`** — directory listing for plugin discovery. Uses `opendir`/`readdir`. Returns array of entry names (no `.`/`..`, no type filtering — Lua side decides). ~25 lines.

    ```c
    static int lua_api_list_dir(lua_State *LL) {
        const char *path = luaL_checkstring(LL, 1);
        DIR *d = opendir(path);
        if (!d) { lua_pushnil(LL); return 1; }
        lua_newtable(LL);
        int i = 1;
        struct dirent *e;
        while ((e = readdir(d))) {
            if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
            lua_pushstring(LL, e->d_name);
            lua_rawseti(LL, -2, i++);
        }
        closedir(d);
        return 1;
    }
    ```

3. **Add `mango.stat(path)`** — minimal `stat(2)` wrapper returning `{ is_dir = bool, is_file = bool, size = n }` or nil. Lets the default loader distinguish `plugins/foo.lua` from `plugins/foo/init.lua`. ~20 lines.

4. **Add `HOOK_BEFORE_RELOAD`** (hook id 7). Fired in the OLD state at the top of `lua_fire_config_reload_hook` **before** `lua_load_init_script` is called. Plugins register via `mango.on("on_before_reload", fn)` to do external cleanup (kill spawned processes, close sockets, unlink temp files). ~15 lines added to `lua_fire_config_reload_hook`, ~5 to the `mango.on` switch.

5. **Add `on_tag_view` hook** — fires from `view()` in `mango.c` (or `setmon` tag changes). Signature: `function(monitor_table, new_tags, old_tags)`. Preferable over reusing `on_status_change` because the latter fires on every status-line-visible change (focus, title edits, client count). ~25 lines (hook slot + fire helper + one call site).

6. **`list_dir` / `stat` registered in `lua_mango_api[]`** — 2 lines.

### 5.2 Ship a default `init.lua` (fallback loader)

Written to `/usr/share/mango/lua/init.lua.default` by meson `install_data`. If `~/.config/mango/lua/init.lua` doesn't exist at startup, `lua_load_init_script` falls back to the default.

Default content (~30 lines):

```lua
-- Default mango-lua init.lua
-- Auto-loads plugins from ~/.config/mango/lua/plugins/
--   plugins/foo.lua           → require "plugins.foo"
--   plugins/foo/init.lua      → require "plugins.foo"
-- Each plugin can return a table with optional setup()/teardown() functions.

local home = os.getenv("HOME") or ""
local plugins_dir = home .. "/.config/mango/lua/plugins"
local entries = mango.list_dir(plugins_dir) or {}

local loaded = {}
for _, name in ipairs(entries) do
    local full = plugins_dir .. "/" .. name
    local st = mango.stat(full)
    local modname
    if st and st.is_dir then
        modname = "plugins." .. name
    elseif st and st.is_file and name:match("%.lua$") then
        modname = "plugins." .. name:sub(1, -5)
    end
    if modname then
        local ok, mod_or_err = pcall(require, modname)
        if ok then
            loaded[name] = mod_or_err
            if type(mod_or_err) == "table" and type(mod_or_err.setup) == "function" then
                local ok2, err = pcall(mod_or_err.setup)
                if not ok2 then mango.log("plugin "..name.." setup failed: "..tostring(err)) end
            end
        else
            mango.log("plugin "..name.." failed: "..tostring(mod_or_err))
        end
    end
end

-- Teardown on before-reload so plugins can clean up external resources
mango.on("on_before_reload", function()
    for name, mod in pairs(loaded) do
        if type(mod) == "table" and type(mod.teardown) == "function" then
            pcall(mod.teardown)
        end
    end
end)

_G.plugins = loaded  -- introspection for `mmsg -s -d lua,_plugin_list`
```

### 5.3 Acceptance criteria

- `~/.config/mango/lua/plugins/foo/init.lua` is auto-loaded on compositor start.
- `~/.config/mango/lua/plugins/bar.lua` is auto-loaded on compositor start.
- Both can `require` sibling files (`require "plugins.foo.util"`).
- Reload hotkey kills old state cleanly; any plugin with a `teardown` runs first.
- Broken plugin prints error, other plugins still load.

**Size:** ~120 lines C + ~40 lines Lua + 2 meson lines. **1 session of work.**

## 6. Phase 2a — Spawn-PID Targeting (fixes the game problem immediately)

**Goal:** `mango.spawn_target("steam steam://...", { monitor = "HDMI-A-2", tags = {3}, fullscreen = true })` and the spawned window lands correctly, no matter when its appid gets set.

### 6.1 Why this over rules-only

Rule-based matching fails for games because appid changes after map (`steam_app_XXXXX` set by Proton after initial window mapping). Even with live rules (Phase 2b) there's a race window. PID-based targeting is deterministic: we know the exact pid we just forked, and the game process's PID tree is stable.

### 6.2 C additions

1. **`mango.proc_ancestors(pid)`** — returns array of ancestor PIDs by walking `/proc/<pid>/status` `PPid:` lines up to init. Lua can then test each against a `pending_targets` table. ~40 lines.

2. **`mango.spawn_pid(cmd)`** — same as `mango.spawn` but returns the forked pid. The current `spawn()` in mango.c discards it; we'll need a variant that captures the child pid post-fork. ~30 lines, including a new `spawn_with_pid()` C helper.

### 6.3 Lua module (shipped as `util/spawn_target.lua` included by default init.lua)

```lua
-- util/spawn_target.lua
local M = {}
local pending = {}  -- [pid] = { monitor=..., tags=..., fullscreen=..., floating=..., geom=... }

function M.spawn_target(cmd, target)
    local pid = mango.spawn_pid(cmd)
    if pid and pid > 0 then
        pending[pid] = target
        -- Expire after 30s so a failed spawn doesn't leak
        mango.timer(30, function() pending[pid] = nil end)
    end
    return pid
end

local function match_and_apply(client)
    local ancestors = mango.proc_ancestors(client.pid)
    table.insert(ancestors, 1, client.pid)
    for _, pid in ipairs(ancestors) do
        local t = pending[pid]
        if t then
            pending[pid] = nil
            if t.monitor then mango.move_to_monitor(client.handle, t.monitor) end
            if t.tags then
                local mask = 0
                for _, tag in ipairs(t.tags) do mask = mask | (1 << (tag - 1)) end
                mango.set_tags(client.handle, mask)
            end
            if t.floating ~= nil then mango.set_floating(client.handle, t.floating) end
            if t.fullscreen then mango.set_fullscreen(client.handle, true) end
            if t.geom then mango.resize(client.handle, t.geom.x, t.geom.y, t.geom.w, t.geom.h) end
            return true
        end
    end
    return false
end

mango.on("on_client_map", match_and_apply)
mango.spawn_target = M.spawn_target
return M
```

### 6.4 Usage

```lua
-- ~/.config/mango/lua/plugins/game_launcher/init.lua
mango.bind("SUPER+G", function()
    mango.spawn_target("steam steam://rungameid/570", {
        monitor = "HDMI-A-2",
        tags = {3},
        fullscreen = true,
    })
end)
```

**Size:** ~70 lines C + ~40 lines Lua. Ships independently from 2b.

## 7. Phase 2b — Live Window Rules

**Goal:** `on_rule` fires again when appid/title change, and rules can set initial geometry. Also ensures fullscreen requests respect the rule's target monitor.

### 7.1 C changes (all in `mango.c` + `lua_plugin.h`)

1. **Re-fire `on_rule` on appid_notify / title_notify.** wlroots signals: `wlr_xdg_toplevel.events.set_app_id` and `wlr_xdg_toplevel.events.set_title`. Add listener hooks that call `lua_fire_rule_hook(c)` when the new value differs from the previous one. Needs careful check: the rule's return table can indicate whether to re-fire (`{ restick = true, ... }`) to avoid churn on apps that rename constantly.

2. **Add `geom` and `float_geom` to `on_rule` return table handling** in `lua_fire_rule_hook` (after line 1186 in current lua_plugin.h):

    ```c
    lua_getfield(L, -1, "geom");
    if (lua_istable(L, -1)) {
        /* read x, y, w, h; if floating, set float_geom; else request resize via arrange */
        ...
    }
    lua_pop(L, 1);
    ```

3. **Persist rule's `monitor` on the client.** Add `char *rule_target_monitor` to the `Client` struct. On `set_fullscreen_notify`, if `rule_target_monitor` is set and the client isn't already there, `setmon()` to it before `setfullscreen()` executes geometry math.

4. **`on_rule` fire on map too** (currently fires from `applyrules()` which is called from the map path — verify timing is right). Validate by reading `mango.c` for the `applyrules` caller chain before implementing.

### 7.2 Rule DSL (Lua, ships as `util/rules.lua`)

```lua
-- util/rules.lua
local rules = {}  -- array of { match={appid=..., title=...}, action={...} }

local function matches(c, pat)
    for k, v in pairs(pat) do
        local val = c[k]
        if type(v) == "string" then
            if not val or not val:match(v) then return false end
        elseif v ~= val then
            return false
        end
    end
    return true
end

mango.on("on_rule", function(c)
    for _, r in ipairs(rules) do
        if matches(c, r.match) then
            local action = type(r.action) == "function" and r.action(c) or r.action
            return action  -- returned as override table
        end
    end
end)

local M = {}
function M.register(rule) table.insert(rules, rule) end
function M.clear() rules = {} end
return M
```

Usage:

```lua
local rules = require "util.rules"
rules.register {
    match = { appid = "^steam_app_" },  -- Lua pattern
    action = { monitor = "HDMI-A-2", tags = 0x4, is_fullscreen = true, restick = true },
}
```

### 7.3 Why both 2a and 2b

- **2a** is the hammer: you launched it, you know the pid, it goes where you say. Best for intentional launches.
- **2b** is the net: covers windows you didn't launch yourself (notifier popups, browser-spawned children, apps opened by other apps). Also covers late-appid cases when you can't use 2a.

**Size:** ~100 lines C + ~40 lines Lua.

## 8. Phase 3 — Output Mode API

**Goal:** query available modes, switch modes at runtime, per-tag mode defaults, backend for a mode-picker UI.

### 8.1 C additions (`lua_plugin.h`)

1. **Expose current mode in `lua_push_monitor`.** Read `m->wlr_output->current_mode`. Push a subtable:

    ```lua
    monitor.current_mode = { w = 3840, h = 2160, refresh_mhz = 60000 }
    ```

2. **`mango.get_output_modes(mon_name)`** — iterate `m->wlr_output->modes` (wl_list of `wlr_output_mode`), return array:

    ```lua
    {
        { w=1920, h=1080, refresh_mhz=60000, preferred=false, current=false },
        { w=2560, h=1440, refresh_mhz=144000, preferred=true, current=true },
        ...
    }
    ```

    ~40 lines.

3. **`mango.set_output_mode(mon_name, w, h, refresh_mhz)`** — find matching mode, build `wlr_output_state`, call `wlr_output_state_set_mode`, commit, trigger `arrange()`. Return `true, nil` on success or `false, err_msg`. ~60 lines, plus careful handling of commit failure (mode unsupported, display unplugged mid-call).

### 8.2 Lua usage

```lua
-- ~/.config/mango/lua/plugins/per_tag_mode/init.lua
local per_tag = {
    ["DP-1"] = {
        [3] = { w = 1920, h = 1080, refresh_mhz = 144000 },  -- tag 3: 144Hz
        [4] = { w = 3840, h = 2160, refresh_mhz = 60000 },   -- tag 4: 4K60
    },
}

mango.on("on_tag_view", function(mon, new_tags, old_tags)
    local config = per_tag[mon.name]
    if not config then return end
    -- First bit set in new_tags = active tag number
    local bit = 1
    while bit <= 32 do
        if (new_tags & (1 << (bit - 1))) ~= 0 then
            local m = config[bit]
            if m then mango.set_output_mode(mon.name, m.w, m.h, m.refresh_mhz) end
            break
        end
        bit = bit + 1
    end
end)
```

**Size:** ~110 lines C + small Lua plugin example.

## 9. Phase 4 — mango-ui Daemon + IPC

**Goal:** native-looking modal pickers, toasts, HUDs, forms. Shipped as a Rust + Iced daemon.

### 9.1 Repo layout

```
mango-lua/
├── src/                    # existing compositor
├── ui/                     # NEW — Rust crate
│   ├── Cargo.toml
│   ├── src/
│   │   ├── main.rs         # daemon entry, socket listener
│   │   ├── ipc.rs          # NDJSON protocol types + (de)serialization
│   │   ├── widgets/
│   │   │   ├── menu.rs     # dmenu-style picker
│   │   │   ├── toast.rs    # transient notification
│   │   │   ├── hud.rs      # pinned indicator (key-mode, etc.)
│   │   │   └── form.rs     # multi-field input
│   │   ├── app.rs          # Iced Application trait impl, message routing
│   │   └── session.rs      # per-request session state, keyboard grab
│   └── README.md
├── meson.build             # unchanged; Rust not built via meson
└── install-lua-session.sh  # builds ui/ via cargo and installs binary
```

### 9.2 IPC protocol

- **Transport:** unix socket at `${XDG_RUNTIME_DIR:-/run/user/$UID}/mango-ui.sock`.
- **Framing:** NDJSON. One JSON object per line, UTF-8. Max frame 1 MiB.
- **Direction:** full-duplex. Compositor/Lua sends *requests*; daemon sends *responses* and unsolicited *events*.
- **Request fields:** `{ "id": int, "kind": string, "params": {...} }`
- **Response fields:** `{ "id": int, "result": {...} }` or `{ "id": int, "error": { "code": int, "message": str } }`
- **Event fields:** `{ "event": str, "data": {...} }` (no id)
- **Versioning:** first message on a new connection is `{"kind":"hello","version":1}` → daemon replies `{"id":0,"result":{"version":1,"supported_kinds":[...]}}`. Future versions negotiate.

#### 9.2.1 Request kinds

| `kind` | params | result |
|---|---|---|
| `menu` | `{ title?, items: [{ id, label, icon? }], filter?, cancellable? }` | `{ selected_id }` or `{ cancelled: true }` |
| `toast` | `{ text, level?: "info"|"warn"|"err", ttl_ms?: 2000, monitor?, position?: "top_right" }` | `{ shown: true }` |
| `hud_show` | `{ id: str, text, monitor?, position? }` | `{ shown: true }` |
| `hud_hide` | `{ id: str }` | `{ hidden: true }` |
| `form` | `{ title?, fields: [{ name, label, kind: "text"|"number"|"bool"|"choice", choices?, default? }], submit_label? }` | `{ values: { name: value } }` or `{ cancelled: true }` |
| `ping` | `{}` | `{ pong: true }` |

#### 9.2.2 Events (daemon → compositor)

| `event` | data |
|---|---|
| `shutdown` | `{}` — daemon is about to exit |
| `ready` | `{ version, pid }` — sent once on connect |

### 9.3 Keyboard handling

`iced_layershell` supports `keyboard_interactivity: exclusive` — the modal grabs keyboard while visible. Compositor keybinds won't fire. Modal handles Escape internally to cancel. For HUDs/toasts, use `keyboard_interactivity: none` so they're non-interactive overlays.

### 9.4 Compositor-side client (`src/ui_client.h` + socket C code)

Async state machine:
1. On `lua_plugin_init`: attempt `connect(/run/user/$UID/mango-ui.sock)`. If ENOENT/ECONNREFUSED, stash `ui_socket_fd = -1` and retry lazily.
2. Hook socket fd into `wl_event_loop_add_fd` for read events.
3. `mango.ui.menu{...}` (Lua) → C layer JSON-encodes the request, writes to socket, stores the Lua callback keyed by request id, **yields the calling coroutine**. (The init path isn't a coroutine, but interactive callers — keybind handlers — can be.) For non-coroutine callers, offer `mango.ui.menu_async{..., on_select = fn, on_cancel = fn}`.
4. On read-ready: parse NDJSON frames, look up by id, resume coroutine / invoke callback.

Size: ~250 lines C for the client.

### 9.5 Lua API (bindings in `lua_plugin.h`)

```lua
-- Blocking from a coroutine (keybind handler, timer callback)
local choice = mango.ui.menu {
    title = "Output mode — DP-1",
    items = {
        { id = "1080p144", label = "1920×1080 @ 144Hz" },
        { id = "1440p144", label = "2560×1440 @ 144Hz" },
        { id = "4k60",     label = "3840×2160 @ 60Hz"  },
    },
    cancellable = true,
}

-- Non-blocking
mango.ui.toast { text = "Mode set to 1440p@144", ttl_ms = 1500 }
mango.ui.hud_show { id = "keymode", text = "NORMAL" }
```

Each `mango.ui.*` call returns `(result_table | nil, err_msg)`.

### 9.6 Daemon lifecycle

- Installed at `/usr/local/bin/mango-ui` by `install-lua-session.sh`.
- Autostarted by user's `autostart.sh` (`mango-ui &`) or — optionally — by compositor in `setup()` if the socket is absent and the binary is found in `$PATH`. Lean: autostart via user config, don't spawn from compositor (keeps lifecycle explicit).
- Reconnects on daemon restart: Lua client periodically retries connect if `ui_socket_fd == -1` (say, every 2s via `mango.timer`).
- Daemon state is fully ephemeral — no persistence needed. Plugins re-request HUDs on compositor reload if desired (register in `setup()`).

**Size:** ~500 lines initial Rust + ~250 lines C client + ~100 lines Lua bindings.

## 10. Phase 5 — Output Layout + Keymode

### 10.1 Output layout (`wlr_output_layout`)

New C APIs (~120 lines):
- `mango.set_output_position(name, x, y)`
- `mango.set_output_scale(name, scale)`
- `mango.set_output_transform(name, "normal"|"90"|"180"|"270"|"flipped"|"flipped_90"|...)`
- `mango.set_output_enabled(name, bool)`
- `mango.get_output_layout()` → array of `{ name, x, y, w, h, scale, transform, enabled }`

All wrap `wlr_output_state` + `wlr_output_commit_state`, then `wlr_output_layout_add`/`add_auto` as appropriate. Commit failures reported back.

### 10.2 Keymode integration

Pre-work: read `src/config/parse_config.h` and whatever C side supports keymode (from commit `b63e93f feat(nix): add keymode support for modal keybindings`). If runtime state exists:
- `mango.get_keymode()` → current mode name
- `mango.set_keymode(name)` → set mode, fire `on_keymode_change` hook
- `on_keymode_change(new_name, old_name)` hook

Typical plugin usage:
```lua
mango.on("on_keymode_change", function(new, old)
    mango.ui.hud_show { id = "keymode", text = new:upper() }
end)
```

**Size:** depends on keymode C shape. Budget 80–150 lines C.

## 11. Consolidated Lua API Additions

New functions (grouped by phase):

```lua
-- Phase 1
mango.list_dir(path) → { name, ... }  -- or nil
mango.stat(path)     → { is_dir, is_file, size } | nil
mango.on("on_before_reload", fn)
mango.on("on_tag_view", fn)  -- fn(monitor, new_tags, old_tags)

-- Phase 2a
mango.spawn_pid(cmd)         → pid | nil
mango.proc_ancestors(pid)    → { pid, ... }
mango.spawn_target(cmd, tgt) → pid | nil  -- Lua helper in util/spawn_target.lua

-- Phase 2b
-- Extended on_rule return table: { geom = {x,y,w,h}, float_geom = {...}, restick = bool }

-- Phase 3
mango.get_output_modes(name) → { { w, h, refresh_mhz, preferred, current }, ... }
mango.set_output_mode(name, w, h, refresh_mhz) → ok, err
-- monitor tables now include .current_mode = { w, h, refresh_mhz }

-- Phase 4
mango.ui.menu{...}    → { selected_id } | { cancelled }
mango.ui.toast{...}
mango.ui.hud_show{id, ...}
mango.ui.hud_hide{id}
mango.ui.form{...}    → { values } | { cancelled }
mango.ui.ping()       → bool  -- is daemon alive

-- Phase 5
mango.set_output_position(name, x, y)
mango.set_output_scale(name, scale)
mango.set_output_transform(name, str)
mango.set_output_enabled(name, bool)
mango.get_output_layout() → { ... }
mango.get_keymode() → name | nil
mango.set_keymode(name)
mango.on("on_keymode_change", fn)
```

## 12. File-level Change List

### New files

| File | Phase | Purpose |
|---|---|---|
| `Ai-notes/04-19-2026/mango-lua-plugin-system/spec.md` | — | this doc |
| `assets/init.lua.default` | 1 | ships as `/usr/share/mango/lua/init.lua.default` |
| `assets/util/spawn_target.lua` | 2a | shipped Lua helper |
| `assets/util/rules.lua` | 2b | shipped Lua helper |
| `src/ui_client.h` | 4 | compositor-side socket client |
| `ui/Cargo.toml` | 4 | Rust daemon |
| `ui/src/main.rs` | 4 | daemon entry |
| `ui/src/ipc.rs` | 4 | NDJSON protocol types |
| `ui/src/app.rs` | 4 | Iced Application |
| `ui/src/widgets/menu.rs` | 4 | picker widget |
| `ui/src/widgets/toast.rs` | 4 | toast widget |
| `ui/src/widgets/hud.rs` | 4 | HUD widget |
| `ui/src/widgets/form.rs` | 4 | form widget |
| `ui/src/session.rs` | 4 | layer-shell session management |

### Modified files

| File | Phases | Changes |
|---|---|---|
| `src/lua_plugin.h` | 1, 2a, 2b, 3, 4, 5 | new hooks, new APIs, UI bindings (~700 added lines total) |
| `src/mango.c` | 1, 2b, 3, 5 | call sites for `on_tag_view`, appid/title listeners for rule re-fire, `Client.rule_target_monitor` field, fullscreen-request monitor honor, output-mode/layout commits, ui_client hookup |
| `meson.build` | 1, 4 | install `assets/init.lua.default` and `assets/util/*.lua` to `/usr/share/mango/lua/` |
| `install-lua-session.sh` | 4 | `cargo build --release --manifest-path ui/Cargo.toml` + install `target/release/mango-ui` to `/usr/local/bin/` |
| `CLAUDE.md` (root) | all | document plugin system + mango-ui architecture |
| `src/CLAUDE.md` | all | document new hooks, ui_client.h, new mango.* APIs |

## 13. Testing Plan

Manual (no automated harness exists):

**Phase 1:**
- `plugins/hello/init.lua` that returns `{ setup = function() mango.log("hello") end }` — confirm log line on start.
- `plugins/broken.lua` with syntax error — confirm other plugins still load.
- Reload hotkey — confirm `teardown` fires, new state loads, old timers are gone.
- Multi-file: `plugins/foo/init.lua` `require "plugins.foo.util"` — confirm resolution.

**Phase 2a:**
- `mango.spawn_target("foot", { monitor = "HDMI-A-2" })` — confirm foot lands on HDMI-A-2.
- Steam → game launch via `spawn_target` — confirm game lands on target.

**Phase 2b:**
- Rule for `appid = "^firefox$"` setting `monitor = "DP-2"` — confirm Firefox windows land there even when spawned from terminal.

**Phase 3:**
- `mango.get_output_modes("DP-1")` returns sane list.
- `mango.set_output_mode("DP-1", 1920, 1080, 144000)` actually switches refresh rate (measure with `glxgears -vsync` or similar).
- Per-tag plugin switches refresh on tag flip.

**Phase 4:**
- `mango-ui` starts, creates socket.
- `mango.ui.menu{...}` from a keybind shows a modal, returns selection.
- Daemon killed mid-session, compositor reconnects on next call (or reports graceful error).

**Phase 5:**
- `mango.set_output_position("HDMI-A-2", 1920, 0)` actually moves the output.
- Keymode change fires hook (once keymode reading is done).

## 14. Open Questions (blocking nothing, but worth hashing out)

1. **`on_rule` restick semantic** — should re-fire be opt-in per-rule (`restick = true`), opt-in globally (a `mango.set_rule_restick(true)`), or always on? **My default: opt-in per-rule.**
2. **mango-ui autostart** — user-controlled via `autostart.sh` or compositor-controlled from `setup()`? **My default: user-controlled.** Simpler, explicit, matches waybar/swaync convention.
3. **Coroutine sugar** — `mango.ui.menu` blocks from a coroutine. Should non-coroutine callers get an error, or an auto-wrapped async variant? **My default: auto-wrap — detect `lua_iscoroutine` and dispatch accordingly. Saves plugin authors from thinking about it.**
4. **Rule DSL pattern language** — Lua patterns (`%w+`), glob-style (`steam_app_*`), or regex via pcre (already a mango dep)? **My default: Lua patterns.** Consistent with the rest of Lua, no new dep surface.
5. **IPC socket auth** — currently relies on unix-socket filesystem permissions (0700 dir). Sufficient? **My default: yes.** No cross-user scenarios here.
6. **HOOK_BEFORE_RELOAD** fires in the old state — what if it schedules a `mango.timer` that fires after the state closes? **My default: document that timers scheduled in `on_before_reload` are immediately discarded. Users should do synchronous cleanup only.**
7. **Prebuilt `mango-ui`?** Ship binary in releases or force-build? **My default: force-build for now. Add prebuilds when the project has users.**

## 15. Validation Work Before Phase 2b

Things to check by reading `src/mango.c` before writing Phase 2b code:

- [ ] When does `applyrules()` fire relative to initial map/geometry calc? If *after* placement, initial-geometry rule overrides work; if *before*, we need to save them and re-apply.
- [ ] What's the `wlr_xdg_toplevel.events.set_app_id` listener currently? Is `c->app_id` cached or fetched fresh each time? (For deciding where to inject the re-fire.)
- [ ] `set_fullscreen_notify` path — is it safe to call `setmon()` inside? Or does that re-enter `applyrules`? (Reentrancy guard likely handles this, but verify.)
- [ ] Does `arrange()` after `setmon()` get called automatically, or do we need to call it? (Probably yes given existing rule code does it.)

## 16. Execution Order

1. Write spec (this file). **Done.**
2. Push summary to `vlt thread` for durable memory across sessions.
3. Start Phase 1. Single commit, one review cycle.
4. Phase 2a (fixes user's immediate game-spawn problem).
5. Phase 3 (enables display-mode picker backend).
6. Phase 2b + validation read.
7. Phase 4 (biggest single phase — Rust + IPC). Split into 4a (protocol + C client + stub daemon answering `ping`) and 4b (widgets) if it's too much.
8. Phase 5 (output layout + keymode).

Each phase leaves the compositor in a working state — no half-finished features. CLAUDE.md updates go in the same commit as the code they document.

---

*End of spec. ~1.1k lines of estimated new/changed code across all phases. Primary risk: `iced_layershell` feature coverage at Phase 4 (verify with a 1-day spike before committing). Secondary risk: Phase 2b timing assumptions — validated by the reads in §15 before writing code.*
