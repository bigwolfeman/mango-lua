# PLAN: 001-scriptable-decorations

Driver: main session. Mode: orchestrated, depth 5. Source of truth for scope is
`specs/001-scriptable-decorations/tasks.md` (103 tasks).

## Contract

Read this before touching anything. It is the only shared state between leaves.

### Build

- Configure `build-deco/` (wlroots 0.20, scenefx 0.5). `ninja -C build-deco`.
- `./format.sh` runs clang-format in place. Run it before finishing a leaf.
- Four translation units compile: `src/mango.c`, `src/common/util.c`,
  `src/common/json_mini.c`, `src/draw/text-node.c`. Everything else under
  `src/` is a `.h` inlined into `mango.c` and can reach its statics. A
  separately compiled `.c` cannot, including `lua_State *L`.

### Verification

Never claim a visual result from reading code. Run:

```sh
tools/gate-suite.sh /tmp/gN          # 7 scenarios, ~30s, compares to baseline
tools/measure-border.py SHOT --color ff00ff
```

`tools/gate-baseline/manifest.txt` is the Gate 0 reference. Captures are
byte-reproducible, so "no visible change" means the suite prints
`GATE: identical to tools/gate-baseline/manifest.txt`.

Colours in the gate configs: focused `ff00ff`, unfocused `00ffff`.

### Safety, non-negotiable

- Never run `install-lua-session.sh`, by any means.
- Never write to `/usr/local/bin` or `/usr/share/wayland-sessions`.
- Never launch a build against the host's `wayland-0`.
- Never run a build with the real `HOME`. It executes the operator's
  `exec-once` lines, one of which rewrites the live session's systemd and dbus
  environment. Use `tools/headless-harness.sh`, which sets a private `HOME`.

### File ownership

No two concurrent leaves own the same file. `mango.c` inlines nearly every
header, so two agents editing C in one tree break each other's builds; parallel
C leaves run in separate worktrees.

| Leaf | Owns |
|---|---|
| L1-BW | `src/mango.c`, `src/animation/client.h`, `src/client/client.h`, `src/overview/overview.h`, `src/fetch/client.h` |
| L1-CAIRO | `src/draw/*`, `meson.build` |
| L1-VENDOR | `assets/vendor/**`, `LICENSE.awesome` |
| L1-FILE | `.agents/notes/proposed/bug-fix/**` |
| L2-CONFIG | `src/config/parse_config.h`, `src/lua_plugin.h` (config whitelists only) |
| L2-BORDER | `src/deco/border.h`, `src/animation/client.h` |
| L2-HOOK | `src/lua_plugin.h`, `assets/plugins/session.lua` |
| L2-CANVAS | `src/draw/canvas.*`, `src/deco/decoration.h`, `src/mango.c` |
| L3-LUA | `src/lua_canvas.h` |

### Conventions

- `struct client_bw { int32_t top, right, bottom, left; }`, clockwise to match
  `fx_corner_radii`, signed to remove promotion hazards.
- Reserved space is `max` across states; only drawn width varies with state.
- Every call into Lua goes through `lua_pcall`. Lua must never crash the
  compositor.
- Errors are reported, never swallowed. No `try/except: pass` equivalents.
- A leaf that cannot meet a gate writes `ABANDON: G<n> <reason>` in its gates
  file and says so. It never silently narrows scope.

## Scope decision carried from tasks.md

`SC-003` demands pixel-identical output for existing configs. Six pre-existing
defects are filed, not fixed, so that gate stays meaningful. Assumption (a) in
`tasks.md`. Three defects the feature touches directly are fixed inside it:
the `mango.set_config` clamp bypass, and three lifetime and damage bugs in
`text-node.c`.

## Tree

```
001-scriptable-decorations
├── Wave 0  environment + verification base            [DONE, ec37a83]
├── Wave 1  L1-BW · L1-CAIRO · L1-VENDOR · L1-FILE
├── Wave 2  L2-CONFIG · L2-BORDER · L2-HOOK · L2-CANVAS
├── Wave 3  L3-LUA · L3-SHAPE · L3-MOTION
└── Wave 4  integration, docs, format, report
```

## Status log

- 2026-09-04 Wave 0 complete. Headless harness, measurement tools, Gate 0
  baseline, T082 settled by execution. Committed ec37a83.
