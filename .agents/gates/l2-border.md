# Gates: L2-BORDER — state resolution and asymmetric rendering

Scope: tasks.md T033-T041. Contract:
`specs/001-scriptable-decorations/contracts/config-keys.md` §1, data-model E-02.

Depends on L1-BW and L2-CONFIG.

- [x] G1: resolution lives in its own header, included after parse_config.h
  CHECK: ls src/deco/border.h && grep -c "deco/border.h" src/mango.c
  EXPECT: /^1\s*$/m
  EVIDENCE: src/deco/border.h | 1

- [x] G2: reserved space is the max across states, so it cannot depend on focus
  CHECK: ./tools/probe/urgent-state.sh /tmp/gb2.png 2>&1 | tail -1
  EXPECT: /^urgent-state PASS: focus draws 8, urgent draws 5, both content rows at y=28$/m
  EVIDENCE: urgent-state PASS: focus draws 8, urgent draws 5, both content rows at y=28

- [x] G3: **Gate 2.** `borderpx=8 2 2 2` with `border_radius=6` renders an 8px
      top and three 2px edges.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/asym.conf --out /tmp/gb3.png --clients 1 >/dev/null 2>&1 && ./tools/measure-border.py /tmp/gb3.png --color ff00ff
  EXPECT: /\btop=8 right=2 bottom=2 left=2 content=22,28\b/m
  EVIDENCE: box=20,20+1240x680 top=8 right=2 bottom=2 left=2 content=22,28 size=1236x670 corners=square,square,round,round

- [x] G4: the corner rule. A corner is rounded only where its two adjoining
      edges have equal drawn width, so `8 2 2 2` rounds the bottom two and
      mitres the top two.
  CHECK: ./tools/measure-border.py /tmp/gb3.png --color ff00ff
  EXPECT: /corners=square,square,round,round$/m
  EVIDENCE: box=20,20+1240x680 top=8 right=2 bottom=2 left=2 content=22,28 size=1236x670 corners=square,square,round,round

- [x] G5: monitor-edge suppression still composes rather than being replaced
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/edge.conf --out /tmp/gb5.png --clients 3 >/dev/null 2>&1; echo "on=$(./tools/measure-border.py /tmp/gb5.png --color ff00ff | grep -o 'corners=.*') off=$(./tools/measure-border.py /tmp/gb5.png --color 00ffff | grep -o 'corners=.*')"
  EXPECT: /^on=corners=square,square,round,round off=corners=square,square,round,square$/m
  EVIDENCE: on=corners=square,square,round,round off=corners=square,square,round,square

- [x] G6: **Gate 3, the one most likely to fail silently.** `borderpx=0` with
      `focusborderpx=3`: moving focus between two tiled windows must not move
      either window's content origin by one pixel. Reserved space is the max
      across states; only the drawn width changes.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/perstate.conf --out /tmp/gb6a.png --clients 2 >/dev/null 2>&1; bash tools/gate-run.sh --conf tools/gate-conf/perstate.conf --dispatch focusstack,1 --out /tmp/gb6b.png --clients 2 >/dev/null 2>&1; echo "moved=$(diff <(sed 's/ focus=[01]//' /tmp/gb6a.geom | sort) <(sed 's/ focus=[01]//' /tmp/gb6b.geom | sort) | grep -c 'geom=') unfocusedpx=$(./tools/measure-border.py /tmp/gb6a.png --color 00ffff 2>&1 | grep -c 'no pixels')"
  EXPECT: /^moved=0 unfocusedpx=1$/m
  EVIDENCE: moved=0 unfocusedpx=1

- [x] G7: uniform configs still produce the baseline exactly
  CHECK: bash tools/gate-suite.sh /tmp/g-l2bdr 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: GATE: identical to tools/gate-baseline/manifest.txt

- [x] G8: documentation updated in the same change (T039-T041), including the
      broken `mango.set_config("border_width", "2")` example at README.md:170,
      which names a key in neither whitelist and passes a string where an
      integer is required
  CHECK: grep -c "border_width" README.md
  EXPECT: /^0\s*$/m
  EVIDENCE: 0

<!--
Two CHECK lines were rewritten by this leaf. Both were wrong about the code,
not the other way round.

G2 was `grep -c "MANGO_MAX\|max" src/deco/border.h`, which a prose comment
containing the word "maximum" satisfies. It asserted nothing. It now runs
tools/probe/urgent-state.sh against tools/gate-conf/urgent.conf, where the
three states are deliberately different — `borderpx=2`, `focusborderpx=8 2 2 2`,
`urgentborderpx=5` — so reserved is `{top 8, right 5, bottom 5, left 5}` and
every edge of it comes from a different state. The probe asserts that the
focused window draws 8 on top, the urgent one draws 5, and both put their
content on the same row. That is the property G2 names, measured.

The urgent state has no dispatch command and no Lua setter. The probe reaches
it the only way a real client can: foot sends an xdg-activation request on BEL
when `[bell] urgent=yes` and the window has lost focus, and `focus_on_activate=0`
keeps mango's urgent() marking the window instead of focusing it.

G6's diff compares the geometry dumps, not the pixels, because the two captures
*should* differ in pixels: the focused window's border colour moves. What must
not change is any client's x, y, width or height. The original CHECK diffed the
dumps raw, but every line of a dump carries a `focus=` flag that inverts by
construction when focus moves, so it counted 4 differing lines on correct code
and could never pass. It now strips `focus=` and sorts before diffing, which
isolates exactly x, y, width and height. It also asserts that the unfocused
window draws nothing at all, without which G6 would pass on code that ignored
the per-state width entirely.

G5 had no CHECK. The suppression in set_client_corner_location() fires on a
window hanging *past* a monitor edge by at least border_radius, not on one
merely touching it, so no existing scenario reached it. tools/gate-conf/edge.conf
uses the scroller layout with three clients to push two of them off the left
edge. In one capture the on-screen window reads `square,square,round,round`
(the per-edge rule alone) and the off-screen one reads `square,square,round,square`
— the same per-edge result with bottom-left additionally squared by the
monitor-edge rule. One capture, both rules, neither replacing the other.
-->
