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

**There is no meson `test()` target and no `test/` directory.** What exists instead
is `tools/`: a headless harness plus a set of probes that start a real compositor,
drive it over `mmsg`, and assert on pixels and on log lines. Run them, do not read
them:

```bash
tools/gate-suite.sh /tmp/gN            # 7 scenarios against the Gate 0 baseline
tools/gate-deco.sh /tmp/gD             # group bar and jump label
tools/probe/deco-canvas.sh             # decorations draw, track, clean up
tools/probe/deco-lua.sh                # the mango.deco binding surface
tools/probe/settle-motion.sh           # settle behaviour, all motion-end paths
tools/probe/settle-override.sh         # the per-decoration settle table
tools/probe/hook-resize.sh             # on_client_resize and its throttle
tools/probe/install-lua.sh             # the installed Lua tree, from a prefix
tools/probe/edge-mapping.sh            # per-edge border wiring
luajit tools/deco-lua-test.lua         # colour and shape modules
```

Most probes take `--mutate NAME`, which breaks one thing and requires the run to
fail. Use it before trusting a green result, and check the mutation actually took
effect: a mutation that edits the wrong line makes a good suite look toothless and
a broken one look fine, and both happened during this feature.

Everything runs under `tools/headless-harness.sh`, which sets a private `HOME` and
`XDG_RUNTIME_DIR` and `WLR_BACKENDS=headless`. Never run a build with the real
`HOME`: it executes the operator's `exec-once` lines, one of which rewrites the
live session's systemd and dbus environment.

Treat "verified" as meaning observed, and say what was not observed.

## Architecture

**Six translation units**, not one:
`src/mango.c`, `src/common/util.c`, `src/common/json_mini.c`,
`src/draw/text-node.c`, `src/draw/cairo-node.c`, `src/draw/canvas.c`.

Everything else under `src/` is a `.h` `#include`d directly into `mango.c` and can
reach its statics (`clients`, `fstack`, `mons`, `selmon`, `layouts[]`). A separately
compiled `.c` **cannot**, including not being able to see `lua_State *L`. Pick the
form deliberately: `src/draw/` is the established home for self-contained drawing
code that compiles on its own.

Include order in `mango.c` matters, and it is load-bearing rather than tidy:
`src/CLAUDE.md` documents it, including which headers must precede which. Its
translation-unit table was corrected during `001-scriptable-decorations` and now
matches `meson.build`.

Key subsystems: `src/ipc/ipc.h` (AF_UNIX socket IPC, and the `mmsg dispatch lua,<fn>`
bridge), `src/lua_plugin.h` (the `mango.*` Lua surface and the hook table),
`src/lua_canvas.h` (`mango.deco.*`), `src/ui_client.h` (`mango.ui.*`, talks to the
`mango-ui` daemon), `src/animation/` (per-frame driver, baked cubic-bezier easing),
`src/deco/` (per-edge borders, decorations, the settle animation),
`src/draw/` (Cairo into a `wlr_buffer` on a scene node, and the script canvas
built on it).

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

`001-scriptable-decorations` is **shipped**, all four user stories.

What it added:

- **Per-edge and per-state border widths.** `borderpx=8 2 2 2` gives
  `top=8 right=2 bottom=2 left=2`; `focusborderpx` and siblings vary the *drawn*
  width by state while reserved space stays the maximum, so a focus change never
  moves a window. `struct client_bw { int32_t top, right, bottom, left; }`,
  clockwise to match `fx_corner_radii`. `src/deco/border.h`.
- **`mango.deco`.** A script attaches a Cairo-painted decoration to a window,
  anchored to an edge or overlaid, below or above the content. `src/lua_canvas.h`
  for the bindings, `src/deco/decoration.h` for placement, `src/draw/canvas.c`
  for the pixels. A paint callback may not call the mutating `mango.*` functions:
  the render loop walks clients with `wl_list_for_each`, not `_safe`.
- **`mango.on` became additive.** Up to 16 handlers per event, each under its own
  `lua_pcall`, returning a handle for `mango.off`. This repaired two live bugs
  where two shipped plugins registering the same event silently disabled each
  other in filesystem order.
- **A shape and colour library**, vendored from AwesomeWM under
  GPL-2.0-or-later and installed as `deco`, `deco.shape`, `deco.color`.
- **The settle.** Decorations trail their window after motion ends, globally via
  `deco_settle_*` or per decoration via `attach{ settle = {delay=, duration=} }`.
  `src/deco/settle.h`.
- **`on_client_resize`**, throttled in C: one event per gesture and a 100 ms floor
  per window. `src/client/resize_notify.h`.

Where to read: `docs/lua-decorations.md` is the user-facing reference;
`specs/001-scriptable-decorations/contracts/lua-api.md` is the contract, and it
carries the corrections made while implementing rather than the version written
before. `research.md` holds the 21 decisions and their evidence. Design records
for individual choices are Agent Notes under `.agents/notes/`.

**Seven pre-existing defects are filed, not fixed**, in
`.agents/notes/proposed/bug-fix/`. They were left alone on purpose: each would
perturb the pixel diff that makes the "no visible change for existing configs"
gate meaningful. One of them, `group_bar_height=0`, is a SIGSEGV on the first
window map.

<!-- MANUAL ADDITIONS START -->
<!-- MANUAL ADDITIONS END -->
