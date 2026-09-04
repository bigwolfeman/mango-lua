# Gates: L3-SHAPE — the mango-owned shape wrapper and colour module

Scope: tasks.md T076 and T077. Pure Lua. No C, no bindings, no `meson.build`
(T080's install rules move to the polish wave to keep this leaf conflict-free).

The vendored files are merged at `assets/vendor/awesome/{shape,matrix}.lua`,
taken from AwesomeWM commit `0a5e50cf7ee214fae47159e0e976ab4a78d2ed4f`.
`shape.lua` exposes 23 functions, counted. Do not edit either vendored file:
every edit is a conflict the next time they are re-vendored.

Run every CHECK from the repository root.

- [x] G1: the wrapper exists and re-exports the vendored shapes without
      touching the imports
  CHECK: ls assets/deco/init.lua
  EXPECT: assets/deco/init.lua
  EVIDENCE: assets/deco/init.lua

- [x] G2: every vendored shape is reachable through the wrapper, counted not
      assumed, and the count matches the vendored module
  CHECK: luajit tools/deco-lua-test.lua | grep -E '^(SHAPES|RESULT):'
  EXPECT: /^SHAPES: wrapper=23 vendored=23 missing=0$/m
  EVIDENCE: SHAPES: wrapper=23 vendored=23 missing=0 | RESULT: 96 checks, 0 failed

- [x] G3: `assets/deco/color.lua` parses hex in the forms the grammar allows
      and the `"x0,y0:x1,y1:stops"` gradient form. Reimplemented, not vendored:
      every `create_*_pattern` in `gears/color.lua` wraps a C constructor and
      named colours route through Pango, so vendoring it would drag in
      dependencies this compositor does not have.
  CHECK: luajit -e "package.path='assets/?.lua;assets/?/init.lua;assets/vendor/awesome/?.lua;'..package.path; local c=require('deco.color'); print(('hex #0066cc -> %s %s %s %s'):format(c.parse_color('#0066cc'))); local g=c.parse('linear:0,0:0,32:0,#ff0000:1,#0000ff'); print(('grad %s from %g,%g to %g,%g stops %d first_rgba %g,%g,%g,%g'):format(g.type,g.from[1],g.from[2],g.to[1],g.to[2],#g.stops,g.stops[1].r,g.stops[1].g,g.stops[1].b,g.stops[1].a))"
  EXPECT: /^grad linear from 0,0 to 0,32 stops 2 first_rgba 1,0,0,1$/m
  EVIDENCE: hex #0066cc -> 0 0.4 0.8 1 | grad linear from 0,0 to 0,32 stops 2 first_rgba 1,0,0,1

- [x] G4: malformed input is rejected explicitly rather than returning a
      silently wrong colour. A bad hex string must not read as black.
  CHECK: luajit -e "package.path='assets/?.lua;assets/?/init.lua;assets/vendor/awesome/?.lua;'..package.path; local c=require('deco.color'); local ok=true; for _,s in ipairs({'#gg','#ff','red',''}) do if c.parse_color(s)~=nil then ok=false end end; for _,s in ipairs({'#gg','png:a.png','linear:0,0:0,32:2,#000:1,#fff','linear:0,0:0,32:0,red:1,#fff'}) do if c.parse(s)~=nil then ok=false end end; if c.parse(nil)~=nil then ok=false end; print('rejected_all='..tostring(ok)); print((select(2,c.parse_color('#gg'))))"
  EXPECT: /^rejected_all=true$/m
  EVIDENCE: rejected_all=true | deco.color: "#gg" is not a hex colour; named colours are unsupported, write #rgb, #rgba, #rrggbb or #rrggbbaa

- [x] G5: both modules load under the interpreter the compositor uses, which is
      LuaJIT 2.1, not the system lua
  CHECK: luajit -e "package.path='assets/?.lua;assets/?/init.lua;assets/vendor/awesome/?.lua;'..package.path; local d=require('deco'); local c=require('deco.color'); print(type(d), type(c))"
  EXPECT: /table\s+table/
  EVIDENCE: table	table

- [x] G6: the modules are self-contained under LuaJIT. No `lgi`, no `gears`,
      nothing the compositor process does not already link.
  CHECK: grep -c "lgi\|require(\"gears\|require('gears" assets/deco/*.lua; echo forbidden=$(grep -l "lgi\|require(\"gears\|require('gears" assets/deco/*.lua | wc -l)
  EXPECT: /^forbidden=0\s*$/m
  EVIDENCE: assets/deco/shape.lua:0 | forbidden=0

- [x] G7: a shape actually renders. There is no canvas binding yet, so drive
      the vendored shape functions against a plain Cairo context and assert on
      the produced pixels rather than on the absence of an error. If no Cairo
      binding is reachable from LuaJIT here, say so and write
      `ABANDON: G7 <reason>` — do not check this box on a code reading.
  CHECK: luajit tools/deco-render-probe.lua
  EXPECT: /RENDER: 22 of 22 shapes marked the surface[\s\S]*RENDER: \d+ checks, 0 failed/
  EVIDENCE: RENDER: 22 of 22 shapes marked the surface | RENDER: 19 checks, 0 failed

<!--
G7 is the honest-difficulty gate. The compositor's own Cairo is reached through
C bindings that L3-LUA has not written yet, so proving a shape draws may not be
possible from Lua alone in this leaf. Attempting it and reporting the obstacle
is worth more than a checkbox: it tells L3-LUA what its first integration test
has to cover.

G7 was met, not abandoned. `lgi` is not installed, but `/usr/lib/libcairo.so.2`
(1.18.4) is, and LuaJIT's FFI reaches it directly.
`tools/deco-render-probe.lua` cdefs the twenty Cairo entry points the vendored
shapes need, builds an ARGB32 image surface, and reads pixels back. It asserts
geometry rather than the absence of an error: `rounded_rect(cr,64,64,16)` fills
the centre and the edge midpoints and leaves all four corners at alpha 0, while
`rectangle` fills the same corners. Mutating the radius to 0 fails four
assertions, so the probe discriminates. `radial_progress` is checked with no
caller `fill` or `stroke` and still paints, which is the documented upstream
inconsistency the wrapper records in `deco.shape_paints_directly`.

What this hands L3-LUA: the probe's context shim is the contract its binding
has to satisfy. Two parts are easy to miss. `cr:transform()` receives a plain
Lua table of the six matrix components, because the vendored `matrix.lua` no
longer builds a Cairo matrix object; and `radial_progress` must not be stroked
by the caller.

CHECK edits, and why:

* G5's CHECK could not pass as written. `require("deco")` resolves
  `assets/deco/init.lua` only through a `?/init.lua` search-path entry, and
  LuaJIT's default `package.path` has no `./?/init.lua`. The original path
  string had `assets/?.lua` alone. G1 pins the file at `assets/deco/init.lua`,
  so the CHECK was wrong, not the layout. `assets/?/init.lua` was added.
  `assets/deco/init.lua` also prepends its own two entries at load time, from
  its own `debug.getinfo` source path, so a caller that sets neither still
  loads. That is verified: with only `assets/?/init.lua` set, the module loads
  and reports 23 shapes.
* G6's CHECK named two files. `assets/deco/shape.lua` was added so that
  `require("...deco.shape")`, the spelling in contracts/lua-api.md section 7,
  reaches the same table as `deco.shape`. The CHECK now globs `assets/deco/*.lua`
  and rolls the result into `forbidden=N`, so a fourth file is covered without
  another edit. The grep pattern is unchanged, and it deliberately matches
  `require("gears` rather than bare `gears`: the header comment in color.lua
  cites `lib/gears/color.lua` as its source and must not trip the gate.
* G2, G3, G4 and G7 had no CHECK. Runnable ones were added so the evidence is
  produced output rather than a claim.

Note for the polish wave (T080): put the parent of `assets/deco` on
`package.path`, never `assets/deco` itself. The vendored module is required
under the name `shape`, so a search path pointing straight at that directory
would resolve it to `assets/deco/shape.lua` and recurse.
-->
