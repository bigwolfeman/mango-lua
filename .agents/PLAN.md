# PLAN: 001-scriptable-decorations

Driver: main session. Mode: orchestrated, depth 5. Source of truth for scope is
`specs/001-scriptable-decorations/tasks.md` (103 tasks).

## Contract

Read this before touching anything. It is the only shared state between leaves.

### Build

- Configure `build-deco/` (wlroots 0.20, scenefx 0.5). `ninja -C build-deco`.
- `./format.sh` runs clang-format in place over the whole tree. Run it before
  finishing a leaf. It is a no-op on an unmodified tree as of 2600e0e; if it
  dirties a file you did not touch, that is a real finding, not noise.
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
- 2026-09-04 Wave 1 dispatched: L1-BW (main tree), L1-CAIRO, L1-VENDOR, L1-FILE
  (worktrees).
- 2026-09-04 T032 measured, and the spec understates it. `tasks.md` says
  `mango.set_config` "bypasses the clamp and reapply_property, so live windows
  never update". Measured on unmodified code with a 3px border and one client:
  `mango.set_config("borderpx", 12)` leaves the client's geometry and content
  size untouched but draws a 12px border, so content overflows the border box
  and the right and bottom border stripes vanish entirely.

      before  row y=360: gap 20 | border 3  | content 1234 | border 3
      after   row y=360: gap 20 | border 12 | content 1234 | (nothing) | 14 black

  The bug is visible corruption, not a no-op, which makes it gateable. Same
  missing clamp applies to `gappih/gappiv/gappoh/gappov` and `border_radius` on
  that path; a negative value casts through `uint32_t` to 4294967295.
- 2026-09-04 Hook layer verified against the tree, correcting two errors in
  `tasks.md` before Wave 2 briefs are written:
  - ~~There are **6** fire functions, not the seven T057 names.~~
    **This correction was wrong and tasks.md was right.** There are **7**:
    `lua_fire_hook`, `lua_fire_hook_status`, `lua_fire_focus_hook`,
    `lua_fire_destroy_hook`, `lua_fire_tag_view_hook`, `lua_fire_rule_hook`,
    `lua_fire_config_reload_hook` — and 8 dispatch sites, since the last holds
    two inline fires. My grep pattern matched `lua_fire_hook` inside
    `lua_fire_hook_status` and `sort -u` collapsed the two into one. Caught by
    L2-HOOK reading the file instead of trusting the brief, which is what a
    leaf is supposed to do with a driver's claim.
    `HOOK_COUNT` is 9, so hook ids and fire functions still do not map one to
    one.
  - T060 says "three unregister-idiom sites in `session.lua:671-672`". There
    are **two**, at exactly those lines, and neither matches the
    `function() end` shape the migration note describes — both take an
    argument: `mango.on("on_rule", function(_) return nil end)` and
    `mango.on("on_client_map", function(_) end)`.
  Both duplicate-registration bugs are real and confirmed:
  `assets/util/rules.lua:56` against `assets/plugins/session.lua:609` for
  `on_rule`, and `assets/util/spawn_target.lua:119` against `session.lua:610`
  for `on_client_map`. `lua_api_on` unrefs the previous handler before storing
  the new one (`src/lua_plugin.h:711-716`), so whichever loads last silently
  disables the other, and load order is raw readdir order.
- 2026-09-04 Two US4 claims verified against the committed tree, plus one trap
  the task text misses:
  - **T068 confirmed.** `src/mango.c:5619` iterates `wl_list_for_each(c,
    &clients, link)` and calls `client_draw_frame(c)` inside the loop. The two
    loops immediately above it use `wl_list_for_each_safe`; this one does not.
    A script-triggered destroy from inside a paint callback is therefore a
    genuine use-after-free of the iterator, so mutating APIs must **raise**
    during paint, not be silently dropped.
  - **D-07 confirmed.** `client_draw_frame` (`src/animation/client.h`) opens
    with `if (!c->need_output_flush) return client_apply_focus_opacity(c) ||
    need_next_tick;`. `client_apply_clip` sits below that gate, so it is never
    reached once motion ends. T085's choice of hook point is right.
  - **Trap, not in T085.** `client_apply_focus_opacity(c)` is called **twice**
    in that function: once in the early-return path and once at the end of the
    normal path. A settle call added beside only one of them fires in only one
    state, and the state it would miss is the idle one the settle exists for.
    Both call sites need it.
- 2026-09-04 **L1-VENDOR verified and accepted**, branch
  `worktree-agent-aaa361394192bbdbc`, commit 1d76249. Driver re-ran every gate
  independently rather than trusting the ledger:
  - `matrix.lua` contains zero occurrences of `lgi`; both modules load under
    the real LuaJIT 2.1 binary; `shape.lua` exposes exactly **23** functions,
    counted not assumed, matching D-21; both `@author`/`@copyright` tags
    survive.
  - Diffed both files against upstream `0a5e50cf7ee214fae47159e0e976ab4a78d2ed4f`
    fetched fresh. `shape.lua` is **2 hunks**, `matrix.lua` is **2 hunks**, and
    the inlined `sign` is logically identical to upstream `gmath.sign`. No
    gratuitous reformatting, so re-vendoring later stays cheap.
  - Ownership respected: only `assets/vendor/**`, `LICENSE.awesome`, and its
    own gate ledger changed.
  Not merged yet; L1-BW holds the main tree.

- 2026-09-04 **Contract correction for L3-LUA**, found while verifying the
  vendored files. `contracts/lua-api.md` §5 says `cr:transform` accepts "a
  matrix object or six numbers". After T074's rewrite, `matrix:to_cairo_matrix()`
  returns a **plain Lua table with named keys** `{xx, yx, xy, yy, x0, y0}`, and
  `shape.lua:945` calls `cr:transform(self.matrix:to_cairo_matrix())`. So the C
  binding must accept a keyed table, not a userdata. Six numbers stays as the
  second form.

- 2026-09-04 Gate authoring note. `gate-check.mjs:87` builds `new RegExp(rx[1],
  rx[2])` with no default multiline flag and tests it against stdout plus
  stderr, which carries a trailing newline. An EXPECT of `/^[0-9]+$/` therefore
  fails whatever the command prints. Anchor loosely (`/\b23\b/`) or allow
  trailing space; do not anchor a whole line with `$`.
- 2026-09-04 **Coverage hole found in Gate 0 and closed.** The baseline runs
  with `animations=0`, chosen for determinism. But `client_draw_frame` takes
  the `else` branch when animations are off, so `client_animation_next_tick`
  never runs — and `src/animation/client.h` holds 58% of the `bw` sites L1-BW
  is converting. Gate 1 as first written would not have touched them.

  Measured on a clean worktree at c1638b8, with `animation_duration_open` and
  `animation_duration_move` forced to 4000ms to make the phases separable:

      captured early   sha 41557d98...   (mid-animation, differs)
      settled at 8s    sha fbaf32dd...   (equals the animations=0 result)

  So animations demonstrably engage, and the animated path converges on the
  same final state. A settled animated scenario therefore exercises the
  animation code and still asserts a byte-exact endpoint.

  **Mid-animation gating was tried and rejected.** Four runs of an early
  capture produced three identical shas and one different, diverging across a
  775px-wide region. Intermediate frames are timing-sensitive and cannot be a
  byte-exact gate; claiming otherwise would produce a flaky gate that gets
  ignored. Only the settled endpoint is gated.

  `tools/gate-conf/anim.conf` is added now. The `anim` scenario joins
  `gate-suite.sh` **after** L1-BW is verified against the current baseline,
  since adding a scenario changes the manifest and would invalidate an
  in-flight gate. The baseline is then regenerated from the clean worktree at
  c1638b8 and L1-BW re-verified against the extended set.
- 2026-09-04 **L1-BW verified and accepted.** 151 per-edge accesses plus 16
  uniform writes across six files; `bwoffset` and `delta` deleted rather than
  widened; the overview sentinel replaced by an explicit flag.

  **A harness defect surfaced during verification, and it mattered.** My first
  independent run reported the suite as differing, with scenario results landing
  under the wrong names. Cause was mine, not the leaf's: `gate-suite.sh` wiped a
  shared `/tmp/mgh-$UID` before each scenario, and L1-CAIRO was running its own
  gates in another worktree at the same time, deleting a live compositor's
  socket out from under my run. Fixed: every `gate-run.sh` invocation now takes
  a unique `mktemp -d` root and removes it on exit, and copies the compositor
  log to `<capture>.log` so gates asserting on stderr have it after cleanup.
  With that fixed, L1-BW verifies `GATE: identical` on three consecutive runs.

  Worth stating plainly: for a few minutes I had a gate result that was wrong in
  the direction of blaming a leaf for my own bug. A shared mutable path in test
  tooling is the kind of defect that quietly discredits real work.

- 2026-09-04 **Closed the gap L1-BW reported it could not test.** It said,
  correctly, that with all four widths equal an edge wired to the wrong edge
  still passes G6. `tools/probe/edge-mapping.sh` now makes
  `client_bw_uniform()` return four distinct widths, rebuilds, measures, and
  restores the tree. Measured `top=10 right=4 bottom=6 left=2`, content origin
  `22,30` (= 20+2, 20+10) and size `689x664` (= 695-2-4, 680-10-6), on both a
  Wayland and an Xwayland client. Every per-edge access reaches the edge it
  names.

  Side effect worth noting for US1: asymmetric borders already **render**
  correctly at this point, before any of T033-T036. The remaining border work
  is state resolution and the corner rule, not the drawing.
- 2026-09-04 **L1-CAIRO verified and accepted**, branch
  `worktree-agent-aa9e60a06cfc49bdd`. Merge tested in a scratch worktree first,
  since L2-CONFIG holds the main tree: **no conflicts**, despite L1-BW having
  rewritten `src/animation/client.h` around L1-CAIRO's 4-line change there.
  Merged tree builds clean, `GATE: identical`, and my concurrency fix survived
  the merge.
  - The leaf turned its own manual gate into a runnable one. `tools/gate-deco.sh`
    drives three scenarios over IPC (`groupjoin`, `groupjoin`+`groupfocus`,
    `togglejump`) and records both a sha256 and the pixel count of the
    decoration's own colour, so "did not draw" reports 0 rather than hiding
    inside a hash. Re-run by the driver: `DECO GATE: identical`.
  - It also caught itself nearly shipping a false measurement: its first T044
    probe read 6 commits against 6 allocations, which looked like no
    improvement, because that scenario changed the bar's width every step and
    genuinely needed a new wrapper. The corrected scenario reads 10 commits
    against 2 allocations.
  - It independently found the shared `/tmp/mgh-$UID` collision I had already
    fixed, and added the argument I had not made: a concurrent run can only
    make a gate **differ**, never falsely match, so results that passed under
    the old scripts still stand.

- 2026-09-04 **New defect found and confirmed: `group_bar_height=0` is a
  SIGSEGV.** Reported by L1-CAIRO, reproduced independently by the driver on
  the unmodified tree at `c1638b8` and again on the merged feature branch:
  exit 139 on the first window map. `parse_config.h:4003` clamps the value to
  `[0,500]`, so zero is in range and accepted silently, while
  `client_add_group_bar` returns early leaving `c->group_bar == NULL` and
  `arrange.h:1135` dereferences it unguarded. Filed as
  `.agents/notes/proposed/bug-fix/2026-09-04-group-bar-height-zero-segv.md`,
  the seventh deferred defect and the only one that is a crash rather than a
  visual defect.
- 2026-09-04 **L2-CONFIG verified and accepted.** `borderpx=8 2 2 2` renders
  `top=8 right=2 bottom=2 left=2` with content origin 22,28, measured. T032 now
  measures 12 on all four edges where the unfixed code gave
  `top=12 right=0 bottom=0 left=12`. Suite identical to baseline;
  `edge-mapping.sh` still passes.

  **The leaf found a real flaw in my gate authoring, and it invalidated more
  than its own ledger.** `gate-check.mjs` matches a non-regex EXPECT with
  `String.includes`, so `EXPECT: 0` passes on an output of "10" and
  `EXPECT: 1` passes on "12". Seventeen expectations across eight ledgers were
  unsound that way. Two more used an unanchored regex with no `m` flag, which
  cannot match against the trailing newline the harness appends — one of those,
  wave0 G3, could never have passed at all.

  Every ledger was therefore unchecked and re-executed from scratch with
  anchored expectations. Result: wave0 11/11, l1-bw 8/8, l1-vendor 7/7,
  l1-file 5/5, l1-cairo 8/8, l2-config 8/8. **47 gates, all re-run, none
  trusted.** The passes stand, but they were not fully earned until now.

  **Ruling for L2-BORDER**, which the leaf asked for: it implemented
  `config_border_reserved()` because ten call sites could not compile without
  it, and that is arguably T033-T036 territory. Keep it. L2-BORDER **extends**
  it with per-state drawn widths and the corner rule; it does not redefine it.

- 2026-09-04 `src/common/json_mini.{c,h}` formatted once (2600e0e) so
  `./format.sh` is a no-op on a clean tree. Three leaves each reverted these by
  hand. Landed as its own commit, mixed into no feature change.
- 2026-09-04 **L2-BORDER verified and accepted. US1 is complete.** Both cases
  that motivated the whole feature now work from a config file, measured:

      borderpx=8 2 2 2   -> top=8 right=2 bottom=2 left=2
                            corners=square,square,round,round
      borderpx=6 0 0 0   -> top=6 right=0 bottom=0 left=0  (top edge only)
      borderpx=0
      focusborderpx=3    -> focused draws 3, unfocused draws no border pixels
                            at all, and both geometries are unchanged

  FR-004/SC-002 re-verified by the driver independently: with per-state widths
  active, the geometry dumps either side of a focus change are identical line
  for line. Main suite, deco suite and edge-mapping all still pass.

  The leaf introduced a defect and caught it by measuring rather than reasoning:
  making the width state-dependent is not enough, because a focus change swaps
  the colour without marking the client dirty, so under `animations=0` the old
  window kept a ring painted in the new colour and the newly focused one drew
  nothing. It also measured idle CPU afterwards to rule out a repaint loop.

  It corrected three more of my CHECK lines. G6 diffed geometry dumps raw,
  but every line carries a `focus=` flag that inverts by construction, so it
  counted 4 differing lines on correct code and could never pass. G2 was
  satisfied by any prose comment containing "maximum". G5 had no CHECK.

- 2026-09-04 **`measure-border.py` was lying about the headline case.** With
  `borderpx=6 0 0 0` it reported `right=695 bottom=6 left=695 size=-695x-6`.
  It inferred the window box from the bounding box of border-coloured pixels,
  which for a top-only border is a 6px strip, so every derived number was
  nonsense — on precisely the configuration this feature exists to produce.

  Fixed: `--box X,Y,W,H` takes the window's real geometry, an edge whose scan
  never leaves the border colour now reads 0 rather than the box's full span,
  and a corner with both adjoining edges unpainted reports `none` instead of
  `round`, which would have read as a positive finding. Full-ring measurements
  are byte-identical with and without `--box`, and the Gate 0 manifest is
  unaffected.
- 2026-09-04 **L2-HOOK verified and accepted. US2's hook half is done.** Both
  live bugs proven repaired, not argued: all four shipped handlers now run
  (`rules.lua on_rule`, `session.lua on_rule`, `spawn_target.lua
  on_client_map`, `session.lua on_client_map`), where before only one of each
  pair survived. Two handlers on one event both fire, and a handler that raises
  does not stop the next one. Main suite and deco suite both identical.

  **The leaf found a contradiction inside `data-model.md` E-06** that had been
  sitting in the spec since it was written: the handle encoding
  `(slot << 32) | generation` and "hook slots compact on removal to preserve
  registration order" cannot both hold, because after one compaction a live
  handle's slot index names a different handler. Resolved in favour of
  compaction, since `contracts/lua-api.md` §1 makes registration order public
  and the encoding is internal. A hook handle is now
  `(generation << 8) | hook_id` with a per-event counter that is never reused,
  which is stronger than a per-slot generation because it cannot collide at
  all. `data-model.md` amended in place rather than left to mislead.

  Its first implementation used a free list without compaction, and its own
  probe caught the result: a handler registered after a removal fired *early*,
  in the freed hole.

  Two defects found and left: `on_rule`'s `tags` override does not survive the
  map path (pre-existing, reproduces with a single handler), and
  `lua_fire_rule_hook` allocates Lua values outside any `lua_pcall` frame, so a
  Lua memory error there reaches `lua_atpanic`. Both predate this change.

  Not verified: multi-monitor `setmon` relocation, four of the nine events
  driven with only one handler at runtime, nothing under ASan, and no event
  driven with all 16 slots full at frame rate.
- 2026-09-04 **L3-SHAPE verified and accepted** (branch
  `worktree-agent-abc677c5803b53593`). Merge tested in a scratch worktree since
  L2-CANVAS holds the main tree; conflict-free. 23 shapes re-exported against
  23 vendored, counted from the loaded tables. Unit suite 96 checks 0 failed,
  render probe 19 checks 0 failed with 22 of 22 shapes marking the surface.

  The leaf met G7 rather than abandoning it, which I had explicitly allowed it
  to abandon. `lgi` is not installed, but `/usr/lib/libcairo.so.2` is, and
  LuaJIT's FFI reaches it directly, so it renders into a real ARGB32 surface and
  asserts geometry: `rounded_rect` leaves all four corners at alpha 0 where
  `rectangle` fills them.

  **It mutation-tested its own suites, and I re-ran that independently — but my
  first two mutations were no-ops and I nearly reported a good suite as weak.**
  I patched `"hexagon",` at line 68, which is the *guard* list rather than the
  copy loop, and I rewrote `return nil, "literal"`, which is not the shape of
  the rejection path (it builds its message through a `fail()` helper). Both
  edits changed nothing and both suites passed, which reads exactly like a
  toothless test. Checking that the mutation had actually taken effect is what
  separated the two cases. Against the real targets: neutering `fail()` so bad
  input silently returns black fails **66 of 96 checks**, naming "parse rejects
  a boolean" and "parse rejects nil instead of defaulting to black"; skipping a
  shape in the copy loop fails at load.

  Left for L3-LUA, from the leaf's probe: `cr:transform()` receives a plain Lua
  table of the six matrix components, not an object, because `matrix.lua`'s
  Cairo constructor was removed during vendoring; `shape.radial_progress` paints
  as it goes with ten `stroke` calls, so a caller sets source and line width
  first and must not stroke after; and `shape.lua` calls exactly 17 context
  methods, which the probe cdefs.

  A trap it found for T080's install rules: `assets/deco` must never go on
  `package.path` directly. The vendored module is required under the bare name
  `shape`, so a search path pointing at that directory resolves to
  `assets/deco/shape.lua` and recurses.

  Not verified: none of it has been loaded inside the compositor process. There
  is no Cairo binding yet, so the probe's FFI shim stands in for one, and
  whether `debug.getinfo` yields a usable path under the compositor's loader is
  inferred rather than observed.
- 2026-09-04 **L2-CANVAS verified and accepted.** Decorations draw, track,
  suppress and clean up, with 27840 px measured on an X11 client. Redraw
  semantics proven both ways: without a redraw call the canvas does not repaint
  and the new colour is absent; with it, the old colour is gone. ASan over 12
  open/close cycles: 0 errors, leak total byte-identical to the pre-change
  baseline, no leak frame naming this feature. Main suite, deco suite and
  edge-mapping all still pass.

  Three defects found and fixed, each measured:
  - **An `above` decoration swallowed every click meant for its window**,
    because `wlr_scene_node_at()` stops at the topmost input-accepting node.
    Measured both ways with a spliced hit-test dispatch.
  - **`decoration_redraw()` reached nothing.** `client_draw_frame()` returns
    early unless `need_output_flush` is set, so a dirty canvas waited for the
    window to move. This is the same early return research D-07 flagged for the
    settle animation; it catches anything that wants to run while a window is
    idle, and US4 must not rediscover it.
  - A stale destination size after a clipped repaint, found by reading.

  It also caught its own ASan positive control being inverted by `pipefail`:
  `nm | grep -q` SIGPIPEs `nm`, so the control failed exactly when the symbol
  was present.

  **`contracts/lua-api.md` corrected.** `mango.deco.damage` said the given
  rectangle is "repainted and damaged". Only the damage half is achievable: the
  paint callback is a Lua closure and C cannot re-run part of one. The callback
  runs for the whole surface; the rectangle narrows the upload and composite.
  A script author budgeting on partial repaint would have been budgeting
  against something the implementation cannot provide.

  Not verified: monitor-edge trimming never executed and is the largest
  untested block written; partial damage has no caller; paint-failure
  containment is unexercised and T069 owns it. Observed and left: in overview an
  above-layer decoration measures 0 px while below still draws.

- 2026-09-04 **Driver error worth recording: `git stash -u` nearly lost a
  leaf's uncommitted work.** Merging L3-SHAPE while L2-CANVAS's output sat
  uncommitted, I stashed with `-u`, which swept the untracked `ui/target/` Rust
  build tree. It hit permission errors part-way, leaving the tracked edits in
  place but `canvas.c`, `canvas.h` and `decoration.h` removed from the tree.
  Recovered by confirming the working-tree diff was byte-identical to the
  stash's before resetting and popping. `ui/target/` is now in `.gitignore`,
  and the correct order is commit-then-merge, never stash-then-merge.
- 2026-09-04 **Diagnosed the overview defect L2-CANVAS observed and left.** An
  `above`-layer decoration measures 0 px in overview while `below` still draws.

  Cause, from `src/overview/overview.h:190`: `overview_card_add` creates
  `c->ov_card_tree = wlr_scene_tree_create(c->scene)`, and
  `wlr_scene_tree_create` appends, so the card tree lands **above** every
  existing child of `c->scene` — including `deco_above`. The card then covers
  the decoration.

  The code already anticipates exactly this for the other overlay it knows
  about. Ten lines further down it raises the jump label explicitly, with a
  comment saying the card tree is built at the top of the scene:

      if (c->jump_label_node && c->jump_label_node->scene_buffer->node.enabled)
          wlr_scene_node_raise_to_top(&c->jump_label_node->scene_buffer->node);

  `deco_above` gets no equivalent. Confirmed by grep: it appears only at its
  declaration, its creation in `mapnotify`, and its nulling in `destroynotify`,
  and is never raised.

  **This is a defect in this feature's own new code, not a pre-existing one, so
  it is in scope and gets fixed rather than filed.** The fix mirrors the jump
  label. Held for the polish wave because L3-LUA holds the main tree; the gate
  is `tools/probe/deco-canvas.sh` scenario 7, which today records
  `observed above: count=0 box=none` as an observation rather than asserting on
  it. That assertion tightens in the same change.
- 2026-09-04 **L4-MOTION verified and accepted. All four user stories are
  implemented.** Suites all green on the fully merged tree.

  **It ran its gates under load rather than in isolation, and that is the
  single best verification decision anyone made this build.** Nine gates passed
  individually; two failed when run under each other's load:
  - A real defect in its own code. `redraws_this_gesture` reset on every settle
    *completion*, and a loaded machine completes settles between drag steps, so
    one user gesture became several and the FR-023 cap of 5 restarted in each.
    Measured 8 repaints against 4 on an idle machine. A drag is now one gesture
    for as long as the client is `grabc`.
  - Flakiness in **my** harness. `tools/gate-run.sh` waited a fixed 2.5s for
    Xwayland plus xterm, and under load the x11 scenario captured one client
    instead of two, making the main suite report DIFFERS for a non-code reason.
    It fixed my tool by polling for `xwl=1` after the sleep.

  Three more found by measuring: `initial` had to come from a `placed_against`
  box rather than `animation.current`, which has already snapped; a same-target
  guard, without which the settle re-armed roughly 60 times a second and
  converged on nothing; and a `uint32_t` millisecond wrap that at 49.7 days of
  uptime would have pinned `need_output_flush` for another 49 days.

- 2026-09-04 **Overview `deco_above` defect fixed, and the gate that had been
  passing while it was visible.** An above-layer decoration now measures 509600
  px where it measured 0. `deco-canvas.sh` scenario 7 had printed the zero as an
  *observation* and passed; it now asserts, and reverting the one-line fix makes
  it report `FAIL above draws in overview: count=0 box=none`. `deco_below` is
  deliberately left under the card, which is correct for content-layer
  decorations.

- 2026-09-04 **Integration defect between two parallel leaves: `settle` is built
  but unreachable.** `src/lua_canvas.h:1030` rejects the `settle` table, while
  `src/deco/decoration.h:66-68` carries `settle_override`, `settle_delay` and
  `settle_duration` to support it. The bindings leaf was right when it wrote the
  rejection — no task then gave a decoration its own clock — and the motion leaf
  then built exactly that. Both locally correct, and the capability is dead from
  Lua. Handed to L5-POLISH with the resolution: accept `delay` and `duration`,
  keep rejecting `curve` by name, because the curve selects a baked table.

- 2026-09-04 **Audited for more of that class, and found none.** Two passes:
  every one of `Decoration`'s 32 fields checked for whether it is reachable from
  `src/lua_canvas.h`, and every field in `contracts/lua-api.md` §3's spec table
  checked for whether `attach` parses it. All twelve documented fields are
  parsed. The eight struct fields absent from the binding are internal
  placement caches, the scene buffer, settle bookkeeping and the budget warning
  throttle — correctly not exposed. `settle` was the only reachability gap.

  A first version of this audit produced three false positives by matching
  local variables inside a function rather than struct fields, which is worth
  recording: a crude audit that reports nothing is indistinguishable from a
  careful one until you check what it actually matched.

- 2026-09-04 **Final verification: 13 of 13 ledgers, 114 of 114 gates met, no
  ABANDON.** `tools/verify-gates.sh` unticked every gate that carries a CHECK
  and re-executed it, then reported `VERIFY-GATES: every ledger fully met`.
  Per-ledger counts: l1-bw 8, l1-cairo 8, l1-file 5, l1-vendor 7, l2-border 8,
  l2-canvas 10, l2-config 8, l2-hook 10, l3-lua 13, l3-shape 7, l4-motion 9,
  l5-polish 10, wave0 11. They sum to 114, which equals the number of gate
  lines in `.agents/gates/`, so no ledger reported a gate it does not have.
  `src/` is clean after the run, which matters because the edge-mapping probe
  patches `src/mango.c` and rebuilds twice.

  Reaching that took three fixes to the verification tooling itself, all of
  them the same shape: a check that had stopped measuring its own claim.

  `tools/probe/curve-probe.c` no longer compiled. It splices three functions
  out of `src/animation/common.h` verbatim, and the settle work added a
  `DECOSETTLE` curve type, so the splice referenced an enum member, a config
  field and a baked-points global the probe's stand-ins did not declare. The
  binary from the previous build survived and still printed the correct T082
  answer, so the gate's second half looked healthy while its first half was
  failing. `build-curve-probe.sh` now deletes the binary before compiling.
  A probe that can outlive its own build is not a probe.

  `l1-bw` G7 claimed "formatting is clean" and checked that `git diff --stat`
  reported a change. That asserted the opposite of the claim, and passed only
  while the leaf held uncommitted work. It now snapshots `src/`, runs
  `format.sh`, and requires zero differing files. Falsified before being
  trusted: an unformatted function appended to `src/deco/border.h` makes it
  report 1, reverting returns 0.

  The reset in `verify-gates.sh` is anchored to lines that start a gate. An
  earlier blanket version rewrote every `- [x]` in a file, including one quoted
  inside a sentence in `l4-motion.md` that explains gate-check.mjs's re-run
  rule. That single corrupted line is also where the phantom 115th gate came
  from: the blanket reset counted the prose as a gate. The sentence is
  restored and the count is 114.

- 2026-09-04 **Report audit against the tree, not against memory.** Re-measured
  every number in `completion-report.md`. Confirmed: 101 of 103 tasks, 13
  ledgers, ten suites, twelve per-edge config keys, a 34-method drawing
  context, 256 canvas slots, 23 vendored shape functions, `nix/hm-modules.nix`
  line 235 as the validation call site. Three claims were wrong and are fixed:
  115 gates is 114; "151 per-edge accesses" is 198, because that figure was
  measured when the conversion landed and did not track the leaves after it;
  "32 `Decoration` fields" is 27, an error introduced by an audit whose struct
  boundary swallowed `DecorationSpec` as well. `DecorationSpec` really does
  have the 12 fields claimed beside it. The "23 shapes" figure is right but
  imprecise, and now reads 22 painters plus the `transform` helper.

- 2026-09-04 **A review asked whether this was finished end to end. It was not,
  in three specific ways, and two are now closed.**

  `tasks.md`'s progress header was stale: it still said 62 of 103 tasks and
  that the canvas, the bindings, US3 and US4 "remain". All four shipped. The
  header is the first thing a reader meets, so it was the most wrong document
  in the tree. Its blocking SC-003 question, long since answered by taking
  option (a), was still written as open. Both fixed.

  There was **no traceability from requirement to gate**. Only 10 of 29
  functional requirements were cited by ID anywhere outside `spec.md`. The
  gates did cover the other 19, but nothing recorded the link, so "all gates
  pass" and "the specification is met" were two claims with no bridge between
  them. `specs/001-scriptable-decorations/traceability.md` is that bridge:
  every FR and SC, the gate that verifies it, and whether it was observed or
  only read. Each mapping was checked against the gate's actual CHECK line
  rather than inferred from its title, which caught that FR-018's evidence
  lives inside `deco-lua.sh --only shape` and not in any gate whose name
  mentions transforms.

  Writing it surfaced one real hole. **The 14-line attach example in
  `docs/lua-decorations.md` had never been executed.** It is the example a
  reader copies first, and SC-004 is stated in terms of it. It works: the
  decoration lands at `60,32 1160x24` against a window at `60,60+1160x600`,
  which is the window's own x and width, `y - standoff - extent`, and the
  declared extent. `tools/probe/doc-example.sh` now proves that on every run,
  extracting the example from the document rather than keeping a copy that
  could drift, and deriving the expected box from the example's own numbers.
  Gate `l5-polish` G11. Falsified before being trusted: `--mutate nostandoff`
  fails by exactly the 4 px it removed, `--mutate noshape` by exactly the
  rounded corners.

  Two spot checks along the way, both of which could have been defects and
  were not. `borderpx=-5` exits 0, which looked like FR-006 failing until
  `parse_config.h:600` turned out to document it: range is not grammar, so
  `override_config()` clamps to [0,200] rather than reporting a range error as
  a syntax error. Confirmed by execution, not by reading the comment:
  `borderpx=-5` and `borderpx=0` produce byte-identical captures. And I
  briefly recorded SC-005 as uncovered because grepping for `shape.<name>(`
  found only five call sites; the render probe iterates `pairs(shape)` and
  reports `22 of 22 shapes marked the surface`.

  **What is still not finished, and cannot be closed here:** SC-006 frame
  timing, which nothing measures and headless cannot measure; FR-019 redraw on
  scale change, implemented at `src/draw/canvas.c:151` and never run because
  headless renders at 1.0 only; and SC-011, whether a person can configure a
  border from the docs alone, which was never trialled. All three need the
  guest or a human.
