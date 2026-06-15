# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this repo is

`mango-lua` is a fork of [MangoWC](https://github.com/mangowm/mango) (a wlroots/scenefx-based Wayland compositor descended from dwl) that adds a **Lua plugin system**. The fork is meant to coexist with upstream: built binary installs as `mango-lua` (not `mango`), registered as a separate session.

Upstream compositor docs live in `docs/` and https://mangowm.github.io/ — treat them as authoritative for compositor-level behavior. The Lua layer is the novel work here.

## Build / run

```bash
# One-time setup (either dir name works; build-lua is the convention)
meson setup build

# Incremental build
ninja -C build

# Build with Lua disabled (for regression-testing against upstream behavior)
# Drop luajit/lua-5.4 from the env, or edit meson.build's lua deps to required:false
# — the `-DLUA_PLUGIN` flag is auto-added only when Lua is found.

# Format (clang-format, in-place, per .clang-format)
./format.sh

# Install the fork as a parallel Wayland session (does NOT replace /usr/bin/mango)
sudo ./install-lua-session.sh    # requires build/mango to exist first
# → /usr/local/bin/mango-lua + /usr/share/wayland-sessions/mango-lua.desktop

# AddressSanitizer build
meson setup build -Dasan=true
```

There are no automated tests; validation is manual — run the compositor (nested via `WAYLAND_DISPLAY` or from a TTY) and exercise the feature.

**IPC from a running compositor:** `mmsg` (built alongside `mango`) speaks the dwl-ipc protocol. `mmsg -g` / `-w` / `-s -d <cmd>,...` — see `docs/ipc.md`. The Lua layer extends this: `mmsg -s -d lua,<global_fn_name>[,arg,...]` invokes a Lua global in the live compositor.

## Architecture — the non-obvious parts

### Single translation unit
Everything under `src/` except two files is included directly into `src/mango.c` via `#include`. The build only compiles:
- `src/mango.c`
- `src/common/util.c`
- `src/ext-protocol/wlr_ext_workspace_v1.c`

**Consequence:** do not add new `.c` files under `src/` — use `.h` only and `#include` from `mango.c`. Static globals declared in `mango.c` (`clients`, `fstack`, `mons`, `selmon`, `layouts[]`, etc.) are referenced directly by name from every included header. Include order in `mango.c` matters — see `src/CLAUDE.md` for the canonical order, especially the constraint that `lua_plugin.h` must be included **last** (after all globals), but the `static lua_State *L;` forward-decl must appear **before** `ext-protocol/all.h` so `dwl-ipc.h` can reach it.

### Lua plugin surface (`src/lua_plugin.h`)
- Gated behind `-DLUA_PLUGIN`, set automatically by meson when `luajit` (preferred) or `lua-5.4` is found.
- Init in `setup()`, shutdown in `cleanup()`. User script loaded from `~/.config/mango/lua/init.lua`.
- **Client handles**: 512-slot fixed array with generation counters (ABA-safe, O(1)). `lua_handle_free(c)` must be called in `destroynotify()` before the `Client*` is freed, or Lua will hold dangling pointers.
- **Reentrancy guard** (`lua_in_hook`) prevents recursion when Lua hooks call compositor APIs that fire hooks themselves (e.g., focus → on_focus_change).
- **All Lua calls go through `lua_pcall`** — errors print to stderr, never propagate into the compositor. Preserve this discipline when adding new bindings.
- Timer system: `wl_event_loop`-backed, 16 slots, IDs 1-based.

Hook call sites, runtime API (`mango.*`), and the set of arguments each hook receives are enumerated in `src/CLAUDE.md` — read that before adding new hooks or bindings.

### Configuration layers
Three overlapping mechanisms; keep them in mind when changing config behavior:
1. **`config.conf`** — parsed by `src/config/parse_config.h`, hot-reloadable (fires `lua_fire_config_reload_hook()`).
2. **Lua `init.lua`** — can override via `mango.set_config(key, value)` at runtime.
3. **Nix modules** (`nix/hm-modules.nix`, `nix/nixos-modules.nix`) — generate `config.conf` declaratively; recent commits added build-time validation and a keymode/modal-binding system. When changing config schema, update the Nix module so declarative users don't silently break.

### IPC → Lua bridge
`mmsg` → dwl-ipc protocol → `src/ext-protocol/dwl-ipc.h` → dispatches `lua,<fn>` to `lua_State *L`. This is why `lua_plugin.h`'s `L` forward-decl has to come before `ext-protocol/all.h` in `mango.c`.

## Fork hygiene

- Keep changes isolated to the Lua plugin and its call sites where possible, so upstream merges stay tractable.
- Binary installs as `mango-lua`, desktop entry is `mango-lua.desktop` — do not clobber `/usr/bin/mango` or `mango.desktop`.
- Both sessions read `~/.config/mango/config.conf`; only `mango-lua` loads `~/.config/mango/lua/init.lua`.
