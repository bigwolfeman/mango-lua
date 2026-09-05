# Gates: L3-LUA — the Lua canvas and decoration bindings

Scope: tasks.md T062-T069, plus T078/T079 (patterns and `cr:transform`).
Contract: `specs/001-scriptable-decorations/contracts/lua-api.md` §3-§6.

`src/lua_canvas.h` is `#include`d from `src/mango.c` **after** `lua_plugin.h`,
because it needs `L`. It is part of the inlined header set, unlike
`src/draw/canvas.c`, which is separately compiled and can see none of that.

Every gate below drives `tools/probe/deco-lua.sh`, which runs the real
compositor headless under a private HOME, installs one of the scripts in
`tools/gate-conf/lua/` as `init.lua`, and asserts on pixel counts derived from
the geometry the compositor reports. A full run is 54 assertions in 56s.

- [x] G1: the header exists and is included after lua_plugin.h
  CHECK: grep -n "lua_plugin.h\|lua_canvas.h" src/mango.c | tail -2
  EXPECT: /lua_canvas.h/
  EVIDENCE: 1343: * lua_plugin.h owns, so it comes AFTER. */ | 1344:#include "lua_canvas.h"
      (ui_client.h sits between them; all three inside the same `#ifdef
      LUA_PLUGIN`.)

- [x] G2: a script attaches a decoration and it draws. Assert on pixel counts
      derived from reported geometry, the way `tools/probe/deco-canvas.sh`
      does; a hash alone cannot tell "drew correctly" from "drew nothing".
  CHECK: bash tools/probe/deco-lua.sh --only draw 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(draw only\)$/m
  EVIDENCE: deco-lua PASS (draw only)
      callback picks its colour from `state.focused`, so the two strips are
      counted separately and a hardcoded state table would collapse them:
        client gate-2 focus=1 geom=60,60+695x600   focused strip 00ff00:
            count=16680 box=60,32+695x24    (695 * 24, at y = 60 - 4 - 24)
        client gate-1 focus=0 geom=775,60+445x600  unfocused strip ff0000:
            count=10680 box=775,32+445x24
      Detach then removes both: `count=0 box=none` for each, and a second
      detach of the same handle reports false (`detached=2 again=0`).

- [x] G3: **T068.** Mutating APIs **raise** during paint rather than being
      silently dropped. `src/mango.c` iterates clients with `wl_list_for_each`,
      not `_safe`, in the draw loop, so a script-triggered destroy inside paint
      is a use-after-free of the iterator. Verified by the driver.
  CHECK: bash tools/probe/deco-lua.sh --only mutate 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(mutate only\)$/m
  EVIDENCE: deco-lua PASS (mutate only)
      PROBE real_close=false|mango.close: not allowed inside a paint callback
      17 = the 14 names in contract §4, plus `mango.spawn_pid`, plus
      `mango.deco.attach` and `.detach`. `outside=0/17` is the control: run
      outside paint the same argument-less calls fail on their arguments, a
      different message, so the guard is state-dependent rather than blanket.
      `real_close` is the actual hazard, a destroy of a LIVE client from
      inside the draw loop, and both windows survive it.
      Mutation: deleting the guard from `lua_api_close` alone reads
      `in_paint=16/17`.

- [x] G4: **T066.** An unbalanced `restore` raises, and leftover saves unwind
      after the callback. Without this one stray `restore` latches
      `CAIRO_STATUS_INVALID_RESTORE`, after which the context silently ignores
      every operation and cannot be reset — a blank decoration with no
      diagnostic.
  CHECK: bash tools/probe/deco-lua.sh --only restore 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(restore only\)$/m
  EVIDENCE: deco-lua PASS (restore only)
      and the strip painted AFTER the over-restore is intact:
        count=27840 box=60,32+1160x24
      Mutation, and it is the whole point of the gate: with the depth check
      deleted the same script yields `count=0 box=none` and the log says
      nothing at all. That is the silent-blank failure D-19 describes,
      reproduced.
      NOT verified: the unwind of leftover saves is not separately
      observable. `canvas.c` calls `cairo_destroy()` immediately after the
      callback, and unbalanced saves set no status, so a missing unwind
      cannot be measured from Lua or from pixels. The observable half is the
      one above: an over-restore never reaches Cairo.

- [x] G5: **T067.** A `cairo_t` stashed by a script and used later raises,
      rather than corrupting the heap. Generation answers "does the canvas
      exist"; the epoch answers "is this context alive".
  CHECK: bash tools/probe/deco-lua.sh --only stash 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(stash only\)$/m
  EVIDENCE: deco-lua PASS (stash only)
      fired, so a gate cannot pass on the wrong one:
        PROBE same_paint=true
        PROBE later=false|... used outside its paint callback (that paint has
            already finished)                       <- epoch axis, live deco
        PROBE dead=false|... used outside its paint callback (its decoration
            no longer exists)                       <- handle axis, detached
      Mutation: stubbing the epoch comparison drops `later` onto the third
      branch, `(the context has been released)`, so the gate fails.
      Worth stating plainly, because it changes what this gate is worth:
      with BOTH the epoch check and the `ctx->cr = NULL` clearing removed,
      the stashed calls succeed and **ASan reports nothing**. Measured why:
      `luajit /tmp/cairo-recycle.lua` shows cairo hands the same `cairo_t`
      pointer back from its own freelist after `cairo_destroy`, so the stale
      pointer is not free memory a sanitizer can trap, it is a live context
      belonging to a later paint. Silent cross-decoration corruption, not a
      clean crash, which is exactly why the check has to be explicit.

- [x] G6: **T069.** A paint function that raises leaves the **previously drawn
      pixels on screen**, logs once with a traceback, rate-limits, and disables
      the callback after 10 consecutive failures. Not a cleared decoration: a
      blank one is indistinguishable from one the author removed deliberately.
  CHECK: bash tools/probe/deco-lua.sh --only fail 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(fail only\)$/m
  EVIDENCE: deco-lua PASS (fail only)
        strip still on screen: count=27840 box=60,32+1160x24
        [lua] deco paint error: init.lua:27: deliberate paint failure ...
              stack traceback: ...
        [lua] deco paint: 9 further errors suppressed
        [ERROR] canvas.c:226 canvas: disabled after 10 consecutive failed
              paints
      1 logged line + 9 suppressed = the 10 failures the cutoff counted.
      The suppressed total is flushed when the paint that trips the cutoff
      runs, because a disabled canvas never calls back again and the count
      would otherwise be lost — the first draft lost it, and this gate is
      what caught that.

- [x] G7: **T064.** `on_click`/`on_enter`/`on_leave` are accepted and
      **rejected** with a named error, never silently ignored.
  CHECK: bash tools/probe/deco-lua.sh --only reject 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(reject only\)$/m
  EVIDENCE: deco-lua PASS (reject only)
      (same for on_enter and on_leave), plus
        PROBE settle=settle: per-decoration settle override is not
              implemented in this release
        PROBE anchor_bad=anchor: expected one of top, right, bottom, left,
              overlay
        PROBE no_paint=paint: a paint function is required
        PROBE zero_extent=extent: an anchored decoration needs at least 1 pixel
        PROBE plain=accepted        <- the control
      Without the last line the seven refusals would prove only that attach
      refuses everything.

- [x] G8: the vendored shape library actually runs through these bindings.
      `shape.lua` calls exactly 17 context methods; `cr:transform()` receives a
      plain Lua table `{xx,yx,xy,yy,x0,y0}`, not an object, because vendoring
      removed `matrix.lua`'s Cairo constructor; and `shape.radial_progress`
      paints as it goes with ten `stroke` calls. See
      `tools/deco-render-probe.lua`, which cdefs all 17.
  CHECK: bash tools/probe/deco-lua.sh --only shape 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(shape only\)$/m
  EVIDENCE: deco-lua PASS (shape only)
        PROBE shape_count=23
        rounded_rect: box 60,32+1160x24 (full span) but count=27756 of 27840
              — 84 pixels of corner really are cut
        radial_progress: 3538 pixels, painted by its own ten strokes with no
              fill or stroke from the caller
        transform(rectangle):translate(0,10): count=14160
              box=32,70+24x590, i.e. shifted down by exactly 10 logical px
      Mutation: making `cr:transform` a no-op moves that box to
      `32,60+24x590`, so the keyed-table path is load-bearing and measured,
      not inferred.

- [x] G9: patterns are garbage-collected via `__gc`, and `set_source`/`mask`
      take their own reference so a pattern stays valid after use
  CHECK: bash tools/probe/deco-lua.sh --only pattern 2>&1 | tail -1
  EXPECT: /^deco-lua PASS \(pattern only\)$/m
  EVIDENCE: deco-lua PASS (pattern only)
      0100fe. A solid pattern dropped and `collectgarbage`d BEFORE the fill
      that uses it still paints: count=27840 box=60,664+1160x24.
      `__gc` is not observable from Lua, so it was measured with LSan:
        5000 gradients created and dropped, __gc wired:
            101011 bytes leaked in 767 allocations
        the same run with `__gc` not registered:
            1541451 bytes leaked in 5769 allocations
        no-Lua baseline: 101011 bytes in 767 allocations — byte-identical
      The reference claim is measured too, not read off the docs:
      `cairo_pattern_get_reference_count` reads 1 before `cairo_set_source`,
      2 after, and 1 again after `cairo_pattern_destroy`. `cairo_mask` needs
      no reference; it uses the pattern only for the duration of the call,
      and contracts §6 is corrected to say so.

- [x] G10: nothing existing moved
  CHECK: echo "main=$(bash tools/gate-suite.sh /tmp/g-l3lua 2>/dev/null | tail -1 | grep -c 'GATE: identical') deco=$(bash tools/gate-deco.sh /tmp/g-l3deco 2>/dev/null | tail -1 | grep -c 'DECO GATE: identical')"
  EXPECT: /^main=1 deco=1$/m
  EVIDENCE: main=1 deco=1
      scenarios) and DECO GATE: identical to
      tools/gate-deco-baseline/manifest.txt (14s, 3 scenarios), run twice:
      once mid-work and again after the state-ownership rewrite.

- [x] G11: build clean, and still builds with -Dlua_plugin=disabled
  CHECK: echo "deco=$(ninja -C build-deco 2>&1 | grep -cE 'error:|warning:') nolua=$(meson setup /tmp/build-nolua-check -Dlua_plugin=disabled >/dev/null 2>&1; ninja -C /tmp/build-nolua-check 2>&1 | grep -cE 'error:|warning:')"
  EXPECT: /^deco=0 nolua=0$/m
  EVIDENCE: deco=0 nolua=0
      build-asan` → 0), and `./format.sh` dirties nothing outside the four
      files this leaf touched.

## Extra gates this leaf added, because the work needed them

- [x] G12: a config reload destroys the decorations of the state it closes,
      and only those. Every decoration holds a `luaL_ref` into a state the
      reload is about to `lua_close`, so one left behind reaches a freed
      `lua_State` on the next frame.
  CHECK: echo "reload=$(bash tools/probe/deco-lua.sh --only reload 2>&1 | grep -c '^  PASS') boot=$(bash tools/probe/deco-lua.sh --only boot 2>&1 | grep -c '^  PASS')"
  EXPECT: /^reload=4 boot=3$/m
  EVIDENCE: reload=4 boot=3
      found a real defect in my own first version.** The teardown originally
      destroyed every decoration in the table just before `lua_close(L)`. But
      `lua_load_init_script()` runs the NEW `init.lua` inside `L_new` BEFORE
      closing the old state, so a plugin that attaches its decorations at
      load time — the ordinary shape for a plugin — would have them deleted a
      moment after creating them, on every reload.
      Fixed by recording the owning `lua_State` on each handle slot and
      keying the teardown on it, which also fixes two smaller versions of the
      same bug: `luaL_unref` was targeting the global `L` rather than the
      state the ref was taken in, and a partial `init.lua` that attached
      before raising left decorations refing into the `L_new` the failure
      path closes.
      Measured both ways:
        PROBE boot_attached=0 (startup, no windows) then boot_attached=1
        after `reload_config`, and the strip is there:
            count=27840 box=60,32+1160x24
        Mutation to the blunt teardown: same script, `count=0 box=none`.
        PROBE stale_resolved=0 decos_in_new_state=0 after a reload; with the
        teardown removed entirely that reads `stale_resolved=1`, an old
        state's handle resolving inside the new one.
      Note for a re-verifier: in the reload scenario the pixel assertion is
      NOT the discriminating one — a stale detach clears the strip either
      way. `stale_resolved=0` is.

- [x] G13: the paint callback's registry reference is released when the
      decoration dies, by both routes. A leaked `luaL_ref` is invisible to
      LeakSanitizer, because the registry is freed wholesale at `lua_close`,
      so it needed its own measurement.
  CHECK: echo "d=$(bash tools/probe/deco-lua.sh --only refs-detach 2>&1 | grep -c '^  PASS') k=$(bash tools/probe/deco-lua.sh --only refs-kill 2>&1 | grep -c '^  PASS')"
  EXPECT: /^d=1 k=2$/m
  EVIDENCE: d=1 k=2
      a weak-valued table. A surviving closure after `collectgarbage` means
      something still holds a strong reference, and the registry is the only
      candidate.
        PROBE detach_route attached=100 alive_before=100 alive_after=0
        PROBE attach_route alive_before=100
        PROBE kill_route alive_after=0 clients=1
      Mutation: dropping the `luaL_unref` in `lua_canvas_forget` gives
      `alive_after=100` on both routes.
      This also closed the gap between `decoration.h` and this file:
      `decoration_destroy()` had no way to tell the Lua layer a decoration
      had died, so a window closing leaked its `paint_ref` AND left the
      handle slot pointing at freed memory. `decoration.h` now forward-
      declares `lua_canvas_forget()` and calls it, guarded by `LUA_PLUGIN`.

## Notes on CHECK lines and on the specs

Changes to the CHECK lines I was handed, and why.

- **G10's CHECK was unsound as written.** It ran both suites and used a
  non-regex EXPECT of `DECO GATE: identical`, matched with `String.includes`
  against the combined output. The deco suite's line is in that output
  whatever the main suite did, so a main-suite regression would have passed
  this gate. Rewritten to count both lines separately and anchor
  `main=1 deco=1`. The same shape appears in `.agents/gates/l2-canvas.md`
  G10 and is unsound there for the same reason.
- **G11's CHECK only covered half its own text.** It built `build-deco` and
  never built with `-Dlua_plugin=disabled`, which is the other half of the
  sentence. Now both, anchored.
- **G2 through G9 had no CHECK at all**, only `EVIDENCE: pending`. Each now
  drives its own scenario in `tools/probe/deco-lua.sh`; the slowest is 5s and
  the two suites are 32s and 14s, all inside gate-check's 120s default.

Corrections made to the specs, all recorded in the specs themselves rather
than only here:

- `contracts/lua-api.md` §5 said `cr:transform` takes "a matrix object or six
  numbers". There is no matrix object: vendoring removed `matrix.lua`'s Cairo
  constructor, so `to_cairo_matrix()` returns a plain keyed table and
  `shape.lua:945` passes that. Amended in place, matching the correction
  already recorded in `.agents/PLAN.md`.
- `contracts/lua-api.md` §3 documented `settle` as a working per-decoration
  override of the global settle keys. Nothing in this release implements it:
  the settle animation is per-client state (E-05, T083-T088) and no task
  gives a decoration its own clock. Accepting the field and silently using
  the global values would let an author set a delay, watch the global delay,
  and believe it took effect. It is now rejected by name, and §3 says so.
- `contracts/lua-api.md` §4's forbidden list gained four entries, with the
  reasoning written into the section: `mango.spawn_pid` is `mango.spawn` with
  a return value; `mango.deco.attach` and `.detach` mutate the list
  `client_draw_decorations()` walks with the same non-`_safe` iterator, and
  `detach` frees the node it is standing on. `mango.deco.redraw` and
  `.damage` are refused **only** for the decoration currently being painted,
  because `canvas.c` clears the dirty flag on the way out of the callback, so
  marking it from inside would look like it worked and never repaint —
  a silent drop, which is the thing T068 exists to forbid.
- `contracts/lua-api.md` §6 said `set_source` and `mask` both take their own
  reference. Only `set_source` does; `mask` uses the pattern for the duration
  of the call. Both halves measured with
  `cairo_pattern_get_reference_count`.

Deviation from `data-model.md` E-06, deliberate: the slot holds a
`Decoration *` rather than a `MangoCanvas *`, because `detach`, `redraw` and
`damage` all need the decoration, and D-16's performance rationale ("canvases
resolve per draw call") no longer applies — `canvas.c` hands the paint
callback its `Decoration` directly, so nothing resolves a handle on the draw
path. Alloc keeps the free list E-06 asks for; free and the paint thunk each
do one 256-entry scan, because `Decoration` has no field to cache a slot index
in and adding one would mean editing another leaf's struct for no measurable
gain. The slot also carries the owning `lua_State *`, which E-06 does not
mention and G12 shows is required.

## Not verified

- **Fractional output scale.** Every gate runs at scale 1.0. The context is
  scaled by `canvas.c` before the callback, so a script never multiplies by
  scale itself, but no capture proves that at 1.5 or 2.0.
- **Multi-monitor.** One headless output throughout. A decoration on a client
  moved between monitors is untested.
- **The save unwind after a failed paint**, as recorded under G4: unbalanced
  saves set no Cairo status and the context is destroyed immediately after,
  so a missing unwind produces no observable difference.
- **The 256-slot handle table full.** The refusal path returns
  `nil, "decoration table full"` and was read, not run.
- **Concurrent paint budget.** T090's per-frame budget belongs to L4-MOTION;
  nothing here throttles how many script paints a frame may run.
- **`mask()` with a real mask pattern.** The binding is exercised only
  through `set_source`; no gate paints through `cr:mask`.

- [x] G14: **`blur` on `mango.deco.attach`.** Added after the feature shipped,
  when a look that needed frosted glass turned out to be unreachable from Lua:
  a paint callback gets the decoration's own Cairo surface and can never
  sample the backdrop. The option now creates a `wlr_scene_blur` node beneath
  the decoration. This gate asserts the binding, not the pixels; whether it
  looks like glass belongs to `.agents/gates/guest.md`, because a headless run
  has a flat background and blurring a flat colour yields the same colour.
  CHECK: bash tools/probe/deco-blur.sh 2>&1 | tail -1
  EXPECT: /^deco-blur PASS\s*$/m
  EVIDENCE: deco-blur PASS
  NOTE: falsified before being trusted. `--mutate novalidate` returns from
    lua_deco_read_blur before any range or key check, rebuilds, and the four
    out-of-range cases stop being refused, so the run fails. `string` still
    rejects under the mutation because that check sits above the mutation
    point, which is the right answer and shows the mutation landed where it
    was aimed.
    Two failures of my own are recorded in the probe rather than here. The
    first version of the test reported every case accepted, invalid ones
    included, because gate-run.sh defaults to build-deco while the change had
    been built into build/. The second set `trap ... EXIT` twice; bash keeps
    one handler per signal, so the temp-file trap silently replaced the
    restore trap and the source mutation was left in src/lua_canvas.h. The
    probe now cleans up from a single trap, and the run is checked by md5 of
    the source before and after.
