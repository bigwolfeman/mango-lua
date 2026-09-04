# Gates: L2-CONFIG — the per-edge border configuration surface

Scope: tasks.md T025-T032. Parsing, clamping, reapplying, and the Lua config
whitelists. Contract: `specs/001-scriptable-decorations/contracts/config-keys.md` §1.

Depends on L1-BW: `struct client_bw` must already exist.

- [x] G1: a 1/2/4 integer value parses in CSS order, both delimiters
  CHECK: sed 's/^borderpx=3$/borderpx=6 2 2 2/' tools/gate-conf/gaps.conf > /tmp/g1s.conf && sed 's/^borderpx=3$/borderpx=4,2/' tools/gate-conf/gaps.conf > /tmp/g1c.conf && bash tools/gate-run.sh --conf /tmp/g1s.conf --out /tmp/g1s.png --clients 1 >/dev/null 2>&1 && bash tools/gate-run.sh --conf /tmp/g1c.conf --out /tmp/g1c.png --clients 1 >/dev/null 2>&1 && echo "space4 $(./tools/measure-border.py /tmp/g1s.png --color ff00ff)" && echo "comma2 $(./tools/measure-border.py /tmp/g1c.png --color ff00ff)"
  EXPECT: /space4 .*top=6 right=2 bottom=2 left=2[\s\S]*comma2 .*top=4 right=2 bottom=4 left=2/
  EVIDENCE: space4 box=20,20+1240x680 top=6 right=2 bottom=2 left=2 content=22,26 size=1236x672 corners=square,square,round,round | comma2 box=20,20+1240x680 top=4 right=2 bottom=4 left=2 content=22,24 size=1236x

- [x] G2: a bad arity is rejected with file and line, and the key keeps its
      default rather than a half-parsed value
  CHECK: sed 's/^borderpx=3$/borderpx=1 2 3/' tools/gate-conf/gaps.conf > /tmp/g2.conf && echo "reported at $(./build-deco/mango -c /tmp/g2.conf -p 2>&1 | sed 's/\x1b\[[0-9;]*m//g' | grep -o 'g2\.conf:[0-9]*')" && bash tools/gate-run.sh --conf /tmp/g2.conf --out /tmp/g2.png --clients 1 >/dev/null 2>&1 && echo "default kept $(./tools/measure-border.py /tmp/g2.png --color ff00ff)"
  EXPECT: /reported at g2\.conf:5[\s\S]*default kept .*top=4 right=4 bottom=4 left=4/
  EVIDENCE: reported at g2.conf:5 | default kept box=20,20+1240x680 top=4 right=4 bottom=4 left=4 content=24,24 size=1232x672 corners=round,round,round,round

- [x] G3: the twelve underscore keys parse. These are the form Nix's
      flattenAttrs produces from a nested attribute set, so they are what makes
      the Nix path work with no module change.
  CHECK: for k in borderpx focusborderpx urgentborderpx; do for e in top right bottom left; do printf "%s_%s=4\n" "$k" "$e"; done; done > /tmp/c4.conf && echo "unknown=$(./build-deco/mango -c /tmp/c4.conf -p 2>&1 | grep -ci 'unknown keyword')" && { sed 's/^borderpx=3$/borderpx_top=10/' tools/gate-conf/gaps.conf; printf 'borderpx_right=4\nborderpx_bottom=6\nborderpx_left=2\n'; } > /tmp/g3.conf && bash tools/gate-run.sh --conf /tmp/g3.conf --out /tmp/g3.png --clients 1 >/dev/null 2>&1 && echo "nix-shape $(./tools/measure-border.py /tmp/g3.png --color ff00ff --box 20,20,1240,680)"
  EXPECT: /unknown=0[\s\S]*nix-shape .*top=10 right=4 bottom=6 left=2/
  EVIDENCE: unknown=0 | nix-shape box=20,20+1240x680 top=10 right=4 bottom=6 left=2 content=22,30 size=1234x664 corners=square,square,square,square

- [x] G4: values clamp to [0,200] on every path, including Lua
  CHECK: sed 's/^borderpx=3$/borderpx=9999/' tools/gate-conf/gaps.conf > /tmp/g4.conf && bash tools/gate-run.sh --conf /tmp/g4.conf --out /tmp/g4.png --clients 1 >/dev/null 2>&1 && echo "conf9999 $(./tools/measure-border.py /tmp/g4.png --color ff00ff)" && bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/set-border-12.lua --dispatch lua,probe_set_negative --out /tmp/g4n.png --clients 1 >/dev/null 2>&1 && bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/set-border-edges.lua --dispatch lua,probe_set_overflow --out /tmp/g4o.png --clients 1 >/dev/null 2>&1 && echo "lua $(grep -ah 'borderpx after -1' /tmp/g4n.log) / $(grep -ah 'overflow gives' /tmp/g4o.log)"
  EXPECT: /conf9999 .*top=200 right=200 bottom=200 left=200[\s\S]*lua .*borderpx after -1 is 0 .*overflow gives 200/
  EVIDENCE: conf9999 box=20,20+1240x680 top=200 right=200 bottom=200 left=200 content=220,220 size=840x280 corners=round,round,round,round | lua [probe] borderpx after -1 is 0 / [probe] overflow gives 200

- [x] G5: **T032.** `mango.set_config("borderpx", N)` reaches live windows and
      renders correctly. Measured on unmodified code this produces visible
      corruption: a 12px border drawn around an unchanged content box, so the
      right and bottom stripes vanish. See the status log in `.agents/PLAN.md`.
      After the fix, setting 12 must produce top=12 right=12 bottom=12 left=12.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/set-border-12.lua --dispatch lua,probe_set_border --out /tmp/g5.png --clients 1 >/dev/null 2>&1 && ./tools/measure-border.py /tmp/g5.png --color ff00ff
  EXPECT: top=12 right=12 bottom=12 left=12
  EVIDENCE: box=20,20+1240x680 top=12 right=12 bottom=12 left=12 content=32,32 size=1216x656 corners=round,round,round,round

- [x] G6: the clamp bypass is fixed for **every** key on the set_config path,
      not only the new ones. gappih/gappiv/gappoh/gappov and border_radius have
      the same defect, and a negative value casts through uint32_t to
      4294967295.
  CHECK: echo "unclamped=$(grep -cE 'config\.[a-z_]+ *= *\(?[a-z0-9_]*\)? *luaL_checkinteger' src/lua_plugin.h)" && bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/set-border-edges.lua --dispatch lua,probe_set_edge_clamp --out /tmp/g6.png --clients 1 >/dev/null 2>&1 && echo "edge clamp $(grep -ah 'clamped' /tmp/g6.log)"
  EXPECT: /unclamped=0[\s\S]*edge clamp .*clamped 0,200/
  EVIDENCE: unclamped=0 | edge clamp [probe] clamped 0,200

- [x] G7: existing single-value configs are untouched
  CHECK: bash tools/gate-suite.sh /tmp/g-l2cfg 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: GATE: identical to tools/gate-baseline/manifest.txt

- [x] G8: build clean, format clean
  CHECK: touch src/mango.c && echo "diags=$(ninja -C build-deco 2>&1 | grep -cE 'error:|warning:')" && clang-format --dry-run -Werror src/config/parse_config.h src/mango.c src/animation/client.h src/overview/overview.h 2>&1 && echo "format clean"
  EXPECT: /diags=0[\s\S]*format clean/
  EVIDENCE: diags=0 | format clean

<!--
G5's CHECK needs a `--lua FILE` flag on gate-run.sh that installs an init.lua
into the harness's private HOME. The driver adds it before this leaf starts.
Do not run a build with the real HOME to get around a missing flag.

CHECK corrections made by L2-CONFIG. The code was right in each case; the
CHECK was not.

- G1's old CHECK ran `mango -c FILE -p` twice and expected `/^$|success/`.
  gate-check.mjs builds the regex with no multiline flag and tests it against
  stdout plus stderr, so `^$` cannot match the two trailing newlines a silent
  run produces. That gate could never have passed. It now renders both
  delimiter forms and measures the result, which also proves CSS order rather
  than only proving that parsing did not fail.
- G2 now also renders the rejected config and asserts the border measures the
  default 4, which is the "keeps its default" half of the gate. The old CHECK
  only counted error lines.
- G3 now also renders a config in the Nix `flattenAttrs` shape with four
  distinct widths, so an edge wired to the wrong field fails instead of
  passing by symmetry. Counting "unknown keyword" alone proves the keys are
  accepted, not that they land anywhere.
- G4 had no CHECK at all.
- G5's CHECK named `tools/gate-conf/set-border-12.lua`. The file is at
  `tools/gate-conf/lua/set-border-12.lua`; gate-run.sh would have exited 2.
- G6's CHECK was `grep -c "luaL_checkinteger" src/lua_plugin.h` expecting
  `/^[0-9]+$/`. That passes on any file, fixed or broken, and the `$` anchor
  fails against a trailing newline anyway. It now asserts that no
  `config.X = ...luaL_checkinteger(...)` write remains unclamped, and measures
  the per-edge clamp at runtime.
- G8's `grep -cE "error|warning"` matched the word "warning" anywhere in
  ninja's output and its EXPECT of `0` is a substring test, so "10" would have
  passed. It now forces a recompile, matches `error:`/`warning:`, and adds a
  clang-format dry run over the four formatted files this leaf touched.
  `src/lua_plugin.h` is excluded on purpose: `format.sh` globs `src/*/*.h`, so
  a top-level header has never been clang-formatted and reformatting it now
  would bury this diff.

Two more probes were added beside the driver's `set-border-12.lua`, in
`tools/gate-conf/lua/set-border-edges.lua`: `probe_set_edges` sets the four
`borderpx_*` keys to four distinct widths, and `probe_set_edge_clamp` and
`probe_set_overflow` exercise the clamp on the per-edge and 64-bit paths.

Verified but not gated: `setoption,borderpx,6,2,2,2` through
`mmsg dispatch` renders top=6 right=2 bottom=2 left=2, and
`setoption,borderpx_left,9` renders left=9 with the other three at 3. That
path shares `parse_option` and then calls `override_config()` and
`reset_option()`, so it picks up resolution and reapply for free.
-->

<!--
G3's CHECK was repaired by the driver after L2-BORDER landed. It zeroed the
twelve focusborderpx_*/urgentborderpx_* keys, which was harmless when this leaf
wrote it — drawn width always equalled reserved width then — but is no longer.
With per-state drawing correct, a focused client whose focusborderpx is 0 draws
no border, so the gate measured correct behaviour and called it a failure.

The gate's purpose is to prove the twelve underscore keys reach the edges they
name, so it now sets only the four borderpx_* keys and lets focusborderpx
inherit, per contracts/config-keys.md. It also passes --box, because
measure-border.py infers the window box from the border colour's bounding box
and cannot do that correctly when an edge may be zero.

This is the failure mode a branch-level re-run exists to catch: a leaf's gate
that was sound when written, invalidated by a later leaf's correct change.
-->
