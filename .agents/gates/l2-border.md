# Gates: L2-BORDER — state resolution and asymmetric rendering

Scope: tasks.md T033-T038. Contract:
`specs/001-scriptable-decorations/contracts/config-keys.md` §1, data-model E-02.

Depends on L1-BW and L2-CONFIG.

- [ ] G1: resolution lives in its own header, included after parse_config.h
  CHECK: ls src/deco/border.h && grep -c "deco/border.h" src/mango.c
  EXPECT: /^1\s*$/m
  EVIDENCE: pending

- [ ] G2: reserved space is the max across states, so it cannot depend on focus
  CHECK: grep -c "MANGO_MAX\|max" src/deco/border.h
  EXPECT: /^[1-9]/
  EVIDENCE: pending

- [ ] G3: **Gate 2.** `borderpx=8 2 2 2` with `border_radius=6` renders an 8px
      top and three 2px edges.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/asym.conf --out /tmp/gb3.png --clients 1 >/dev/null 2>&1 && ./tools/measure-border.py /tmp/gb3.png --color ff00ff
  EXPECT: top=8 right=2 bottom=2 left=2
  EVIDENCE: pending

- [ ] G4: the corner rule. A corner is rounded only where its two adjoining
      edges have equal drawn width, so `8 2 2 2` rounds the bottom two and
      mitres the top two.
  CHECK: ./tools/measure-border.py /tmp/gb3.png --color ff00ff
  EXPECT: corners=square,square,round,round
  EVIDENCE: pending

- [ ] G5: monitor-edge suppression still composes rather than being replaced
  EVIDENCE: pending

- [ ] G6: **Gate 3, the one most likely to fail silently.** `borderpx=0` with
      `focusborderpx=3`: moving focus between two tiled windows must not move
      either window's content origin by one pixel. Reserved space is the max
      across states; only the drawn width changes.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/perstate.conf --out /tmp/gb6a.png --clients 2 >/dev/null 2>&1; bash tools/gate-run.sh --conf tools/gate-conf/perstate.conf --dispatch focusstack,1 --out /tmp/gb6b.png --clients 2 >/dev/null 2>&1; diff /tmp/gb6a.geom /tmp/gb6b.geom | grep -c "geom=" 
  EXPECT: /^0\s*$/m
  EVIDENCE: pending

- [ ] G7: uniform configs still produce the baseline exactly
  CHECK: bash tools/gate-suite.sh /tmp/g-l2bdr 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: pending

- [ ] G8: documentation updated in the same change (T039-T041), including the
      broken `mango.set_config("border_width", "2")` example at README.md:170,
      which names a key in neither whitelist and passes a string where an
      integer is required
  CHECK: grep -c "border_width" README.md
  EXPECT: /^0\s*$/m
  EVIDENCE: pending

<!--
G6's diff compares the geometry dumps, not the pixels, because the two captures
*should* differ in pixels: the focused window's border colour moves. What must
not change is any client's x, y, width or height.
-->
