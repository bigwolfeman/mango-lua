# Gates: L4-MOTION — decoration settle animation and paint budget

Scope: tasks.md T083-T091. Contract: `contracts/config-keys.md` §2.

**T082 is already settled by execution, not by hand-tracing.**
`tools/probe/curve-probe.sh` measured `find_animation_curve_at()` returning
`0.011718170538` for every negative `t` **and for `t = 0.0`**: `up` starts at
`BAKED_POINTS_COUNT - 1` and the loop returns `baked_points[up].y`, so index 0
is unreachable and the function has **no input that yields zero**. The delay
must gate before the easing call. Do not fold it into a progress value.

Run these with `--timeout 300`. Every motion check rebuilds the tree with a
spliced-in decoration first, because there is no Lua binding yet, and a rebuild
alone is about 35 seconds.

- [x] G1: settle config keys parse and clamp per contracts/config-keys.md §2
  CHECK: bash tools/probe/settle-config.sh 2>&1 | tail -1
  EXPECT: /^SETTLE CONFIG: all checks passed\s*$/m
  EVIDENCE: SETTLE CONFIG: all checks passed
      DECOCFG duration=500 delay=0 threshold=25 budget=32 curve=0.4600,1.0000,0.2900,0.9900
      ok duration follows animation_duration_move=900 -> duration=900; explicit deco_settle_duration=120 wins
      ok clamps high: duration=2000 delay=500 threshold=100 budget=256
      ok clamps low/negative: duration=0 delay=0 threshold=1 budget=1
      SETTLE CONFIG: all checks passed   (--mutate removes the delay clamp -> 2 FAILs, detected)

- [x] G2: **T085.** The tick hangs off `client_draw_frame()` beside
      `client_apply_focus_opacity`, **not** `client_apply_clip`, which sits
      below the `if (!c->need_output_flush) return ...` early return and is
      therefore never reached once motion ends.
      **`client_apply_focus_opacity` is called TWICE in that function** — once
      in the early-return path and once at the end of the normal path. A settle
      added beside only one of them fires in only one state, and the state it
      would miss is the idle one the settle exists for. Two leaves have already
      been bitten by this early return; L2-CANVAS hit it with
      `decoration_redraw()`.
  CHECK: bash tools/probe/settle-motion.sh --only idle 2>&1 | tail -6
  EXPECT: /three distinct positions with the window idle throughout/m
  EVIDENCE: ok   three distinct positions with the window idle throughout | SETTLE MOTION: all checks passed
      t+0.4 493,285+702x24 | t+1.0 565,357+702x24 | t+1.6 568,360+702x24
      ok three distinct positions with the window idle throughout
      --mutate noflush (tick stops raising need_output_flush): 16,0+1261x5 three times,
      FAIL the settle stopped advancing while the window was idle -> detected.
      The tick runs ABOVE the gate, so it fires in both states, and its result is
      OR-ed in beside BOTH client_apply_focus_opacity calls. See the comment block.

- [x] G3: **T086.** The delay gates **before** the easing call, skipping the
      tick entirely while elapsed is below the delay.
  CHECK: bash tools/probe/settle-motion.sh --only delay 2>&1 | tail -6
  EXPECT: /ok +held at the pre-move box during the delay/m
  EVIDENCE: ok   settled box moved away from it: 569,361+702x24 | SETTLE MOTION: all checks passed
      before move 429,221+702x24 | 0.30s into a 0.5s delay 429,221+702x24 | settled 569,361+702x24
      --mutate nogate (delay folded into t, the D-08 mistake): 0.30s in reads 430,222+702x24.
      A 140px move times find_animation_curve_at's 0.0117 floor is 1.6px, so the
      predicted 1px jump is exactly what the mutation produced. Detected.

- [x] G4: **T087.** The settle fires from all three paths that end motion: the
      completion block, the `animations=false` branch, and the `grabc` path in
      `resize()`. A settle hooked only to the completion block silently does
      nothing while dragging, which is exactly when a user notices.
  CHECK: bash tools/probe/settle-motion.sh --only arm 2>&1 | tail -6
  EXPECT: /ok +path 3 grab-drag: [1-9][0-9]* arm\(s\)/m
  EVIDENCE: ok   path 3 grab-drag: 20 arm(s) | SETTLE MOTION: all checks passed
      ok path 1 animation-complete: 1 arm(s)
      ok path 2 animations-off: 1 arm(s)
      ok path 3 grab-drag: 20 arm(s)   (one per drag step; the last one settles)
      --mutate oneside (arm only from the completion block): paths 2 and 3 report 0. Detected.

- [x] G5: **T088.** The settle is ordered **before** `client_draw_border`,
      which mutates `c->bw` in place and whose result `client_draw_shadow`,
      `client_draw_shield` and `client_draw_blur` all read.
  CHECK: bash tools/probe/settle-order.sh 2>&1 | tail -1
  EXPECT: /^SETTLE ORDER: all three orderings hold\s*$/m
  EVIDENCE: SETTLE ORDER: all three orderings hold
      client_draw_frame: tick line 1713 precedes client_apply_clip line 1726
      animations=0 branch: arm line 1016 precedes client_draw_border line 1018
      grabc branch: arm line 1486 precedes client_draw_border line 1488, same block
      --mutate (arm moved below the grabc border call): FAIL, detected.

- [x] G6: **T089.** A stretchable decoration scales its node without
      repainting; a non-stretchable one repaints when size drifts past
      `deco_repaint_threshold`, capped at 5 repaints per gesture. Count from an
      instrumented log line, not by eye.
  CHECK: echo "fast=$(bash tools/probe/settle-motion.sh --only repaint 2>&1 | grep -c 'SETTLE MOTION: all checks passed') slow=$(bash tools/probe/settle-motion.sh --only slowdrag 2>&1 | grep -c 'SETTLE MOTION: all checks passed')"
  EXPECT: /^fast=1 slow=1\s*$/m
  EVIDENCE: fast=1 slow=1
      Fast drag, 60 steps inside one dispatch: top(stretch=none) repaints 4 times,
      at 956, 695, 514 and the closing 175 (final=1). bottom(stretch=both)
      repaints once, the closing 175 only: it scaled all the way down.
      Slow drag, 20 steps 0.3s apart, six seconds of gesture, settle_duration=200
      so a settle finishes between every pair of steps: 1 drag start, 1 drag end,
      4 repaints. --mutate nocap: 7 repaints on the fast drag, FAIL wanted 1..5.
      --mutate pergesture: 22 repaints on the slow drag, roughly one per step.

      The slow drag scenario exists because the first implementation FAILED it,
      and failed it only under load. `redraws_this_gesture` was reset whenever a
      settle completed, and on a loaded machine settles complete between drag
      steps, so the cap restarted several times inside one gesture: 8 repaints
      measured during a back-to-back gate-check run against 4 on an idle one.
      FR-023 says five "regardless of that gesture's duration". A drag is now one
      gesture for as long as the client is `grabc`, and the closing repaint waits
      for the grab to be released.

- [x] G7: **T090.** Beyond `deco_paint_budget`, repaints defer to a later frame
      and a warning names the decoration. Frame rate wins over freshness.
  CHECK: bash tools/probe/settle-motion.sh --only budget 2>&1 | tail -5
  EXPECT: /ok +the warning names the decoration and its window/m
  EVIDENCE: ok   warnings rate limited: 5 over ~3s, not one per frame | SETTLE MOTION: all checks passed
      deco_paint_budget=1, two windows, four decorations, one drag:
      "deco-budget: deferring repaint of bottom decoration on 'sm-2' (gen 4): 1 paints
       already spent this frame, budget 1"
      5 warnings over ~3s, not one per frame: rate limited to 1/s per decoration.
      --mutate nobudget: 0 warnings, FAIL deferred nothing. Detected.

- [x] G8: nothing existing moved
  CHECK: echo "main=$(bash tools/gate-suite.sh /tmp/g-l4 2>/dev/null | tail -1 | grep -c 'GATE: identical') deco=$(bash tools/gate-deco.sh /tmp/g-l4d 2>/dev/null | tail -1 | grep -c 'DECO GATE: identical')"
  EXPECT: /^main=1 deco=1\s*$/m
  EVIDENCE: main=1 deco=1
      GATE: identical to tools/gate-baseline/manifest.txt        (7 scenarios)
      DECO GATE: identical to tools/gate-deco-baseline/manifest.txt  (3 scenarios)
      tools/probe/edge-mapping.sh also still passes: every edge measured the width it was given.
      Idle CPU with two decorations attached, 10s after a settle finished: 0.000s. No repaint loop.
      Three consecutive main-suite runs: identical, identical, identical.
      NOT mutation-tested by me: proving these suites can report DIFFERS from a
      code change costs a deliberately broken binary and two full suite runs.
      PLAN.md records the main suite doing exactly that during L1-BW
      verification, so the capability is established; I took it on that record.
      They CAN report DIFFERS, though, and did: see the harness note below.
      The EXPECT was wrong twice before it was right. First written as the bare
      string `DECO GATE: identical`, which String.includes satisfies on output
      whose FIRST line says `GATE: DIFFERS` - a border-suite regression, which is
      exactly what T088's ordering could cause, would have passed. Then as a
      two-anchor regex, which is sound but depends on the two lines arriving in
      that order. Now counted independently: both counts must be 1, so neither
      suite can hide behind the other. Falsified before being trusted: with
      `main=0 deco=1` and `main=1 deco=0` the EXPECT does not match.

- [x] G9: build clean
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error:|warning:"
  EXPECT: /^0\s*$/m
  EVIDENCE: 0
      A clean full rebuild (ninja -t clean; ninja) also exits 0 with 0 matching
      lines over all 45 targets, and ./format.sh is a no-op on the result.

<!--
Captures are byte-reproducible only once motion has settled. A mid-animation
capture was tried during Wave 0 and rejected: four runs gave three identical
sha256 values and one that diverged across a 775px region. Gate the settled
endpoint, and count intermediate repaints from an instrumented log line rather
than from pixels.

CHECKS CHANGED, AND WHY
-----------------------
Every gate arrived with `EVIDENCE: pending` and no CHECK, so all nine were
written here. Two of them do not measure the way the gate text implies, and
saying so is the point of this block.

G2. The gate asks for the tick "beside client_apply_focus_opacity", at both
call sites. It is implemented one step higher instead: the tick runs above the
`if (!c->need_output_flush)` gate, once, and its result is OR-ed into the return
at BOTH call sites. That is stronger than either literal placement and it avoids
a bug the literal one has. Above the gate it runs in both states, idle included;
beside the second call it would be a frame stale, because client_apply_clip()
has already drawn by then; beside the first only, it would never fire on a busy
frame. The property the gate is protecting - the settle keeps ticking once the
window has stopped - is measured directly by the `idle` scenario and broken on
demand by `--mutate noflush`.

G5 is a static ordering property, so it is checked statically, by line number in
the real source rather than by reading. There is no runtime observable: this
settle changes the decoration box, not c->bw, so nothing downstream of
client_draw_border() reads a different value either way. The ordering is still
required and still enforced, because a later settle that does touch c->bw would
inherit the call site.

MEASUREMENT MISTAKES MADE AND CORRECTED
---------------------------------------
Three of my own checks were wrong first, in the direction of passing:

  - `mango -c bad.conf -p | grep -q "Failed to parse"` reported the message as
    missing. `set -o pipefail` plus mango's exit code 1 on a bad config fails the
    pipeline whatever grep does. Same shape as the `nm | grep -q` SIGPIPE that
    inverted L1-CAIRO's ASan control.
  - `grep -c PATTERN file || echo 0` prints "0\n0" when there are no matches,
    because grep -c prints 0 *and* exits 1. Every arithmetic test downstream
    then failed with "integer expected" rather than reporting a count.
  - The trail and delay scenarios measured a decoration that was off-screen: a
    tiled window sits against the top of the work area, so its `top` decoration
    lands at a negative y. Both comparisons were "none" == "none", a pass on
    nothing. The scenarios now float the window into open space first, and
    drawn() refuses to compare a box that was never drawn. The budget scenario
    had the same shape of hole: its rate-limit check passed at 0 warnings.
  - The x11 poll I added to `tools/gate-run.sh` was "verified" by cutting the
    2.5 s sleep to 0.1 s and watching both clients still appear. That proved
    nothing: the negative control, with the poll ALSO removed, passed too,
    because the 2 s `$SETTLE` and 0.6 s that follow already cover xterm's
    startup on an idle machine. The real control delays xterm by a fixed 6 s.
    Without the poll the capture then records one client at
    `geom=20,20+1240x680`, which is the exact signature of the failure that
    started this; with the poll it records both at the baseline geometry.

WHAT THE FULL LEDGER RUN CAUGHT THAT SIX GREEN SCENARIOS DID NOT
---------------------------------------------------------------
Running the gates back to back, under the load of each other, failed two that
had passed individually. Both were worth having.

  G6 was a real defect. `redraws_this_gesture` reset on every settle
  completion, and a loaded machine completes settles BETWEEN drag steps, so one
  user gesture became several and the cap restarted in each: 8 repaints against
  a cap of 5. Fixed by making the grab define the gesture, and a new `slowdrag`
  scenario now makes the slow case deterministic instead of load-dependent. The
  `pergesture` mutation reinstates the bug and produces 22 repaints.

  G8 was harness flakiness, and not mine: `tools/gate-run.sh` waited a fixed
  2.5 s for Xwayland plus xterm, and under load they were not up yet, so the
  x11 scenario captured one client instead of two and the manifest differed.
  Fixed by polling for `xwl=1` AFTER the existing sleep, so a client that maps
  in time is still captured at exactly the moment it always was and the
  baseline stays valid.

HARNESS CHANGE MADE OUTSIDE THIS LEAF'S FILES
---------------------------------------------
`tools/gate-run.sh` gained the x11 poll described above. It is shared tooling,
so: the change only ever ADDS waiting, only when the client is late, and cannot
alter a capture that was already succeeding. Three consecutive main-suite runs
after it are identical to the baseline.

GATE-CHECK GOTCHA, FOR THE NEXT LEAF
------------------------------------
gate-check.mjs runs a CHECK only when the box is unticked OR the EVIDENCE line
is empty/"pending" (`needsRun` at line 123). Evidence written on the EVIDENCE
line itself counts as filled, so a gate hand-marked `- [x]` with evidence never
executes its CHECK and still reports met. Two of mine did: G9 was never run at
all, and G8 did not re-run after I tightened its EXPECT. Both were reset to
`EVIDENCE: pending` and re-run, and both then printed PASS. Write the prose
under the EVIDENCE line, leave the line itself for gate-check to fill.
-->
