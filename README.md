# mango-lua

**mango-lua** is a fork of [MangoWC](https://github.com/mangowm/mango) — a wlroots/scenefx-based Wayland compositor descended from dwl — that adds a **Lua plugin system** for scripting compositor behavior at runtime.

It installs alongside the original `mango` as a separate Wayland session (`mango-lua.desktop`) and reads the same `~/.config/mango/config.conf`. Both can coexist without conflict.

> ⚠️ **Provided as-is, and may not be up to date with the upstream.** This is a
> personal fork tracking [MangoWC](https://github.com/mangowm/mango); it is not
> an official MangoWC project and carries no guarantee of being synced with
> upstream changes. Use at your own risk.

---

## What's new vs upstream

### Lua plugin system
- User script loaded from `~/.config/mango/lua/init.lua` (hot-reloadable via `mmsg -s -d reload_config`)
- **Hook API** — react to window map/unmap/focus/destroy, config reload, status updates, keybindings
- **Rule API** (`on_rule`) — dynamic window placement: override monitor, tags, floating state, geometry per client based on arbitrary Lua logic
- **IPC bridge** — call any Lua global from a shell: `mmsg -s -d lua,<fn>[,arg1,arg2,...]`
- **Timer system** — `mango.timer(secs, fn [, repeat])` backed by the compositor's event loop
- **Session save/restore** — `SUPER+F2` saves, `SUPER+F3` restores; windows go to the correct monitor and tag
- **Plugin loader** — drop `.lua` files into `~/.config/mango/lua/plugins/` for auto-loading with lifecycle hooks (`setup` / `teardown`)

### mango-ui companion daemon
A Rust daemon (`mango-ui`) provides native Wayland UI widgets callable from Lua:
- `mango.ui.menu{...}` — interactive picker, blocks the Lua coroutine until the user selects
- `mango.ui.form{...}` — multi-field dialog
- `mango.ui.toast{...}` — fire-and-forget notification overlay
- `mango.ui.hud_show{...}` / `mango.ui.hud_hide{...}` — persistent HUD overlays keyed by id

All `mango.ui.*` calls degrade gracefully when the daemon isn't running.

### Bundled plugins (`assets/plugins/`)
- **`per_tag_mode`** — switch monitor resolution/refresh rate per tag (e.g. 1080p144 on a gaming tag, 4K60 on a desktop tag)

---

## Build

Same dependencies as upstream MangoWC, plus **LuaJIT** (preferred) or **Lua 5.4**:

```bash
# Arch / CachyOS
yay -S luajit

# Build
meson setup build
ninja -C build

# Install as a parallel Wayland session (does NOT replace /usr/bin/mango)
sudo ./install-lua-session.sh
# → /usr/local/bin/mango-lua
# → /usr/share/wayland-sessions/mango-lua.desktop
```

The Lua plugin system is auto-detected at build time (`-DLUA_PLUGIN` is added automatically when LuaJIT or Lua 5.4 is found). If neither is present the build falls back to unmodified upstream behavior.

To build the `mango-ui` companion daemon (optional):

```bash
cd ui && cargo build --release
sudo install -Dm755 target/release/mango-ui /usr/local/bin/mango-ui
```

---

## Quick start

```bash
# Copy the default init.lua (plugin auto-loader)
mkdir -p ~/.config/mango/lua/plugins
cp assets/init.lua.default ~/.config/mango/lua/init.lua

# Set up autostart (starts mango-ui if installed; add your own entries below)
cp assets/autostart.sh.example ~/.config/mango/autostart.sh
chmod +x ~/.config/mango/autostart.sh
```

Log in via the **mango-lua** session in your display manager.

---

## Lua API

### Hooks

```lua
mango.on("on_rule",           function(c) ... end)  -- dynamic window rules (return overrides table or nil)
mango.on("on_client_map",     function(c) ... end)  -- window appears on screen
mango.on("on_client_unmap",   function(c) ... end)  -- window hidden
mango.on("on_client_destroy", function(appid, title, pid) ... end)
mango.on("on_focus_change",   function(c, prev) ... end)
mango.on("on_config_reload",  function() ... end)
mango.on("on_before_reload",  function() ... end)   -- teardown before Lua state is rebuilt
mango.on("on_status_update",  function() ... end)
```

### Window rule hook

Return a table from `on_rule` to override placement; return `nil` to fall through to the next rule:

```lua
mango.on("on_rule", function(c)
    if c.app_id == "kitty" then
        return {
            tags    = 2,            -- tag bitmask (bit 1 = tag 1, bit 2 = tag 2, ...)
            monitor = "DP-1",       -- monitor name as reported by mango
            is_floating = false,
        }
    end
    if c.app_id == "org.kde.dolphin" then
        return { tags = 4, monitor = "DP-2", is_floating = true,
                 float_x = 100, float_y = 100, float_w = 1200, float_h = 800 }
    end
end)
```

### Client fields available in hooks

| Field | Type | Description |
|---|---|---|
| `c.handle` | int | Stable client handle (pass to API calls) |
| `c.app_id` | string | XDG app_id or X11 class |
| `c.title` | string | Window title |
| `c.pid` | int | Process ID |
| `c.monitor` | string | Current monitor name |
| `c.tags` | int | Current tag bitmask |
| `c.is_floating` | bool | Floating state |
| `c.stack_index` | int | Stacking position (< 0 means not yet mapped) |

### Runtime API

```lua
-- Window management
mango.move_to_monitor(handle, "DP-2")
mango.set_tags(handle, bitmask)
mango.focus(handle)
mango.set_opacity(handle, focused_opacity, unfocused_opacity)  -- -1 to skip either

-- Process / spawn
mango.spawn(cmd)                        -- fork+exec, no return value
mango.spawn_pid(cmd)                    -- fork+exec, returns child PID
mango.proc_ancestors(pid)               -- walks /proc PPid chain, returns list of PIDs

-- Client queries
mango.get_clients_by_appid("kitty")    -- array of client tables
mango.get_client_by_pid(pid)           -- single client table or nil

-- Config
mango.get_config("border_width")
mango.set_config("border_width", "2")  -- hot-applies the config change

-- Timers
local id = mango.timer(secs, fn)        -- one-shot
local id = mango.timer(secs, fn, true)  -- repeating
mango.timer_cancel(id)

-- Output / monitor
mango.get_output_modes("DP-1")          -- list of {w,h,refresh_mhz} tables
mango.set_output_mode("DP-1", {w=1920, h=1080, refresh_mhz=144000})

-- Filesystem helpers
mango.list_dir(path)                    -- array of entry names
mango.stat(path)                        -- {is_file, is_dir, size} or nil

-- Misc
mango.log("message")                    -- prints to compositor log (stderr)
mango.setenv("VAR", "value")            -- sets env for future spawned children
mango.view_tag(monitor_name, bitmask)   -- switch a monitor to view a tag
```

### IPC from shell

```bash
# Invoke a Lua global (args are passed as strings)
build/mmsg -s -d lua,<function_name>[,arg1,arg2,...]

# Hot-reload init.lua (runs on_before_reload then re-sources the file)
build/mmsg -s -d reload_config
```

> **Use the fork's `build/mmsg`**, not `/usr/bin/mmsg`. The system binary is upstream mangowm and speaks an incompatible IPC protocol.

---

## Session save / restore

Built-in session persistence, wired to `SUPER+F2` (save) and `SUPER+F3` (restore) by default:

- **`SUPER+F2`** — saves current window layout to `~/.config/mango/session.json`
- **`SUPER+F3`** — spawns windows from the session file and places them on the correct monitor + tag
- Rotating backups (`session-bak-<timestamp>.json`, up to 8 kept, max 1 per 30 min) guard against accidental overwrites
- Autosave fires every 5 minutes but is **disarmed** until the first manual `SUPER+F2` save, preventing a bad restore from overwriting a good session
- Outcome verification: after each window maps, the restore system compares actual placement against the stored entry and force-corrects any mismatch

---

## Architecture notes for contributors

See [`src/CLAUDE.md`](src/CLAUDE.md) and [`CLAUDE.md`](CLAUDE.md) for the architectural constraints that keep this composable with upstream:

- **Single translation unit** — all `src/*.h` are `#include`d into `src/mango.c`. Never add `.c` files under `src/`.
- **Lua changes gated by `#ifdef LUA_PLUGIN`** — upstream builds are unaffected when Lua isn't found.
- **Binary identity** — installs as `mango-lua`, not `mango`; no upstream files are clobbered.

---

## Upstream

This fork tracks **MangoWC** by [DreamMaoMao](https://github.com/mangowm/mango). All compositor-level behavior, the config format, keybinding system, layout algorithms, and scenefx integration come from upstream. For the full feature list, config reference, and keybinding defaults see the [upstream README](https://github.com/mangowm/mango) and [docs](https://mangowm.github.io/).

License: MIT (see [LICENSE](LICENSE))
