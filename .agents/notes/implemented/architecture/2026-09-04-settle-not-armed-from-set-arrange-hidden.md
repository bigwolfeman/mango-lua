# Agent Note: The decoration settle is not armed from set_arrange_hidden

Status: implemented

## Problem

Research D-09 lists four places where a window's motion ends without notifying
anything: the animation completion block, the `animations=false` branch of
`client_apply_clip()`, the `grabc` path in `resize()`, and
`set_arrange_hidden()` in `src/animation/tag.h`. T087 wired the first three.
The task list omitted the fourth, and a settle hooked to only some of the paths
that end motion is exactly the silent gap D-09 exists to prevent.

`set_arrange_hidden()` has two exits that clear `c->animation.running`:

- the `ov_card_tree` exit, which leaves the node **enabled** and does not touch
  `c->animation.current`;
- the `else` exit, which **disables** the node and then snaps
  `c->animation.current = c->geom`.

The question was whether arming a settle at either exit produces anything a
user could see.

## Decision

Neither exit arms a settle, and the code is left as it is.

The measurement is `tools/probe/settle-arrange-hidden.sh`. It splices
`client_settle_arm()` into both exits along with an unconditional log line
carrying `placed_against`, `animation.current`, `geom` and the node's enabled
flag, then runs the same tag switch with and without the splice and compares
the captures.

Result, from a run with two clients, one parked on tag 2, an overview toggle
and a `view,2`:

    probe: arrange_hidden reached exit=snap placed=770,60 450x600 valid=1
                                            current=775,60 445x600 enabled=0
    (reached 3 times, exit=snap only)

    deco-settle: armed via animations-off from 60,60 1160x600
                                           to 775,60 445x600 delay=0 duration=2000
    probe: arrange_hidden reached exit=snap ... current=775,60 445x600
    (no "armed via arrange_hidden_*" line, in any run)

    capture 0.30s after the switch   304eab3668019c7c, both runs
    capture once settled             304eab3668019c7c, both runs
    decoration pixels after the switch  count=14400 box=200,92+600x24
                                        (the tag-1 window's, not the hidden one's)

**The obvious explanation is wrong, and the interleaved timeline is what shows
it.** Two of the three calls arrive with `placed_against` and
`animation.current` disagreeing, so there *is* real motion at that exit. A
count of arm lines on its own would have suggested "nothing moved". What
actually happens is that the `animations-off` path in `client_apply_clip()`
arms a settle for the **same target** one frame earlier, and
`client_settle_arm()`'s same-target guard rejects the duplicate. The fourth
path is redundant, not idle.

Ordering does not rescue it either. If `set_arrange_hidden` ran first, its
`initial` would be the same `placed_against` value the ordinary arm uses, so
the armed settle would be identical. And at that exit the client's scene node
is already disabled, so any settle it did start would interpolate decorations
nobody can see while holding `need_output_flush` raised for the length of the
duration.

## Alternatives considered

- **Wire both exits anyway, for symmetry with T087.** Rejected: measured, it
  changes nothing on screen, and at the snap exit it can only ever cost frames
  on an invisible window. Symmetry is not a reason to schedule work.
- **Wire only the `ov_card_tree` exit.** Rejected. That exit never assigns
  `animation.current`, so `initial` and `target` are the same box by
  construction and `client_settle_arm()` would refuse for the plainer of its
  two reasons.
- **Move the arm from `client_apply_clip()` into `set_arrange_hidden()`** so
  the fourth path is the one that fires. Rejected: `client_apply_clip()`'s arm
  covers every `animations=0` motion, of which a tag hide is one small case.
  Narrowing a general trigger to fix a case it already handles is a
  regression waiting to happen.

## Consequences

- D-09's fourth path stays unwired, with this note as the record of why. A
  future reader who greps for `set_arrange_hidden` and finds no
  `client_settle_arm()` beside it lands here rather than filing it as an
  oversight.
- `tools/probe/settle-arrange-hidden.sh` is kept. If the ordering ever changes
  — say `client_apply_clip()`'s arm moves or the same-target guard is relaxed —
  the probe's captures stop being byte-identical and it fails, which is the
  signal to revisit this.

## Not verified

The `ov_card_tree` exit was **never reached** in any scenario tried, including
an overview toggle with a client parked on another tag. Everything measured
above is the `else`/snap exit. The claim about the overview exit is read from
the code, not run: it returns before `animation.current` is assigned, so there
is no box change for a settle to cross.
