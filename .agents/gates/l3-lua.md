# Gates: L3-LUA — the Lua canvas and decoration bindings

Scope: tasks.md T062-T069, plus T078/T079 (patterns and `cr:transform`).
Contract: `specs/001-scriptable-decorations/contracts/lua-api.md` §3-§6.

`src/lua_canvas.h` is `#include`d from `src/mango.c` **after** `lua_plugin.h`,
because it needs `L`. It is part of the inlined header set, unlike
`src/draw/canvas.c`, which is separately compiled and can see none of that.

- [ ] G1: the header exists and is included after lua_plugin.h
  CHECK: grep -n "lua_plugin.h\|lua_canvas.h" src/mango.c | tail -2
  EXPECT: /lua_canvas.h/
  EVIDENCE: pending

- [ ] G2: a script attaches a decoration and it draws. Assert on pixel counts
      derived from reported geometry, the way `tools/probe/deco-canvas.sh`
      does; a hash alone cannot tell "drew correctly" from "drew nothing".
  EVIDENCE: pending

- [ ] G3: **T068.** Mutating APIs **raise** during paint rather than being
      silently dropped. `src/mango.c` iterates clients with `wl_list_for_each`,
      not `_safe`, in the draw loop, so a script-triggered destroy inside paint
      is a use-after-free of the iterator. Verified by the driver.
  EVIDENCE: pending

- [ ] G4: **T066.** An unbalanced `restore` raises, and leftover saves unwind
      after the callback. Without this one stray `restore` latches
      `CAIRO_STATUS_INVALID_RESTORE`, after which the context silently ignores
      every operation and cannot be reset — a blank decoration with no
      diagnostic.
  EVIDENCE: pending

- [ ] G5: **T067.** A `cairo_t` stashed by a script and used later raises,
      rather than corrupting the heap. Generation answers "does the canvas
      exist"; the epoch answers "is this context alive".
  EVIDENCE: pending

- [ ] G6: **T069.** A paint function that raises leaves the **previously drawn
      pixels on screen**, logs once with a traceback, rate-limits, and disables
      the callback after 10 consecutive failures. Not a cleared decoration: a
      blank one is indistinguishable from one the author removed deliberately.
  EVIDENCE: pending

- [ ] G7: **T064.** `on_click`/`on_enter`/`on_leave` are accepted and
      **rejected** with a named error, never silently ignored.
  EVIDENCE: pending

- [ ] G8: the vendored shape library actually runs through these bindings.
      `shape.lua` calls exactly 17 context methods; `cr:transform()` receives a
      plain Lua table `{xx,yx,xy,yy,x0,y0}`, not an object, because vendoring
      removed `matrix.lua`'s Cairo constructor; and `shape.radial_progress`
      paints as it goes with ten `stroke` calls. See
      `tools/deco-render-probe.lua`, which cdefs all 17.
  EVIDENCE: pending

- [ ] G9: patterns are garbage-collected via `__gc`, and `set_source`/`mask`
      take their own reference so a pattern stays valid after use
  EVIDENCE: pending

- [ ] G10: nothing existing moved
  CHECK: bash tools/gate-suite.sh /tmp/g-l3lua 2>/dev/null | tail -1; bash tools/gate-deco.sh /tmp/g-l3deco 2>/dev/null | tail -1
  EXPECT: DECO GATE: identical
  EVIDENCE: pending

- [ ] G11: build clean, and still builds with -Dlua_plugin=disabled
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error:|warning:"
  EXPECT: /^0\s*$/m
  EVIDENCE: pending
