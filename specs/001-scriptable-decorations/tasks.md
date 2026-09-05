# Tasks: Scriptable Window Decorations

**Input**: Design documents from `/specs/001-scriptable-decorations/`
**Prerequisites**: plan.md, spec.md, research.md, data-model.md, contracts/, quickstart.md

**Tests**: No test tasks are generated. This repository has no test suite, no
`test/` directory, and no meson `test()` targets, and the specification did not
request TDD. Verification is by the observable phase gates defined in
`quickstart.md`, which are included as tasks with named artifacts.

**Organization**: Grouped by user story. US1 and US2 are genuinely independent and
either can ship alone. US3 extends US2. US4 refines US2.

## Format: `[ID] [P?] [Story] Description`

- **[P]**: Parallelizable — different file, no dependency on an incomplete task
- **[Story]**: US1, US2, US3, US4

---

## Progress and how "verified" was actually achieved

101 of 103 tasks are checked. All four user stories are shipped: US1's per-edge
and per-state borders, US2's canvas and its Lua bindings, US3's shape and
colour wrapper, US4's settle and paint budget. The two unchecked tasks are
T004 and T005, both superseded by the headless harness and annotated in place.
Verification stands at 13 of 13 gate ledgers and 114 of 114 gates.

**Every task here that says "in the guest" was executed on the host instead**,
under `tools/headless-harness.sh`. The compositor links `wlr_screencopy` and
supports the wlroots headless backend, so a build runs in a private `HOME` and
`XDG_RUNTIME_DIR` with neither a DRM nor a libinput backend, and cannot reach
the operator's session. No guest was ever booted.

That is a stronger reading of the gates than the guest procedure gave, not a
weaker one. Captures are byte-reproducible across compositor launches, so
SC-003's "pixel-identical output" is a `sha256sum` comparison rather than a
human comparing screenshots, and every scenario also records exact per-window
geometry from `mmsg get all-clients`. The seven-scenario matrix, including an
Xwayland client, runs in about 30 seconds.

Two limits are real and unchanged. The headless backend renders at scale 1.0
only, so at the time this was written **every fractional-scale requirement was
reasoned, never observed**. That is no longer true: the libvirt guest was
booted on 2026-09-05 and `tools/probe/scale-redraw.sh` observed both FR-019 and
fractional scale there, nesting the compositor in a running session. See
`.agents/gates/guest.md`. The rest of this paragraph still stands. Resolution is pinned at 1280x720 because wlroots 0.20 ignores
`WLR_HEADLESS_OUTPUT_SIZE`. Real DRM, real input devices and multi-monitor
still need the guest, and nothing here has exercised them.

An eighth defect was found during the work and filed beyond the six below:
`group_bar_height=0` segfaults the compositor on the first window map, and the
parser clamps that key to `[0,500]`, so zero is a value it explicitly accepts.
See `.agents/notes/proposed/bug-fix/`.

---

## Resolved: the SC-003 question that blocked Phase 3

`SC-003` requires that every existing configuration produce pixel-identical
output. `research.md` lists eight pre-existing defects, one of which (the
`client_draw_blur` dead store) mis-sizes blur on most windows. Fixing it would
have violated SC-003 as written. Two ways forward were open:

- **(a)** Bug fixes stay out of scope. SC-003 stands. The defects are filed
  separately.
- **(b)** SC-003 narrows to border rendering, and the fixes ride along.

**(a) was taken and the feature shipped on it.** Seven defects are filed as
Agent Notes under `.agents/notes/proposed/bug-fix/` and none is fixed, which is
what keeps the pixel diff meaningful: any of those fixes would perturb the
baseline that makes "no visible change for existing configs" a real gate.
T098-T103 stayed on the deferred list and `spec.md` SC-003 is unamended.
One of the seven, `group_bar_height=0`, is a SIGSEGV on the first window map.

---

## Phase 1: Setup

**Purpose**: Build environment and the two corrections that block clean work.

- [x] T001 Create a fresh build directory `build-deco/` configured against wlroots 0.20 and scenefx 0.5 via `meson setup build-deco`; confirm `ninja -C build-deco` succeeds on unmodified `main`
- [x] T002 [P] Add `version: '>=2.1'` to the luajit dependency in `meson.build:45`; LuaJIT 2.0 lacks `luaL_setmetatable` and `luaL_testudata` which the canvas bindings require (research D-15)
- [x] T003 [P] Correct the stale build description in `src/CLAUDE.md:3-8`: it names `ext-protocol/wlr_ext_workspace_v1.c`, which does not exist on this branch, and omits `src/draw/text-node.c`, which is compiled
- [ ] T004 [P] Add an ssh alias for the libvirt guest `cachyos` in `~/.ssh/config` once the operator boots it and its address is known; confirm `ninja` succeeds inside the guest **SUPERSEDED** by `tools/headless-harness.sh`, which runs the build on the host under the wlroots headless backend in a private HOME and XDG_RUNTIME_DIR. No guest was booted.
- [ ] T005 [P] Install `grim` in the guest and create `~/shots/` for gate artifacts **SUPERSEDED**: `grim` captures through the harness on the host; artifacts land wherever the gate scripts are pointed.

**Checkpoint**: A clean build on host and guest, and a way to capture evidence.

---

## Phase 2: Foundational (Blocking Prerequisites)

**Purpose**: Only two things genuinely block every story. Kept deliberately small,
because US1 and US2 are independent.

- [x] T006 Capture Gate 0 baseline screenshots in the guest with unmodified `main`: a tiled window at `borderpx=3` `border_radius=4` focused, the same unfocused, and a rounded corner at 2x zoom. Store under `~/shots/gate0/`. **Without this, SC-003 is unfalsifiable.**
- [x] T007 Record baseline behaviour for the paths that will change: open, close, move, resize, tag switch, overview enter/exit, fullscreen enter/exit, floating drag, and one X11 client. Note anything already visibly wrong so it is not later attributed to this work.

**Checkpoint**: A reference every later gate diffs against.

---

## Phase 3: User Story 1 — Per-edge and per-state borders (Priority: P1) 🎯 MVP

**Goal**: A user edits `config.conf`, reloads, and sees a border on only the edges
they chose, with different widths per window state, and no window ever moving when
focus changes.

**Independent test**: Set four different edge thicknesses and three state variants,
reload, and confirm each edge renders at its requested thickness. No Lua involved.

### 3a. The type change

- [x] T008 [US1] Define `struct client_bw { int32_t top, right, bottom, left; }` in `src/mango.c` near the `Client` declaration; clockwise ordering to match `fx_corner_radii`, **signed** to remove the existing signed/unsigned promotion hazards (data-model E-01)
- [x] T009 [US1] Change `Client.bw` from `uint32_t` to `struct client_bw` at `src/mango.c:394`, and `overview_backup_bw` from `int32_t` to `struct client_bw` at `src/mango.c:404`
- [x] T010 [US1] Add `bool has_overview_backup` to `Client` in `src/mango.c` near `fake_no_border`; it fits existing padding

### 3b. The nine judgment calls — each carries a specific resolution from research.md D-04

- [x] T011 [US1] Delete `bwoffset` at `src/animation/client.h:304`. Build `client_box` directly from `check_hit_no_border(c)`: it selects which rectangle the shadow hugs, which is one bit, not a width. The `bw != 0` test is dead code (research D-03)
- [x] T012 [US1] Delete `delta` at `src/animation/client.h:309`. The `bw` terms cancel against `client_actual_size`; the shadow box remains a uniform `+2*shadows_size` growth of `client_box` (research D-03)
- [x] T013 [US1] Rewrite `src/animation/client.h:648` as `GEZERO(cur.width - bw.left - bw.right)` and `:650` as `GEZERO(bw.left - left)`
- [x] T014 [US1] Fold the guard and body at `src/animation/client.h:658-661` into `inner_surface_width -= GEZERO(left - bw.left)` and the `top` twin. This removes the risk of a mechanical pass giving the guard and the body different edges, since one reads `c->bw` and the other reads the local `bw` today
- [x] T015 [US1] Rewrite the hide test at `src/animation/client.h:711`: carry `width_bias`/`height_bias` out of the branch that set the offset, defaulting to `MANGO_MAX(bw.left, bw.right)` so the no-branch path is bit-exact against Gate 0 (research D-04)
- [x] T016 [US1] Replace the `bw == 0` sentinel at `src/overview/overview.h:284`: set `has_overview_backup` in `overview_backup()`, branch on it in `overview_restore()`, and delete lines 284-287 entirely
- [x] T017 [US1] Split `cbw` at `src/fetch/client.h:94` into four fields and apply `.left/.right/.top/.bottom` at lines 114/117/127/130. **The polarity is correct as written** — it compensates for `fake_no_border`'s retained inset; do not "fix" it

### 3c. The 173 mechanical sites — parallel across files, all depend on T009

- [x] T018 [P] [US1] Convert the 28 `bw` occurrences in `src/client/client.h`: symmetric pairs become `bw.left + bw.right` or `bw.top + bw.bottom`; the X11 configure offsets at `:305/:307/:322/:323` are left and top
- [x] T019 [P] [US1] Convert the 37 `bw` occurrences in `src/mango.c`, including the geometry-inclusive establishment at `:4907-4908` and the X11 paths at `:7538-7541` and `:7583-7589`
- [x] T020 [US1] Convert the remaining `bw` occurrences in `src/animation/client.h` (41 member accesses plus 65 uses of five local aliases). This file holds 58% of all sites; do it after T011–T015 so the judgment calls are already settled
- [x] T021 [P] [US1] Convert the 9 `bw` occurrences in `src/overview/overview.h`, including the card tree offset at `:85`
- [x] T022 [P] [US1] Convert the 18 write sites listed in research (buckets 4) to four-way writes, preserving each trigger condition exactly
- [x] T023 [US1] Fix the signed/unsigned comparison at `src/animation/client.h:658` exposed by making `client_bw` signed; verify no remaining `-Wsign-compare` warnings in the changed files

### 3d. Gate 1 — prove the split changed nothing

- [x] T024 [US1] Build and run in the guest with all four widths equal. Capture the same screenshots as T006 and diff. **Pass means pixel-identical.** Exercise every path from T007 including one X11 client, since 26 of the 182 sites are Xwayland-only and a Wayland-only run touches none of them

### 3e. Configuration

- [x] T025 [P] [US1] Add an integer array splitter to `src/config/parse_config.h` alongside `parse_double_array`, splitting on `", \t"` so both comma and space forms parse; return `-1` on a malformed token and the count otherwise, matching the existing helper's contract
- [x] T026 [US1] Extend `Config` in `src/config/parse_config.h` with `struct client_bw borderpx, focusborderpx, urgentborderpx`, keeping `borderpx` as the fallback for the other two
- [x] T027 [US1] Add parse arms for `borderpx`, `focusborderpx`, `urgentborderpx` accepting arity 1, 2, or 4 in CSS order; any other arity returns `false` with a diagnostic, matching how `animation_curve_*` reports bad arity
- [x] T028 [US1] Add parse arms for the twelve `*_top`/`_right`/`_bottom`/`_left` single-edge keys; these are the form Nix's `flattenAttrs` produces from a nested attribute set, so they need no Nix module change
- [x] T029 [US1] Extend `override_config()` in `src/config/parse_config.h` to clamp all twelve values to `[0,200]`
- [x] T030 [US1] Update `reapply_property()` at `src/config/parse_config.h:4579` to write four values, preserving the existing `isnoborder`/`isfullscreen` exclusions
- [x] T031 [US1] Extend the `mango.get_config`/`mango.set_config` whitelists in `src/lua_plugin.h` with the twelve per-edge keys as scalars, so the flat `strcmp` chain and `get_config`'s return type are unchanged
- [x] T032 [US1] **Fix the pre-existing clamp bypass**: `mango.set_config` at `src/lua_plugin.h:958` writes `config.borderpx` without the `[0,200]` clamp and without calling `reapply_property()`, so values are unclamped and live windows never update. Fix for every key on that path, not only the new ones

### 3f. State resolution and rendering

- [x] T033 [US1] Create `src/deco/border.h` with the resolution described in data-model E-02: `reserved[edge] = max` across the three states, `drawn[edge] = current state's widths`. Include it from `mango.c` after `config/parse_config.h`
- [x] T034 [US1] Wire `reserved` into `c->bw` at every write site from T022, so space reservation is state-independent and focus changes cannot reflow
- [x] T035 [US1] Apply `drawn` in `client_draw_border` (`src/animation/client.h`) for the border rect's size and position, leaving the reserved-minus-drawn band transparent
- [x] T036 [US1] Implement the corner rule in `src/deco/border.h`: a corner gets `border_radius` only when its two adjoining edges have equal `drawn` width, else 0. Compose with the existing monitor-edge suppression in `set_client_corner_location()` rather than replacing it

### 3g. Gates 2 and 3

- [x] T037 [US1] Gate 2: `borderpx=8 2 2 2` with `border_radius=6`. Screenshot must show an 8px top and three 2px edges, bottom corners rounded, top corners square mitres
- [x] T038 [US1] Gate 3: `borderpx=0`, `focusborderpx=3`. Move focus between two tiled windows and confirm **neither window's content origin moves by a single pixel**. This is FR-004 and SC-002 and is the requirement most likely to fail silently

### 3h. Documentation

- [x] T039 [P] [US1] Update the Dimensions table in `docs/visuals/theming.md:6-16` and add a prose subsection for the arity rules, which a one-line table cell cannot carry
- [x] T040 [P] [US1] Add example lines after `assets/config.conf:130`. The parser does **not** strip inline comments, so any explanation goes on its own `#` line
- [x] T041 [P] [US1] Fix `README.md:170`, which documents `mango.set_config("border_width", "2")` — a key in neither whitelist, with a string where an integer is required

**Checkpoint**: US1 is complete and shippable alone. Per-edge and per-state borders
work from configuration with no scripting.

---

## Phase 4: User Story 2 — Scripted decorations (Priority: P2)

**Goal**: A script attaches a custom-shaped decoration to chosen windows, and it
tracks them through motion.

**Independent test**: A script attaching a solid-colour decoration to every window
on one tag; it appears correctly, follows the window, and vanishes with it.

### 4a. Factor the Cairo bridge out of text-node.c

- [x] T042 [US2] Create `src/draw/cairo-node.{c,h}` holding the ~60 lines duplicated twice in `text-node.c`: the `wlr_buffer_impl`, `draw_rounded_rect`, the size-change realloc, the clear-to-transparent, and the commit sequence. Add to the `executable()` source list in `meson.build`
- [x] T043 [US2] **Fix the ownership window**: make the buffer own its surface — `cairo_surface_reference()` at `wlr_buffer_init`, `cairo_surface_destroy()` inside the impl's `destroy`. Today `text-node.c` calls `wlr_buffer_drop()` then destroys the surface separately, and `drop` releases only the producer reference, so a consumer holding a lock can read freed memory (research D-14)
- [x] T044 [US2] **Fix whole-buffer damage**: allocate one buffer wrapper per surface and reuse it via `wlr_scene_buffer_set_buffer_with_damage`. Today a fresh wrapper is allocated every repaint, which is why wlroots damages the whole node and why a damage region would be ignored
- [x] T045 [US2] **Fix stale scale**: make `scale` a required argument of the commit helper, never a remembered field. `mango_group_bar_set_size` re-renders from `node->last_scale` and goes stale across a cross-monitor move
- [x] T046 [US2] Convert `MangoJumpLabel` and `MangoGroupBar` in `src/draw/text-node.c` to use the shared node, keeping their text-specific parts (Pango measurement, font cache, `cached_*` dirty checks) unchanged

### 4b. The canvas

- [x] T047 [US2] Create `src/draw/canvas.{c,h}` implementing `MangoCanvas` per data-model E-03. **No Lua, no compositor globals** — a separately compiled `.c` cannot see `mango.c`'s statics including `lua_State *L`. Entry point takes `void (*paint_fn)(cairo_t*, int, int, void*)`. Add to `meson.build`
- [x] T048 [US2] Do **not** copy the `cached_*` shadow-copy dirty check. A canvas's inputs are arbitrary script closure state which C cannot hash; canvases are dirtied explicitly (research D-13)

### 4c. Scene placement

- [x] T049 [US2] Add `deco_below` and `deco_above` scene trees to `Client` in `src/mango.c`, created in `mapnotify` straddling `scene_surface`, destroyed with the client
- [x] T050 [US2] Suppress `deco_above` unconditionally while the client is fullscreen; make `deco_below` follow the existing border suppression rules (FR-016)

### 4d. Decoration lifecycle

- [x] T051 [US2] Create `src/deco/decoration.h` implementing `Decoration` per data-model E-04: anchor, extent, standoff, layer, stretch axes, paint ref, generation
- [x] T052 [US2] Compute decoration geometry per frame from `c->animation.current` in the existing draw chain, so decorations follow motion with zero script cost
- [x] T053 [US2] Tear down all decorations for a client in `destroynotify` in `src/mango.c`, before the `Client` is freed, alongside the existing `lua_handle_free(c)`

### 4e. Hook multiplexing

- [x] T054 [US2] Replace `lua_hook_refs[HOOK_COUNT]` in `src/lua_plugin.h:132` with `LuaHookSlot lua_hook_refs[HOOK_COUNT][16]` carrying a `lua_ref` and a `generation`, per data-model E-06
- [x] T055 [US2] Rewrite `lua_api_on()` at `src/lua_plugin.h:691` to append rather than replace, and return an opaque `(slot << 32) | generation` handle. Report slot exhaustion the way `lua_api_timer` does: name the limit on stderr, return nil, register nothing
- [x] T056 [US2] Add `mango.off(handle)` to `src/lua_plugin.h` and to `lua_mango_api[]`. Validate the generation; a stale handle returns `false` and must never remove an unrelated handler
- [x] T057 [US2] Convert all seven fire functions in `src/lua_plugin.h` to loop over live slots. **Each handler gets its own `lua_pcall` and the loop continues past a failure** — today a broken handler breaks only itself because it is the only one. Keep `lua_in_hook` set around the whole loop, not per handler
- [x] T058 [US2] Implement multi-handler `on_rule` semantics in `lua_fire_rule_hook` at `src/lua_plugin.h:1367`: merge returned tables field by field with later handlers overriding, replace `geom`/`float_geom` whole rather than deep-merging, and apply once after the loop so there is still exactly one `setmon()` and one `arrange()` (research D-11)
- [x] T059 [US2] Extend the reload snapshot in `lua_load_init_script` at `src/lua_plugin.h:1618-1626` to the 2-D array, and the failure/success unref loops at `:1642` and `:1666`. Refs belong to a specific `lua_State`; unref-ing against the wrong one is the exact bug the comment there records having been fixed once already
- [x] T060 [US2] Convert the three unregister-idiom sites in `assets/plugins/session.lua:671-672` to `mango.off`. **This repairs two live bugs**: `rules.lua` and `session.lua` both register `on_rule`, and `spawn_target.lua` and `session.lua` both register `on_client_map`, and today whichever loads last silently unregisters the other
- [x] T061 [P] [US2] Write a migration note in `docs/` for users whose `init.lua` uses `mango.on(event, function() end)` as an unregister idiom; the operator's own config has four such sites and registers `on_restore_rule` twice

### 4f. Lua bindings

- [x] T062 [US2] Create `src/lua_canvas.h` with the canvas and decoration bindings and the thunk that installs `paint_fn`; `#include` it from `src/mango.c` **after** `lua_plugin.h` since it needs `L`
- [x] T063 [US2] Implement `LuaCanvasSlot` handles per data-model E-06 with a free-list head and a handle cached on the canvas struct. The existing `lua_handle_alloc/_free/_of` are O(n) scans over 512 slots, which is fine for clients but not for canvases resolved per draw call
- [x] T064 [US2] Implement `mango.deco.attach/detach/redraw/damage` per `contracts/lua-api.md` §3. `on_click`/`on_enter`/`on_leave` are **accepted and rejected** with `"pointer interaction not yet supported"` — never silently ignored (FR-029)
- [x] T065 [US2] Implement the drawing context userdata with the method set in `contracts/lua-api.md` §5. One metatable built complete at registration time; `luaL_setmetatable`; all coordinates via `luaL_checknumber`; enum setters take strings mapped in C
- [x] T066 [US2] Implement the `save`/`restore` depth guard. An unbalanced `restore` raises; leftover saves unwind after the callback. Without this, one stray `restore` latches `CAIRO_STATUS_INVALID_RESTORE`, after which the context **silently ignores every operation and cannot be reset** (research D-19)
- [x] T067 [US2] Implement `LuaPaintCtx` with the `paint_epoch` from data-model E-07. Generation answers "does the canvas exist"; the epoch answers "is this `cairo_t` alive". A script drawing from a timer with a stashed context must get a Lua error, not heap corruption
- [x] T068 [US2] Add a `lua_in_paint` flag distinct from `lua_in_hook`. Mutating APIs **raise** during paint rather than being dropped: `src/mango.c:5620` iterates clients with `wl_list_for_each`, not `_safe`, so a script-triggered destroy inside paint is a use-after-free of the iterator (research D-17)
- [x] T069 [US2] Implement paint error containment: `lua_pcall` with a `debug.traceback` message handler, **do not call `set_buffer` on failure** so the last good pixels stay on screen, rate-limit the stderr message, and disable the callback after 10 consecutive failures

### 4g. Gates 4, 5, 6

- [x] T070 [US2] Gate 4: two scripts registering the same event both observe every fire; `mango.off` on the first stops only the first; shipped `session.lua` and `rules.lua` both work simultaneously, which they do not today
- [x] T071 [US2] Gate 5: a script attaching a solid-colour decoration; confirm anchor, tracking through move/resize/open/close, and clean removal on close
- [x] T072 [US2] Gate 6: a deliberately broken paint function. Confirm a traceback in the log, **the previously drawn pixels still on screen**, the compositor running, other decorations unaffected, and the message rate-limited rather than repeating at frame rate

**Checkpoint**: US2 is complete. Scripts can draw arbitrary decorations.

---

## Phase 5: User Story 3 — Shape vocabulary (Priority: P3)

**Goal**: Named shapes with parameters, so scripts do not hand-write curve maths.

**Independent test**: One script drawing all 23 shapes in a grid; every shape
matches its name.

- [x] T073 [P] [US3] Vendor `lib/gears/shape.lua` to `assets/vendor/awesome/shape.lua`. Four edits only: inline the nine-line `gears.math.sign`, repoint the `gears.matrix` require, preserve the `@author`/`@copyright` LDoc tags roughly 40 lines in, add a dated modification notice
- [x] T074 [P] [US3] Vendor `lib/gears/matrix.lua` to `assets/vendor/awesome/matrix.lua`. Delete the load-time `require("lgi").cairo` at line 9 and rewrite `to_cairo_matrix`; everything else is pure table arithmetic
- [x] T075 [P] [US3] Add `LICENSE.awesome` at the repository root matching the `LICENSE.dwl` convention. AwesomeWM is GPL-2.0-or-later, which combines into this project's GPL-3.0. The files carry **no license headers**, only LDoc tags, so the obligation is preserving those plus a modification notice
- [x] T076 [US3] Create `assets/deco/init.lua` as the mango-owned wrapper exposing `mango.deco.shape.*` over the vendored files, so our own shapes are added without touching the imports
- [x] T077 [US3] Reimplement the useful part of `gears/color.lua` as `assets/deco/color.lua` — hex parsing and the `"x0,y0:x1,y1:stops"` gradient grammar, roughly 60-80 lines. Do not vendor: every `create_*_pattern` is a wrapper around a C constructor and named colours route through Pango
- [x] T078 [US3] Implement the pattern userdata and `mango.deco.pattern.solid/linear/radial` per `contracts/lua-api.md` §6, with `__gc` calling `cairo_pattern_destroy`. Bind `cairo_extend_t` as a string mapped in C
- [x] T079 [US3] Support both call forms in `cr:transform` — a matrix object and six numbers — since the vendored shape library passes a matrix while hand-written scripts find numbers easier
- [x] T080 [US3] Install the vendored and wrapper Lua under `share/mango/lua/` in `meson.build`, following the existing `assets/util/` install rules
- [x] T081 [US3] Gate 7: a script drawing all 23 shapes side by side; a single screenshot in which every shape matches its name. Note in the artifact that `shape.radial_progress` paints directly with ten `stroke` calls rather than only appending to the path — inherited from upstream, documented rather than silently inconsistent

**Checkpoint**: US3 complete. The canvas is usable without writing bezier maths.

---

## Phase 6: User Story 4 — Motion (Priority: P4)

**Goal**: Decorations keep pace during resize and settle smoothly afterwards,
optionally a beat behind.

**Independent test**: Resize a window with a decoration; it tracks during motion and
eases into place afterwards, with a configured delay visibly taking effect.

- [x] T082 [US4] **First**: write a five-line harness confirming `find_animation_curve_at()` returns a small positive value rather than zero for negative input. This was traced by hand through the binary search, never executed, and the entire delay design depends on it (research D-08)
- [x] T083 [US4] Add `SettleAnimation` to `Client` in `src/mango.c` per data-model E-05, modelled on `struct mango_opacity_animation` which is the only existing animation owning its own clock
- [x] T084 [US4] Add the settle config keys to `src/config/parse_config.h` per `contracts/config-keys.md` §2, reusing `parse_double_array` for the curve and clamping the delay to `[0,500]`
- [x] T085 [US4] Implement the tick as `client_apply_decoration_settle(c)` and call it from `client_draw_frame()` at `src/animation/client.h:1621`, alongside `client_apply_focus_opacity`, OR-ing into the return value. **Not** from `client_apply_clip`, which is gated behind `need_output_flush` and is therefore never called once motion ends (research D-07)
- [x] T086 [US4] Gate the delay **before** the easing call — skip the tick entirely while elapsed is below the delay. Never fold the delay into the progress value
- [x] T087 [US4] Trigger the settle from the completion block at `src/animation/client.h:1145`, **and** from the two paths that never reach it: the `animations=false` branch at `:1612-1619`, and the `grabc` path in `resize()` at `:1395-1415`. A settle hooked only to the completion block silently does nothing while dragging (research D-09)
- [x] T088 [US4] Order the settle **before** `client_draw_border`, which mutates `c->bw` in place and whose result `client_draw_shadow`, `client_draw_shield` and `client_draw_blur` all read
- [x] T089 [US4] Implement stretch axes and the drift-threshold repaint: a stretchable decoration scales its node for free; a non-stretchable one repaints when size drifts past `deco_repaint_threshold`, capped at 5 repaints per gesture (FR-023)
- [x] T090 [US4] Implement the per-frame paint budget: beyond `deco_paint_budget`, defer repaints to a later frame and log a warning naming the decoration. Frame rate always wins over freshness (FR-024)
- [x] T091 [US4] Gate 8: decorations on every visible window; confirm the delay is visibly honoured, a full-screen-to-minimum drag repaints at most 5 times counted from an instrumented log line, and no frames drop at 144 Hz. **Include the `grabc` drag and `animations=false` cases from T087**

**Checkpoint**: US4 complete. All four stories delivered.

---

## Phase 7: Polish & Cross-Cutting

- [x] T092 [P] Add the throttled `on_client_resize` hook to `src/lua_plugin.h`, firing on settle rather than during motion (FR-027). Unthrottled it would fire at 144 Hz and the first plugin doing real work in it would tank the compositor
- [x] T093 [P] Add `mango.deco.*` documentation under `docs/`, which currently has no Lua API reference at all — `grep -rn "set_config" docs/` returns nothing
- [x] T094 [P] Update the feature's `Active feature work` section in `CLAUDE.md` to reflect shipped state
- [x] T095 Run `./format.sh` and confirm the diff contains only formatting in files this feature did not otherwise touch
- [x] T096 Full-tree regression pass in the guest against Gate 0 artifacts, with every gate's screenshot collected under `~/shots/` and referenced from the completion report
- [x] T097 Write the completion report naming what was verified, by which gate, and **what was not**: fractional output scale cannot be exercised (all three displays are scale 1.0), and the eight deferred defects below remain open

### Deferred defects — filed, not fixed here

These are pre-existing. Each would perturb the pixel diff that makes T024 meaningful,
so each wants its own change with that diff in hand.

- [x] T098 [P] File: shadow sits `shadows_size` px down and right of every window (`box_shadow.frag:73` vs `animation/client.h:318-323`); also in `layer.h`, so upstream
- [x] T099 [P] File: `parse_config()` returns `parse_correct || keybindings_conflict`, so `mango -p` reports success when parsing failed if a keybind conflict also exists. **This is the gate Nix build-time validation depends on**
- [x] T100 [P] File: `client_draw_blur` dead store at `animation/client.h:505-520` — the whole `if` body is unconditionally overwritten four lines later. Blur is mis-sized in the common case
- [x] T101 [P] File: `apply_window_snap` at `mango.c:1981` reads the global `config.borderpx` rather than `c->bw`, with an inverted condition
- [x] T102 [P] File: clip over-extension at `animation/client.h:662-666` eats a visible border stripe when a window slides off screen by less than a border width
- [x] T103 [P] File: `check_hit_no_border` ignores `config.smartgaps` on the placement path in `setclient_coordinate_center`

---

## Dependencies

```
Setup (T001-T005)
   └─> Foundational (T006-T007)  ← Gate 0 baseline; everything diffs against this
         ├─> US1 (T008-T041)   P1  ── independently shippable, MVP
         └─> US2 (T042-T072)   P2  ── independently shippable
                └─> US3 (T073-T081)  P3  ── needs the canvas from US2
                └─> US4 (T082-T091)  P4  ── needs decorations from US2
                        └─> Polish (T092-T103)
```

**US1 and US2 are independent.** Neither blocks the other. US1 touches border
geometry and configuration; US2 touches drawing and the Lua layer. They share only
the `mango.set_config` clamp fix (T032), which belongs to whichever ships first.

**Within US1**: T008-T010 block everything. T011-T017 (judgment calls) block T020
because they settle the local aliases that gate about 30 of the mechanical sites in
that file. T024 blocks all of 3e onward — do not build configuration on an unproven
split.

**Within US2**: T042-T046 block T047. T054-T059 (multiplexing) are independent of
the canvas work and can proceed in parallel with T047-T053.

**Within US4**: T082 blocks T086. If the negative-`t` derivation is wrong, the delay
design changes.

## Parallel opportunities

- **Setup**: T002, T003, T004, T005 all touch different files
- **US1 mechanical**: T018, T019, T021, T022 are four different files; T020 is
  sequential because it is the same file as T011-T015
- **US1 docs**: T039, T040, T041 are three different files
- **US2**: the multiplexing chain (T054-T059) and the canvas chain (T047-T053) are
  disjoint and can run concurrently
- **US3**: T073, T074, T075 are three different files
- **Deferred filings**: T098-T103 are all independent

## Implementation strategy

**MVP is US1 alone.** Per-edge and per-state borders from configuration, no
scripting. It answers the two cases that motivated the whole feature — a top-only
border and a border only on the focused window — and it is the only story with no
Lua dependency at all. 34 tasks.

**Then US2**, which is the larger and more novel half but has no user waiting on it
the way the border cases do.

**US3 and US4 are refinements** of US2 and can be deferred indefinitely without
leaving anything half-built.

**Gate 1 (T024) is the single most important task in the list.** 173 of 182 sites
are mechanical, and a mechanical error is invisible in review and obvious in a pixel
diff. Do not proceed past it on a code reading.

## Task counts

| Phase | Tasks |
|---|---|
| Setup | 5 |
| Foundational | 2 |
| US1 (P1) | 34 |
| US2 (P2) | 31 |
| US3 (P3) | 9 |
| US4 (P4) | 10 |
| Polish | 6 |
| Deferred filings | 6 |
| **Total** | **103** |
