# Gates: L4-MOTION — decoration settle animation and paint budget

Scope: tasks.md T083-T091. Contract: `contracts/config-keys.md` §2.

**T082 is already settled by execution, not by hand-tracing.**
`tools/probe/curve-probe.sh` measured `find_animation_curve_at()` returning
`0.011718170538` for every negative `t` **and for `t = 0.0`**: `up` starts at
`BAKED_POINTS_COUNT - 1` and the loop returns `baked_points[up].y`, so index 0
is unreachable and the function has **no input that yields zero**. The delay
must gate before the easing call. Do not fold it into a progress value.

- [ ] G1: settle config keys parse and clamp per contracts/config-keys.md §2
  EVIDENCE: pending

- [ ] G2: **T085.** The tick hangs off `client_draw_frame()` beside
      `client_apply_focus_opacity`, **not** `client_apply_clip`, which sits
      below the `if (!c->need_output_flush) return ...` early return and is
      therefore never reached once motion ends.
      **`client_apply_focus_opacity` is called TWICE in that function** — once
      in the early-return path and once at the end of the normal path. A settle
      added beside only one of them fires in only one state, and the state it
      would miss is the idle one the settle exists for. Two leaves have already
      been bitten by this early return; L2-CANVAS hit it with
      `decoration_redraw()`.
  EVIDENCE: pending

- [ ] G3: **T086.** The delay gates **before** the easing call, skipping the
      tick entirely while elapsed is below the delay.
  EVIDENCE: pending

- [ ] G4: **T087.** The settle fires from all three paths that end motion: the
      completion block, the `animations=false` branch, and the `grabc` path in
      `resize()`. A settle hooked only to the completion block silently does
      nothing while dragging, which is exactly when a user notices.
  EVIDENCE: pending

- [ ] G5: **T088.** The settle is ordered **before** `client_draw_border`,
      which mutates `c->bw` in place and whose result `client_draw_shadow`,
      `client_draw_shield` and `client_draw_blur` all read.
  EVIDENCE: pending

- [ ] G6: **T089.** A stretchable decoration scales its node without
      repainting; a non-stretchable one repaints when size drifts past
      `deco_repaint_threshold`, capped at 5 repaints per gesture. Count from an
      instrumented log line, not by eye.
  EVIDENCE: pending

- [ ] G7: **T090.** Beyond `deco_paint_budget`, repaints defer to a later frame
      and a warning names the decoration. Frame rate wins over freshness.
  EVIDENCE: pending

- [ ] G8: nothing existing moved
  CHECK: bash tools/gate-suite.sh /tmp/g-l4 2>/dev/null | tail -1; bash tools/gate-deco.sh /tmp/g-l4d 2>/dev/null | tail -1
  EXPECT: DECO GATE: identical
  EVIDENCE: pending

- [ ] G9: build clean
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error:|warning:"
  EXPECT: /^0\s*$/m
  EVIDENCE: pending

<!--
Captures are byte-reproducible only once motion has settled. A mid-animation
capture was tried during Wave 0 and rejected: four runs gave three identical
sha256 values and one that diverged across a 775px region. Gate the settled
endpoint, and count intermediate repaints from an instrumented log line rather
than from pixels.
-->
