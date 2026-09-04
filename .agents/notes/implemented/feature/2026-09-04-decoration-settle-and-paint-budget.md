# Agent Note: The decoration settle, and the two throttles that make a resize cheap

Status: implemented

## Problem

Script-drawn decorations (`specs/001-scriptable-decorations`, US4) follow their
window for free: they are children of the client's scene tree and their box is
recomputed every frame, so a move, resize or tag animation carries them along
with no script and no repaint (FR-020). Three things that gives you nothing for:

1. **A finish.** All three code paths that end a window's motion assign
   `c->animation.current = c->geom` outright, and two of them do it in a single
   frame: dragging as `grabc`, and running with `animations=0`. The decorations
   snap with the window. FR-021 and FR-022 want that snap to be a transition,
   optionally a beat behind, with a configurable duration, easing and delay.
2. **A bound on repaints.** Without one, a decoration whose size changes is
   redrawn on every frame of a drag. FR-023 caps it at five over a whole
   gesture, however long the gesture lasts.
3. **A ceiling per frame.** FR-024 wants compositor frame rate to win over
   decoration freshness when many decorations want repainting at once.

Three prior findings shaped the answer before any code was written:

- **D-07.** `client_apply_clip()` runs the whole `client_draw_*` chain and sits
  below `if (!c->need_output_flush) return ...` in `client_draw_frame()`. That
  flag is cleared the instant motion ends, which is the instant a settle starts.
  Anything that wants to run while a window is idle has to sit above that gate.
  L2-CANVAS hit the same line with `decoration_redraw()`.
- **D-08, measured rather than traced.** `tools/probe/curve-probe.c` splices the
  three curve functions out of `src/animation/common.h` and runs them:
  `find_animation_curve_at()` returns `0.011718170538` for every negative `t`
  **and for `t = 0.0`**. `up` starts at `BAKED_POINTS_COUNT - 1`, so index 0 is
  unreachable and the function has no input that yields zero. A delay folded
  into the progress value would start every delayed transition 1.2% of the way
  in.
- **D-09.** The animation completion block is one of three paths that end
  motion. A settle hooked only to it does nothing while dragging.

## Decision

`SettleAnimation` on `Client` (data-model E-05), modelled on
`struct mango_opacity_animation`, which is the only other animation owning its
own clock. `src/deco/settle.h` holds the whole thing, included straight after
`deco/decoration.h`.

**The clock belongs to the client, the shaping to the decoration.** One
`time_started` per window; each decoration reads it through its own delay and
duration. That is what makes `contracts/lua-api.md`'s per-decoration `settle`
table work without a second timer. The curve is not overridable per decoration:
it selects a baked table, and baking one per decoration is not worth what it
buys.

**The tick runs above the `need_output_flush` gate, not beside either
`client_apply_focus_opacity()` call**, and raises the flag itself while it is
running. Its result is OR-ed into the return at both call sites. Above the gate
it fires in both of the states `client_draw_frame()` can be in, and the
interpolated box is fresh before `client_apply_clip()` draws with it in the same
frame. `--mutate noflush` in `tools/probe/settle-motion.sh` removes the flag
raise and the decoration freezes: three identical positions where there should
be three different ones.

**The delay gates before the easing call**, returning `SETTLE_WAITING` and never
reaching `find_animation_curve_at()`. `--mutate nogate` folds it into `t`
instead, and 0.30 s into a 0.5 s delay the decoration has already moved one
pixel of a 140 px journey. 140 x 0.0117 = 1.6. The measured mistake matches the
predicted one.

**`initial` comes from `c->settle.placed_against`, written once per frame by
`client_draw_decorations()`, not from `c->animation.current`.** Every arm site
runs after the geometry has already snapped, so reading `animation.current`
there interpolates a box to itself and nothing moves. This was found by
measuring, not by reading: the first implementation armed and logged and
produced no motion at all.

**A re-arm is refused when the target has not changed.** The `animations=0` arm
site is inside `client_apply_clip()`, which runs on every frame that has
`need_output_flush` raised, and a running settle raises it. Without the guard
each frame re-armed from the current interpolated position toward the same
target, so the decorations approached it asymptotically and the settle never
finished: roughly 60 arm lines a second, converging on nothing. The exception is
a decoration still owed a repaint, because that debt is what the end of a settle
pays.

**Two throttles, not one.** An axis the decoration declares stretchable absorbs
a size change by scaling the scene node, at no cost. An axis it does not is
redrawn, but only once the size has drifted past `deco_repaint_threshold`
percent of the last painted size, and at most `DECO_GESTURE_REPAINT_MAX` (5)
times per gesture including the closing repaint. Measured over a 60-step
full-size-to-quarter drag: `stretch=none` repaints 4 times, `stretch=both`
repaints once, and that once is the closing one.

**A drag is one gesture for as long as the client is `grabc`.** This is the
correction that cost the most, and it was only ever visible under load. Each
drag step arms a settle; on an idle machine the steps arrive faster than the
settle finishes, so the settle never completes until the drag stops and the cap
counts the whole drag. Under load they do not: settles complete between steps,
and the first implementation closed a gesture on every completion, restarting
the cap each time. Measured during a contended gate run: 8 repaints across one
60-step drag against a cap of 5, where the same drag on an idle machine gives 4.
FR-023 says five "regardless of that gesture's duration", and a slow drag is
precisely the case the cap exists for. Now a completing settle does not close
the gesture while `c == grabc`; the gesture closes on the falling edge of the
grab, or at the next completion once the grab is gone. In the real compositor
both happen: the button-release path at `mango.c:2704` clears `grabc` and then
resizes through `apply_window_snap()`.

**The closing repaint is never refused by the cap.** Without it a gesture that
spent its budget would leave the decoration stretched for good, which fails
FR-021's "complete a transition to its correct appearance". This is also why the
settle arms when nothing moved but a decoration's pixels are stale: with
animations on, the geometry has already eased all the way to its target and the
closing repaint is the only thing the settle is there for.

**The paint budget is per output frame**, reset once at the top of
`rendermon()`, shared by every decoration on every client.
`mango_canvas_wants_render()` was added to `src/draw/canvas.{c,h}` so the
budget can ask whether a render would cost a paint call before spending one;
`mango_canvas_render()` now uses the same predicate, so there is one copy of the
condition rather than two that can drift.

## Alternatives considered

- **Hang the settle off `client_apply_clip()`,** where every other
  `client_draw_*` lives. Rejected on D-07: it is below the gate and would never
  tick once. Confirmed, not assumed, by two other leaves hitting the same line.
- **Fold the delay into the progress value** and let the easing function handle
  a negative `t`. Rejected on measured evidence (D-08), and the mutation test
  reproduces the exact 1 px artifact it would ship.
- **A `wl_event_source` timer per pending settle,** matching the `LuaTimer`
  precedent. It lets the frame pump idle during the delay, but the callback must
  schedule its own frame and must be removed on `destroynotify` or it fires
  against a freed `Client *`. Correct for long delays; the in-tick offset is the
  lower-risk fit for the sub-500 ms delays this feature caps at.
- **`SettleAnimation` per decoration** rather than per client. Rejected: E-05
  puts it on `Client`, and one clock per window with per-decoration shaping
  gives the same expressiveness for one struct instead of N.
- **Arm unconditionally on every motion end.** Simpler, and it removes the
  target guard and the staleness scan. Rejected because it raises
  `need_output_flush` for `delay + duration` milliseconds after every arrange,
  for every client, whether or not anything would move.
- **Cap the mid-motion repaints at 5 and let the closing repaint be a sixth.**
  Rejected as a plain reading of FR-023: "no more than 5 times over a single
  resize gesture". Four during, one at the end.
- **Duplicate the "would this render?" condition in `decoration_draw()`** rather
  than adding a predicate to `canvas.h`. Rejected: two copies of a condition
  that must agree is the drift this codebase already has enough of.

## Consequences

- `DECOSETTLE` is appended to the animation action enum in `src/mango.c` and
  gets its own baked curve table. Appended, never inserted: the value selects a
  table by identity and renumbering would repoint every `c->animation.action`.
- `decoration_box()` now honours the window box's origin instead of assuming
  `{0,0}`. That origin is how far the decorations trail the window.
- The clip source rectangle is computed from the size the buffer actually holds
  rather than from the decoration's current logical size. The two agree whenever
  a repaint just happened; they part company for a decoration that is clipped by
  a monitor edge **and** stretched, where the old formula read the wrong
  sub-rectangle.
- `placed_against` is written before the fullscreen suppression return, not
  after the draw loop. Leaving it frozen meant the first arm after leaving
  fullscreen interpolated across the whole screen, on a gesture that never
  happened.
- A `uint32_t` millisecond clock wraps after about 49.7 days of uptime. A settle
  armed just before the wrap would sit in its delay window for another 49 days
  with `need_output_flush` raised every frame. Negative elapsed now finishes the
  settle immediately, which loses one 500 ms flourish every seven weeks.
- Five config keys, `contracts/config-keys.md` §2, documented in
  `docs/visuals/animations.md` and exemplified in `assets/config.conf`.
  `deco_settle_duration` and `deco_settle_curve` inherit from the move keys,
  resolved in `override_config()` after those are clamped, so an inherited
  duration inherits the clamped value.
- Unhandled, and worth naming: `set_arrange_hidden()`
  (`src/animation/tag.h:131`, `:142`) is a fourth path that ends motion, listed
  in D-09 but not in T087. It does not arm a settle. Neither does the overview
  card branch of `client_apply_clip()`, though a settle already running does
  keep interpolating there.

## Consequences for the shared harness

`tools/gate-run.sh` waited a fixed 2.5 s for Xwayland plus xterm to map. Under
the load of a full gate ledger run they were not up in time, the `x11` scenario
captured one client instead of two, and the main gate suite reported DIFFERS for
a reason unrelated to any code change. It now polls for `xwl=1` **after** that
sleep, so a client that maps in time is captured at exactly the moment it always
was and the Gate 0 baseline stays valid; the poll only ever adds waiting, and
only when the client is late.

Verified with a deterministic control rather than by hoping: with xterm delayed
a fixed 6 s and the poll removed, the capture records one client at
`geom=20,20+1240x680`, the exact signature of the observed failure. With the
poll it records both at baseline geometry. An earlier "verification" that merely
shortened the 2.5 s sleep proved nothing, because the 2 s `$SETTLE` that follows
already covers xterm on an idle machine; the negative control passed too.

## Verification

`.agents/gates/l4-motion.md`, 9 of 9, every CHECK executed by gate-check from a
reset ledger rather than hand-marked. Every behavioural gate has a mutation that
breaks it and was run: `nogate`, `nocap`, `pergesture`, `nobudget`, `oneside`,
`noflush`, plus one in each of `settle-config.sh` and `settle-order.sh`. Main
gate suite and deco gate suite both identical to baseline, the main suite over
three consecutive runs; `edge-mapping.sh` still passes; idle CPU with two
decorations attached, ten seconds after a settle finished, is 0.000 s over 10 s.

Worth stating plainly: running the gates individually gave nine passes and hid
two failures. Running them back to back, under each other's load, failed G6 and
G8. One was a real defect in the gesture cap and one was harness flakiness, and
neither would have been found by a leaf that trusted its own green scenarios.
