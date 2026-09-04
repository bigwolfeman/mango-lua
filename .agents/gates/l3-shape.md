# Gates: L3-SHAPE — the mango-owned shape wrapper and colour module

Scope: tasks.md T076 and T077. Pure Lua. No C, no bindings, no `meson.build`
(T080's install rules move to the polish wave to keep this leaf conflict-free).

The vendored files are merged at `assets/vendor/awesome/{shape,matrix}.lua`,
taken from AwesomeWM commit `0a5e50cf7ee214fae47159e0e976ab4a78d2ed4f`.
`shape.lua` exposes 23 functions, counted. Do not edit either vendored file:
every edit is a conflict the next time they are re-vendored.

- [ ] G1: the wrapper exists and re-exports the vendored shapes without
      touching the imports
  CHECK: ls assets/deco/init.lua
  EXPECT: assets/deco/init.lua
  EVIDENCE: pending

- [ ] G2: every vendored shape is reachable through the wrapper, counted not
      assumed, and the count matches the vendored module
  EVIDENCE: pending

- [ ] G3: `assets/deco/color.lua` parses hex in the forms the grammar allows
      and the `"x0,y0:x1,y1:stops"` gradient form. Reimplemented, not vendored:
      every `create_*_pattern` in `gears/color.lua` wraps a C constructor and
      named colours route through Pango, so vendoring it would drag in
      dependencies this compositor does not have.
  EVIDENCE: pending

- [ ] G4: malformed input is rejected explicitly rather than returning a
      silently wrong colour. A bad hex string must not read as black.
  EVIDENCE: pending

- [ ] G5: both modules load under the interpreter the compositor uses, which is
      LuaJIT 2.1, not the system lua
  CHECK: luajit -e "package.path='assets/?.lua;assets/vendor/awesome/?.lua;'..package.path; local d=require('deco'); local c=require('deco.color'); print(type(d), type(c))"
  EXPECT: /table\s+table/
  EVIDENCE: pending

- [ ] G6: the modules are self-contained under LuaJIT. No `lgi`, no `gears`,
      nothing the compositor process does not already link.
  CHECK: grep -c "lgi\|require(\"gears\|require('gears" assets/deco/init.lua assets/deco/color.lua
  EXPECT: /^assets\/deco\/init.lua:0/
  EVIDENCE: pending

- [ ] G7: a shape actually renders. There is no canvas binding yet, so drive
      the vendored shape functions against a plain Cairo context and assert on
      the produced pixels rather than on the absence of an error. If no Cairo
      binding is reachable from LuaJIT here, say so and write
      `ABANDON: G7 <reason>` — do not check this box on a code reading.
  EVIDENCE: pending

<!--
G7 is the honest-difficulty gate. The compositor's own Cairo is reached through
C bindings that L3-LUA has not written yet, so proving a shape draws may not be
possible from Lua alone in this leaf. Attempting it and reporting the obstacle
is worth more than a checkbox: it tells L3-LUA what its first integration test
has to cover.
-->
