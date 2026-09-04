# CLAUDE.md

Guidance for Claude Code working in this repository.
Last updated: 2026-09-04 (feature `001-scriptable-decorations`).

## What this repo is

`mango-lua` is a fork of [MangoWC](https://github.com/mangowm/mango), a
wlroots/scenefx Wayland compositor descended from dwl, that adds a **Lua plugin
system**. The fork was rebuilt on upstream 0.15.6 (socket-IPC era) in August 2026.
The pre-rebase fork (0.12-era, dwl-ipc) is preserved at tag
`pre-upstream-rebase-lua` and on branch `plan/upstream-rebase-ipc`. **Do not read
those for current architecture** — they are 430 commits behind and describe a
different IPC layer, a different wlroots version, and a different file layout.

The built binary installs as `mango-lua`, registered as a session separate from
upstream's `mango`. Both read `~/.config/mango/config.conf`; only `mango-lua` loads
`~/.config/mango/lua/init.lua`.

## SAFETY: this compositor is the developer's daily driver

The running desktop session is `mango-lua` from `/usr/local/bin/mango-lua`.

- **Never run `install-lua-session.sh`.** It is intentionally non-executable.
  Running it, or invoking it via `bash`, overwrites the binary running the session.
- Never write to `/usr/local/bin` or `/usr/share/wayland-sessions`.
- Never launch a compositor build against the host's `wayland-0`.
- All runtime testing happens in the libvirt guest `cachyos`, over SSH, started by
  the developer.

Building inside the repository is safe and touches nothing installed.

## Build

```bash
meson setup build && ninja -C build
./format.sh                       # clang-format in place, per .clang-format
./build/mango -c FILE -p          # validate a config without running
meson setup build-asan -Dasan=true
```

Options: `-Dxwayland=enabled|disabled`, `-Dlua_plugin=auto|enabled|disabled`,
`-Dasan=true`.

**There is no automated test suite.** No `test/` directory, no meson `test()`
targets. Validation is manual, in the guest. Treat "verified" as meaning observed,
and say what was not observed.

## Architecture

**Four translation units**, not one:
`src/mango.c`, `src/common/util.c`, `src/common/json_mini.c`,
`src/draw/text-node.c`.

Everything else under `src/` is a `.h` `#include`d directly into `mango.c` and can
reach its statics (`clients`, `fstack`, `mons`, `selmon`, `layouts[]`). A separately
compiled `.c` **cannot**, including not being able to see `lua_State *L`. Pick the
form deliberately: `src/draw/` is the established home for self-contained drawing
code that compiles on its own.

Include order in `mango.c` matters; `src/CLAUDE.md` documents it. Note that
`src/CLAUDE.md`'s opening claim about which files compile is **stale**: it names
`ext-protocol/wlr_ext_workspace_v1.c`, which does not exist here, and omits
`src/draw/text-node.c`, which does compile.

Key subsystems: `src/ipc/ipc.h` (AF_UNIX socket IPC, and the `mmsg dispatch lua,<fn>`
bridge), `src/lua_plugin.h` (the `mango.*` Lua surface), `src/ui_client.h`
(`mango.ui.*`, talks to the `mango-ui` daemon), `src/animation/` (per-frame driver,
baked cubic-bezier easing), `src/draw/text-node.c` (Cairo into a `wlr_buffer` on a
scene node).

## Working here

- Prefer new translation units under `src/draw/` or new headers under a feature
  directory over growing `mango.c`, so upstream rebases conflict at named call
  sites rather than inside the main file.
- The Lua layer must never crash the compositor. Every call into Lua goes through
  `lua_pcall`; errors go to stderr.
- Config schema changes need matching documentation in `docs/` and an example in
  `assets/config.conf`. The Nix module declares no keys (`settings` is free-form),
  so new keys flow through without a module change, but build-time validation runs
  the real binary and will reject a malformed value.

## Active feature work

`001-scriptable-decorations` — per-edge and per-state border widths, plus a
script-driven Cairo canvas for custom window decorations.
Design record in `specs/001-scriptable-decorations/`: `spec.md` for requirements,
`research.md` for the 21 decisions and their evidence, `plan.md` for structure,
`quickstart.md` for the build-and-verify procedure and its phase gates.

<!-- MANUAL ADDITIONS START -->
<!-- MANUAL ADDITIONS END -->
