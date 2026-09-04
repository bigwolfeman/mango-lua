# Implementation Plan: Scriptable Window Decorations

**Branch**: `001-scriptable-decorations` | **Date**: 2026-09-04 | **Spec**: [spec.md](./spec.md)
**Input**: Feature specification from `/specs/001-scriptable-decorations/spec.md`

## Summary

Give users per-edge and per-state border widths through configuration, and a
scripted drawing surface that attaches arbitrary custom-shaped decorations to
windows.

The technical approach turns on one measured finding: **the border rendering
change is about five lines.** The compositor already draws its border as a single
scene rect spanning the whole window box with the inner area punched out by a
clipped region, and lays the surface on top at an offset. Making that offset and
that punched-out region per-edge produces asymmetric borders with no new scene
nodes. Everything else in the border half of this feature is bookkeeping around
the "geometry includes border" convention, and 173 of 182 sites are mechanical
substitution.

The scripted half reuses an existing bridge rather than building one.
`src/draw/text-node.c` already wraps a Cairo image surface in a `wlr_buffer` and
hands it to a `wlr_scene_buffer`. A general canvas follows the same pattern in a
sibling translation unit.

## Technical Context

**Language/Version**: C (meson `project('mango', ['c'])`, `-D_POSIX_C_SOURCE=200809L`,
GNU extensions in use); Lua as the scripting surface, LuaJIT preferred with Lua
5.4 fallback, so bindings must be portable across 5.1 and 5.4 semantics.

**Primary Dependencies**: wlroots 0.20 (`>=0.20.0`), scenefx 0.5 (`>=0.5.0`),
wayland-server `>=1.23.1`, pixman-1, libinput `>=1.27.1`, xkbcommon, libpcre2-8,
libcjson, pangocairo, libdrm, libm. Optional: xcb + xcb-icccm (Xwayland feature),
luajit or lua-5.4 (`lua_plugin` feature, default `auto`). Cairo and Pango arrive
through `pangocairo` and are **already unconditional**, so no new dependency is
introduced by this feature.

**Storage**: N/A. Plain-text configuration at `~/.config/mango/config.conf` and a
user script at `~/.config/mango/lua/init.lua`. No database, no persisted state.

**Testing**: **There is no automated test suite.** No `test/` directory, no meson
`test()` targets. Validation is manual, performed in a libvirt guest. This is a
constraint the plan must design around, not a gap to paper over; see Constitution
Check.

**Target Platform**: Linux / Wayland. Development host is CachyOS (Arch) with
three outputs, all at scale 1.0, the fastest at 2560x1440 @ 144 Hz. Runtime
validation happens in the libvirt guest `cachyos` (8 GB, 4 vCPU,
`virtio-vga-gl` with `egl-headless`, so guest OpenGL is real rather than software).

**Project Type**: Wayland compositor. One primary binary (`mango`, installed by
this fork as `mango-lua`) plus the `mmsg` control client. Roughly 32,600 lines
under `src/`, compiled as four translation units: `src/mango.c`,
`src/common/util.c`, `src/common/json_mini.c`, `src/draw/text-node.c`.

**Performance Goals**: Sustain the display's full refresh rate, up to 144 Hz on
the development machine, with a decoration attached to every visible window.
Window motion must cost zero script invocations. A shrink gesture must trigger at
most 5 decoration redraws regardless of its duration (FR-023).

**Constraints**: A bounded per-frame ceiling on script drawing work, with
compositor frame rate taking precedence over decoration freshness (FR-024).
No script error may destabilise the compositor (FR-014). Focus changes must never
move or resize a window (FR-004). Existing configurations must be visually
unchanged (SC-003). The compositor under development is the developer's daily
driver, so nothing may be installed to the host.

**Scale/Scope**: 182 `Client.bw` sites to convert, of which 9 need a human
decision; 106 of the 182 are concentrated in `src/animation/client.h`. Roughly
1,150 lines of Lua to vendor and adapt. Four new configuration keys, three new
Lua API entries plus a modified one, and one breaking change to event handler
registration with one known consumer.

## Constitution Check

*GATE: Must pass before Phase 0 research. Re-check after Phase 1 design.*

**`.specify/memory/constitution.md` is an unfilled template.** Every principle is
still a `[PRINCIPLE_N_NAME]` placeholder. A gate evaluated against placeholders
would be theatre, so it is not evaluated here.

The project does have real, written governing rules, in the repository's root
`CLAUDE.md`, `src/CLAUDE.md`, and the operator's standing engineering rules. Those
are used as the effective gate. This substitution is recorded rather than hidden;
filling the constitution properly is worth doing and is not done here.

| Rule | Source | Status | Note |
|---|---|---|---|
| Keep changes isolated so upstream merges stay tractable | root `CLAUDE.md` | **PASS** | New code lives in its own translation units under `src/deco/`; existing files take named call sites only. |
| Never create `.c` files under `src/`; header-only single TU | `src/CLAUDE.md` | **STALE, DOES NOT APPLY** | Already false on this branch: `src/draw/text-node.c` is a separate translation unit and `src/ext-protocol/wlr_ext_workspace_v1.c` named in that rule does not exist. The doc is wrong in both directions and should be corrected in this change. |
| Binary installs as `mango-lua`; never clobber `/usr/bin/mango` | root `CLAUDE.md` | **PASS** | No install step in this feature. `install-lua-session.sh` is deliberately non-executable in the working tree. |
| Update the Nix modules when the config schema changes | root `CLAUDE.md` | **PASS, tracked** | New keys ship with matching Nix attributes and build-time validation in the same change. Called out as a required deliverable, not a follow-up. |
| No stubs or placeholders in delivered code | operator standing rules | **PASS, at risk** | The staged plan below must not leave a half-wired path behind a working-looking surface. Each phase has an explicit gate. |
| No claim of "works" without running the real path | operator standing rules | **AT RISK — the hard one** | There is no test suite, so every claim rests on manual VM observation. Mitigated by the evidence protocol below; not eliminated. |
| Never install to or test on the development host | this session, explicit | **PASS** | All runtime validation in the `cachyos` guest over SSH. |

### The testing gate, stated honestly

With no automated tests, "verified" can only mean "observed in the guest". The
plan therefore requires, for each phase, a **named artifact**: a screenshot
captured with `grim`, a log excerpt, or a recorded command with its exit status.
A phase is not complete on inspection of the diff. Where a property cannot be
observed (fractional output scale, which no available display exercises), the
plan says so rather than implying coverage.

## Project Structure

### Documentation (this feature)

```text
specs/001-scriptable-decorations/
├── plan.md              # This file
├── research.md          # Phase 0 output
├── data-model.md        # Phase 1 output
├── quickstart.md        # Phase 1 output
├── contracts/           # Phase 1 output
│   ├── config-keys.md   # config.conf surface
│   └── lua-api.md       # mango.* surface
├── checklists/
│   └── requirements.md  # written by /speckit.specify
└── tasks.md             # Phase 2 output (/speckit.tasks — NOT created here)
```

### Source Code (repository root)

This is a single C project, not a web or mobile layout. The template's options do
not apply; the real tree is below. New paths are marked, everything else exists.

```text
src/
├── mango.c                     # the primary translation unit
├── draw/
│   ├── text-node.c/.h          # MODIFIED: bridge factored out, 3 defects fixed
│   ├── cairo-node.c/.h         # NEW: the shared Cairo→wlr_buffer bridge (~60 lines)
│   └── canvas.c/.h             # NEW: general canvas. NO Lua, NO compositor globals.
│                               #      Takes void (*paint_fn)(cairo_t*, int, int, void*)
├── lua_canvas.h                # NEW: canvas + decoration Lua bindings, and the thunk
│                               #      that installs paint_fn. #include'd into mango.c
│                               #      AFTER lua_plugin.h — it needs `lua_State *L`.
├── deco/
│   ├── border.h                # NEW: per-edge geometry + per-state width resolution
│   └── decoration.h            # NEW: decoration lifecycle, anchoring, repaint policy
├── animation/
│   └── client.h                # MODIFIED: 106 of 182 bw sites, 7 of 9 judgment calls,
│                               #           plus the settle animation in client_draw_frame
├── config/
│   └── parse_config.h          # MODIFIED: multi-value border keys, validation
├── lua_plugin.h                # MODIFIED: hook multiplexing, set_config clamp fix
├── client/client.h             # MODIFIED: bw sites
├── overview/overview.h         # MODIFIED: 9 bw sites + has_overview_backup flag
└── fetch/client.h              # MODIFIED: 1 bw site

assets/
├── config.conf                 # MODIFIED: document the new keys
├── vendor/awesome/             # NEW: vendored GPL Lua, provenance visible in the path
│   ├── shape.lua
│   └── matrix.lua
└── deco/                       # NEW: mango-owned Lua wrapping the vendored files
    ├── init.lua
    └── color.lua               # reimplemented, not vendored

nix/                            # MODIFIED: new attributes + build-time validation
docs/                           # MODIFIED: config key reference
LICENSE.awesome                 # NEW: attribution, matching LICENSE.dwl convention
meson.build                     # MODIFIED: new translation units
```

**Structure Decision**: The boundary is **forced by the language, not chosen**. A
separately compiled `.c` cannot see the `static` globals in `mango.c`, including
`lua_State *L`. `text-node.c` never needed them; a canvas that calls a script does.
So the canvas splits in two:

- `src/draw/canvas.c` — Cairo, `wlr_buffer`, scene plumbing. No Lua, no compositor
  globals. Its entry point takes a plain function pointer.
- `src/lua_canvas.h` — the bindings and the thunk that installs that function
  pointer, `#include`d into `mango.c` after `lua_plugin.h`.

This turns out to be the right shape rather than merely the possible one. The
drawing code becomes independently reasonable, it cannot reach compositor state by
accident, and upstream rebases conflict at named call sites instead of inside
`mango.c`.

`src/deco/*.h` stay headers, because border geometry and decoration lifecycle
genuinely need `Client`, `Monitor`, and `arrange()`.

The one place that cannot be isolated is `src/animation/client.h`. It holds 58% of
the `bw` sites and 78% of the judgment calls, and the settle animation hooks into
`client_draw_frame()` there. That file is the change, and it gets its own phase and
its own verification pass against Gate 0 baseline screenshots.

## Complexity Tracking

| Violation | Why Needed | Simpler Alternative Rejected Because |
|---|---|---|
| Breaking change to `mango.on` event registration | Multiple scripts must observe the same event; a decoration policy layer otherwise silently displaces the shipped session-restore plugin's handlers | Keeping replace-semantics and adding a second additive function means two registration calls forever, where the obvious-looking one is the unsafe one. One known consumer exists and is fixed in the same change. |
| Splitting `Client.bw` into four values across 182 sites | Flush per-edge borders are impossible otherwise; a visual-only border leaves a transparent gap on the edges the user asked to remove | Visual-only was the original recommendation and was rejected by the operator after the trade was stated. Layout reserves the per-state maximum so the change stays confined to surface inset. |
| Two decoration scene trees per client rather than one | Decorations must be able to draw over window content, not only behind it | A single below-surface tree forecloses overlay decorations permanently, and discovering that later means re-parenting every node. |

## Post-design re-check

Re-evaluated after Phase 1. Two entries changed.

**One source cited in the pre-design gate does not exist on this branch.** The root
`CLAUDE.md` I evaluated against is tracked only on `plan/upstream-rebase-ipc`, the
archive branch. `main` has never had one; it carries only `src/CLAUDE.md`. The
fork-hygiene and install-safety rules quoted in the table above are therefore real
guidance the operator wrote, but they were not present on the target branch. A
corrected root `CLAUDE.md` was written as part of this planning step, recording the
rules along with the branch, build, and safety facts that were being read wrongly
all session.

**The stale-rule entry is now actionable rather than merely noted.** `src/CLAUDE.md`
claims `ext-protocol/wlr_ext_workspace_v1.c` compiles (it does not exist on `main`)
and omits `src/draw/text-node.c` (which does). Since D-12 makes the translation-unit
question load-bearing for this feature's structure, correcting that file moves from
housekeeping to a required deliverable.

| Rule | Pre-design | Post-design |
|---|---|---|
| Isolate changes for upstream mergeability | PASS | **PASS**, strengthened. D-12 forces a `.c`/`.h` split that cannot reach `mango.c` statics at all. |
| Header-only, no `.c` under `src/` | STALE | **STALE, and now scheduled for correction** in `src/CLAUDE.md`. |
| Do not clobber `/usr/bin/mango` | PASS | PASS. No install step; `install-lua-session.sh` non-executable. |
| Nix module updated with the schema | PASS, tracked | **Revised.** Research found the module declares no keys at all; `settings` is free-form. Only docs and the example config need changes. Build-time validation is unaffected. |
| No stubs in delivered code | PASS, at risk | PASS, at risk. Eight phase gates in `quickstart.md` each require an observable artifact. |
| No unverified "works" claims | **AT RISK** | **STILL AT RISK, mitigated.** No test suite exists and none is added. `quickstart.md` names two properties that cannot be checked with available hardware — fractional output scale, and the 26 Xwayland-only `bw` sites on a Wayland-only run — so they are reported untested rather than implied. |
| Never test on the host | PASS | PASS. |

**Complexity Tracking is unchanged.** No new violation was introduced by the design,
and one was removed: the eight-node border split was dropped once scenefx 0.5
confirmed a single rect handles asymmetric insets (D-01).

## Phase status

- [x] Setup and context loaded
- [x] Phase 0 — `research.md`, 21 decisions with evidence, 6 research agents
- [x] Phase 1 — `data-model.md`, `contracts/lua-api.md`, `contracts/config-keys.md`,
      `quickstart.md`
- [x] Agent context updated (`CLAUDE.md`; generated output was wrong and was rewritten)
- [x] Post-design constitution re-check
- [ ] Phase 2 — `tasks.md`, produced by `/speckit.tasks`, **not** by this command
