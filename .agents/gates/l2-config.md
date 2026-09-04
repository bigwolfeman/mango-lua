# Gates: L2-CONFIG — the per-edge border configuration surface

Scope: tasks.md T025-T032. Parsing, clamping, reapplying, and the Lua config
whitelists. Contract: `specs/001-scriptable-decorations/contracts/config-keys.md` §1.

Depends on L1-BW: `struct client_bw` must already exist.

- [ ] G1: a 1/2/4 integer value parses in CSS order, both delimiters
  CHECK: printf 'borderpx=6 2 2 2\n' > /tmp/c1.conf && ./build-deco/mango -c /tmp/c1.conf -p 2>&1 | tail -2; printf 'borderpx=6,2\n' > /tmp/c2.conf && ./build-deco/mango -c /tmp/c2.conf -p 2>&1 | tail -2
  EXPECT: /^$|success/
  EVIDENCE: pending

- [ ] G2: a bad arity is rejected with file and line, and the key keeps its
      default rather than a half-parsed value
  CHECK: printf 'borderpx=1 2 3\n' > /tmp/c3.conf && ./build-deco/mango -c /tmp/c3.conf -p 2>&1 | grep -ci "borderpx"
  EXPECT: /^[1-9]/
  EVIDENCE: pending

- [ ] G3: the twelve underscore keys parse. These are the form Nix's
      flattenAttrs produces from a nested attribute set, so they are what makes
      the Nix path work with no module change.
  CHECK: for k in borderpx focusborderpx urgentborderpx; do for e in top right bottom left; do printf "%s_%s=4\n" "$k" "$e"; done; done > /tmp/c4.conf && ./build-deco/mango -c /tmp/c4.conf -p 2>&1 | grep -ci "unknown keyword"
  EXPECT: 0
  EVIDENCE: pending

- [ ] G4: values clamp to [0,200] on every path, including Lua
  EVIDENCE: pending

- [ ] G5: **T032.** `mango.set_config("borderpx", N)` reaches live windows and
      renders correctly. Measured on unmodified code this produces visible
      corruption: a 12px border drawn around an unchanged content box, so the
      right and bottom stripes vanish. See the status log in `.agents/PLAN.md`.
      After the fix, setting 12 must produce top=12 right=12 bottom=12 left=12.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/set-border-12.lua --dispatch lua,probe_set_border --out /tmp/g5.png --clients 1 >/dev/null 2>&1 && ./tools/measure-border.py /tmp/g5.png --color ff00ff
  EXPECT: top=12 right=12 bottom=12 left=12
  EVIDENCE: pending

- [ ] G6: the clamp bypass is fixed for **every** key on the set_config path,
      not only the new ones. gappih/gappiv/gappoh/gappov and border_radius have
      the same defect, and a negative value casts through uint32_t to
      4294967295.
  CHECK: grep -c "luaL_checkinteger" src/lua_plugin.h
  EXPECT: /^[0-9]+$/
  EVIDENCE: pending

- [ ] G7: existing single-value configs are untouched
  CHECK: bash tools/gate-suite.sh /tmp/g-l2cfg 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: pending

- [ ] G8: build clean, format clean
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning"
  EXPECT: 0
  EVIDENCE: pending

<!--
G5's CHECK needs a `--lua FILE` flag on gate-run.sh that installs an init.lua
into the harness's private HOME. The driver adds it before this leaf starts.
Do not run a build with the real HOME to get around a missing flag.
-->
