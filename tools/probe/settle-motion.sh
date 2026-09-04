#!/usr/bin/env bash
# Measure the decoration settle: that it ticks once the window has stopped,
# that the delay is honoured before the easing call, that all three motion-end
# paths arm it, and that the repaint cap and the paint budget hold.
#
#   tools/probe/settle-motion.sh [--only NAME] [--mutate NAME]
#
# Scenarios (--only):
#   trail      the decoration lags the window after an animations=0 snap, and
#              has caught up once the settle finishes. Pixels, not opinions.
#   delay      with a long delay the decoration is still at its old position
#              well after the window has moved, and only then starts moving.
#   arm        each of the three motion-end paths from D-09 arms the settle,
#              named by the instrumented log line rather than inferred.
#   idle       the settle keeps ticking with the window idle, which is the
#              state client_draw_frame()'s early return would have starved.
#   repaint    one full-size-to-quarter drag repaints a non-stretchable
#              decoration at most DECO_GESTURE_REPAINT_MAX times and a
#              stretchable one not at all until the settle closes.
#   slowdrag   the same cap, over a drag paced from the shell so the frame loop
#              runs between steps and settles finish mid-gesture. This is the
#              case that caught the first implementation: a loaded machine gave
#              8 repaints against the cap of 5, where an idle one gave 4.
#   budget     with deco_paint_budget=1 the second decoration's repaint is
#              deferred and the warning names it.
#
# --mutate NAME breaks one thing and requires the run to FAIL, which is the
# only way to know a green result meant anything:
#   nogate     fold the delay into the progress value instead of gating before
#              the easing call (the D-08 mistake). Breaks `delay`.
#   nocap      remove the per-gesture repaint cap. Breaks `repaint`.
#   nobudget   remove the paint budget check. Breaks `budget`.
#   oneside    arm only from the animation completion block. Breaks `arm`.
#   noflush    stop the tick raising need_output_flush, so it advances its own
#              clock but never reaches the draw chain - the D-07 trap exactly.
#              Breaks `trail` and `idle`.
#   pergesture close the gesture on every settle completion, drag or not, which
#              is what the first implementation did. Breaks `slowdrag`.
#
# Everything runs under tools/headless-harness.sh: private HOME, private
# XDG_RUNTIME_DIR, WLR_BACKENDS=headless. It never touches wayland-0.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

SRC1=src/mango.c
SRC2=src/config/parse_config.h
SRC3=src/deco/settle.h
SRC4=src/deco/decoration.h
SRC5=src/animation/client.h
B1="$(mktemp /tmp/sm.mango.XXXXXX)"
B2="$(mktemp /tmp/sm.parse.XXXXXX)"
B3="$(mktemp /tmp/sm.settle.XXXXXX)"
B4="$(mktemp /tmp/sm.deco.XXXXXX)"
B5="$(mktemp /tmp/sm.anim.XXXXXX)"
WORK="$(mktemp -d /tmp/sm.work.XXXXXX)"

TRAIL=ff0000    # the STRETCH_NONE top decoration
STRETCH=00ff80  # the STRETCH_BOTH bottom decoration
ONLY=""
MUTATE=""
rc=0

while [ $# -gt 0 ]; do
    case "$1" in
        --only)   ONLY="$2"; shift 2 ;;
        --mutate) MUTATE="$2"; shift 2 ;;
        *) echo "settle-motion: unknown argument $1" >&2; exit 2 ;;
    esac
done

restore() {
    mango_stop
    cp "$B1" "$SRC1"; cp "$B2" "$SRC2"; cp "$B3" "$SRC3"
    cp "$B4" "$SRC4"; cp "$B5" "$SRC5"
    rm -f "$B1" "$B2" "$B3" "$B4" "$B5"
    rm -f build-deco/mango-debug
    rm -rf "$WORK"
    ninja -C build-deco >/dev/null 2>&1
}
trap restore EXIT

cp "$SRC1" "$B1"; cp "$SRC2" "$B2"; cp "$SRC3" "$B3"
cp "$SRC4" "$B4"; cp "$SRC5" "$B5"

python3 tools/probe/settle-splice.py . || exit 1

# ---------------------------------------------------------------- mutations
if [ -n "$MUTATE" ]; then
    python3 - "$MUTATE" <<'PY' || exit 1
import pathlib, sys
which = sys.argv[1]

def edit(name, old, new, marker):
    p = pathlib.Path(name)
    t = p.read_text()
    if t.count(old) != 1:
        print("settle-motion: mutation anchor missing or ambiguous (%d) in %s"
              % (t.count(old), name), file=sys.stderr)
        raise SystemExit(1)
    p.write_text(t.replace(old, new, 1))
    if marker not in pathlib.Path(name).read_text():
        print("settle-motion: mutation did not take effect", file=sys.stderr)
        raise SystemExit(1)

if which == "nogate":
    # The D-08 mistake, exactly: hand the easing function a negative t rather
    # than skipping the tick.
    edit("src/deco/settle.h",
         """	/* Gate the delay here, before the easing call. Never as a negative t. */
	if (elapsed < (int64_t)delay)
		return SETTLE_WAITING;
""",
         """	/* MUTATED nogate: delay folded into the progress value */
""",
         "MUTATED nogate")
elif which == "nocap":
    edit("src/deco/decoration.h",
         """	if (want && !d->settle_finished &&
		d->redraws_this_gesture + 1 >= DECO_GESTURE_REPAINT_MAX) {""",
         """	/* MUTATED nocap */
	if (false) {""",
         "MUTATED nocap")
elif which == "nobudget":
    edit("src/deco/decoration.h",
         "		if (deco_paint_budget_spent >= config.deco_paint_budget) {",
         "		if (false) { /* MUTATED nobudget */",
         "MUTATED nobudget")
elif which == "oneside":
    edit("src/animation/client.h",
         '		client_settle_arm(c, "animations-off");',
         '		/* MUTATED oneside */',
         "MUTATED oneside")
    edit("src/animation/client.h",
         '		client_settle_arm(c, "grab-drag");',
         '		/* MUTATED oneside 2 */',
         "MUTATED oneside 2")
elif which == "pergesture":
    edit("src/deco/settle.h",
         """		if (!grabbed)
			client_settle_close_gesture(c);""",
         """		/* MUTATED pergesture */
		client_settle_close_gesture(c);""",
         "MUTATED pergesture")
elif which == "noflush":
    edit("src/deco/settle.h",
         """	/* Raised whether or not this was the last frame: the last one still has to
	 * reach client_apply_clip(), which is where the closing repaint happens. */
	c->need_output_flush = true;""",
         """	/* MUTATED noflush */""",
         "MUTATED noflush")
else:
    print("settle-motion: unknown mutation %r" % which, file=sys.stderr)
    raise SystemExit(1)
PY
    echo "settle-motion: MUTATION '$MUTATE' applied"
fi

ninja -C build-deco >/dev/null 2>&1 || { echo "settle-motion: build failed" >&2; exit 1; }

# A wrapper so the compositor runs with -d (WLR_DEBUG). The instrumented lines
# this probe counts are debug level on purpose: they must be silent in normal
# use. mango_msg() derives mmsg's path from dirname "$MANGO_BIN", so the
# wrapper has to live beside the real binary.
DBG=build-deco/mango-debug
printf '#!/bin/sh\nexec "$(dirname "$0")/mango" -d "$@"\n' > "$DBG"
chmod +x "$DBG"
MANGO_BIN="./$DBG"

# ------------------------------------------------------------------ helpers

conf() { # conf <name> <lines...>
    local name="$1"; shift
    local f="$WORK/$name.conf"
    {
        cat tools/gate-conf/base.conf
        printf '%s\n' "$@"
    } > "$f"
    echo "$f"
}

# Count pixels of one colour and report the bounding box.
measure() { # measure <png> <hexcolour>
    python3 - "$1" "$2" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
c = sys.argv[2]
wr, wg, wb = (int(c[i:i + 2], 16) for i in (0, 2, 4))
w, _ = im.size
buf = im.tobytes()
n = 0
x1 = y1 = 1 << 30
x2 = y2 = -1
for i in range(0, len(buf), 3):
    if (abs(buf[i] - wr) <= 8 and abs(buf[i + 1] - wg) <= 8
            and abs(buf[i + 2] - wb) <= 8):
        px = (i // 3) % w
        py = (i // 3) // w
        n += 1
        x1 = min(x1, px); y1 = min(y1, py)
        x2 = max(x2, px); y2 = max(y2, py)
if n == 0:
    print("count=0 box=none")
else:
    print("count=%d box=%d,%d+%dx%d" % (n, x1, y1, x2 - x1 + 1, y2 - y1 + 1))
PY
}

say()  { echo "  $*"; }
ok()   { echo "  ok   $*"; }
fail() { echo "  FAIL $*"; rc=1; }

want() { # want <label> <expected> <actual>
    if [ "$2" = "$3" ]; then ok "$1: $3"; else fail "$1: wanted $2, got $3"; fi
}

start() { # start <conf> [clients]
    local cf="$1" n="${2:-1}"
    MANGO_HARNESS_ROOT="$(mktemp -d /tmp/mgh.XXXXXX)"
    export MANGO_HARNESS_ROOT
    mango_start "$cf" >/dev/null || return 1
    local i
    for i in $(seq 1 "$n"); do
        mango_run foot --title "sm-$i" -e sleep 600 >/dev/null
        sleep 0.7
    done
    sleep 1.5
    return 0
}

stop() {
    mango_stop
    rm -rf "$MANGO_HARNESS_ROOT"
}

# grep -c prints 0 AND exits 1 when there are no matches, so `|| echo 0` would
# append a second zero and every arithmetic test downstream would break on
# "0\n0". Take the first line and nothing else.
logn() { grep -c -- "$1" "$MANGO_HARNESS_LOG" 2>/dev/null | head -1; }

# A tiled window sits against the top of the work area, so its `top` decoration
# lands at a negative y and grim never sees it. Float it downward first and let
# that settle completely, so every box measured afterwards is a real one.
prepare() {
    mango_msg dispatch decomove,140 >/dev/null 2>&1
    sleep 3.0
}

# Refuse to compare boxes that were never drawn. Two "none"s compare equal,
# which is how a scenario that measured nothing reports itself as a pass.
drawn() { # drawn <label> <box...>
    local label="$1"; shift
    local b
    for b in "$@"; do
        if [ "$b" = "none" ]; then
            fail "$label: a measured box is 'none' - the decoration did not draw"
            return 1
        fi
    done
    return 0
}

run_scenario() { [ -z "$ONLY" ] || [ "$ONLY" = "$1" ]; }

# ----------------------------------------------------------------- trail
if run_scenario trail; then
    echo "== trail: the decoration lags a snap, then catches up =="
    CF="$(conf trail 'animations=0' 'deco_settle_delay=0' \
                     'deco_settle_duration=1500')"
    if start "$CF" 1; then
        prepare
        mango_shot "$WORK/trail0.png" >/dev/null 2>&1
        b="$(measure "$WORK/trail0.png" "$TRAIL")"; b="${b#*box=}"
        say "before move   $b"

        mango_msg dispatch decomove,140 >/dev/null 2>&1
        sleep 0.25
        mango_shot "$WORK/trail1.png" >/dev/null 2>&1
        m="$(measure "$WORK/trail1.png" "$TRAIL")"; m="${m#*box=}"
        say "mid settle    $m"

        sleep 3.0
        mango_shot "$WORK/trail2.png" >/dev/null 2>&1
        e="$(measure "$WORK/trail2.png" "$TRAIL")"; e="${e#*box=}"
        say "after settle  $e"
        stop

        if drawn trail "$b" "$m" "$e"; then
            if [ "$e" = "$b" ]; then
                fail "trail: the window never moved"
            else
                ok "trail: the settled box moved from $b to $e"
            fi
            if [ "$m" = "$e" ]; then
                fail "trail: mid-settle box already equals the settled box, so"
                fail "       the decoration snapped with the window"
            else
                ok "trail: mid-settle box $m is neither the start nor the end"
            fi
            if [ "$m" = "$b" ]; then
                fail "trail: the decoration had not started moving at all"
            fi
        fi
    else
        fail "trail: compositor did not start"
    fi
fi

# ----------------------------------------------------------------- delay
if run_scenario delay; then
    echo "== delay: honoured before the easing call, not folded into it =="
    CF="$(conf delay 'animations=0' 'deco_settle_delay=500' \
                     'deco_settle_duration=1200')"
    if start "$CF" 1; then
        prepare
        mango_shot "$WORK/delay0.png" >/dev/null 2>&1
        A="$(measure "$WORK/delay0.png" "$TRAIL")"; A="${A#*box=}"
        say "before move            $A"

        mango_msg dispatch decomove,140 >/dev/null 2>&1
        sleep 0.30
        mango_shot "$WORK/delay1.png" >/dev/null 2>&1
        B="$(measure "$WORK/delay1.png" "$TRAIL")"; B="${B#*box=}"
        say "0.30s in (delay 0.5s)  $B"

        sleep 3.0
        mango_shot "$WORK/delay2.png" >/dev/null 2>&1
        C="$(measure "$WORK/delay2.png" "$TRAIL")"; C="${C#*box=}"
        say "settled                $C"
        stop

        if drawn delay "$A" "$B" "$C"; then
            # Inside the delay the decoration must be exactly where it was. The
            # D-08 mistake shows up here as a small but non-zero displacement:
            # find_animation_curve_at() returns 0.0117 rather than 0 for a
            # negative t, so a folded delay moves it 1.17% of the way at once.
            want "held at the pre-move box during the delay" "$A" "$B"
            if [ "$C" = "$A" ]; then
                fail "settled box never left the pre-move box"
            else
                ok "settled box moved away from it: $C"
            fi
        fi
    else
        fail "delay: compositor did not start"
    fi
fi

# ------------------------------------------------------------------- arm
if run_scenario arm; then
    echo "== arm: all three motion-end paths from D-09 =="

    CF="$(conf armanim 'animations=1' 'animation_duration_move=300' \
                       'deco_settle_duration=400')"
    if start "$CF" 1; then
        mango_msg dispatch decomove,300 >/dev/null 2>&1
        sleep 1.5
        N="$(logn 'deco-settle: armed via animation-complete')"
        stop
        if [ "$N" -ge 1 ]; then ok "path 1 animation-complete: $N arm(s)"
        else fail "path 1 animation-complete: 0 arms"; fi
    else
        fail "arm: compositor did not start (animations=1)"
    fi

    CF="$(conf armoff 'animations=0')"
    if start "$CF" 1; then
        mango_msg dispatch decomove,300 >/dev/null 2>&1
        sleep 1.5
        N="$(logn 'deco-settle: armed via animations-off')"
        stop
        if [ "$N" -ge 1 ]; then ok "path 2 animations-off: $N arm(s)"
        else fail "path 2 animations-off: 0 arms"; fi
    else
        fail "arm: compositor did not start (animations=0)"
    fi

    CF="$(conf armdrag 'animations=1')"
    if start "$CF" 1; then
        mango_msg dispatch decodrag,20 >/dev/null 2>&1
        sleep 1.5
        N="$(logn 'deco-settle: armed via grab-drag')"
        stop
        if [ "$N" -ge 1 ]; then ok "path 3 grab-drag: $N arm(s)"
        else fail "path 3 grab-drag: 0 arms"; fi
    else
        fail "arm: compositor did not start (drag)"
    fi
fi

# ------------------------------------------------------------------ idle
if run_scenario idle; then
    echo "== idle: the settle keeps ticking with the window stopped =="
    CF="$(conf idle 'animations=0' 'deco_settle_delay=0' \
                    'deco_settle_duration=2000')"
    if start "$CF" 1; then
        prepare
        mango_msg dispatch decomove,140 >/dev/null 2>&1
        # The window's own motion is over the instant decomove returns:
        # animations=0 snaps the geometry inside resize(). Everything measured
        # from here on is the settle running while the window is idle, which is
        # exactly the state client_draw_frame()'s early return starves.
        sleep 0.4
        mango_shot "$WORK/idle1.png" >/dev/null 2>&1
        P="$(measure "$WORK/idle1.png" "$TRAIL")"; P="${P#*box=}"
        sleep 0.6
        mango_shot "$WORK/idle2.png" >/dev/null 2>&1
        Q="$(measure "$WORK/idle2.png" "$TRAIL")"; Q="${Q#*box=}"
        sleep 0.6
        mango_shot "$WORK/idle3.png" >/dev/null 2>&1
        R="$(measure "$WORK/idle3.png" "$TRAIL")"; R="${R#*box=}"
        say "t+0.4 $P"
        say "t+1.0 $Q"
        say "t+1.6 $R"
        stop
        if drawn idle "$P" "$Q" "$R"; then
            if [ "$P" != "$Q" ] && [ "$Q" != "$R" ]; then
                ok "three distinct positions with the window idle throughout"
            else
                fail "the settle stopped advancing while the window was idle"
            fi
        fi
    else
        fail "idle: compositor did not start"
    fi
fi

# --------------------------------------------------------------- repaint
if run_scenario repaint; then
    echo "== repaint: the drift threshold and the per-gesture cap =="
    CF="$(conf repaint 'animations=1' 'deco_repaint_threshold=25' \
                       'deco_settle_duration=300')"
    if start "$CF" 1; then
        : > "$WORK/mark"
        BASE_T="$(logn 'deco-repaint: top')"
        BASE_B="$(logn 'deco-repaint: bottom')"
        mango_msg dispatch decodrag,60 >/dev/null 2>&1
        sleep 2.0
        T="$(logn 'deco-repaint: top')"
        B="$(logn 'deco-repaint: bottom')"
        STEPS="$(logn 'settle-probe: drag start')"
        grep 'deco-repaint:' "$MANGO_HARNESS_LOG" | tail -8 | sed 's/^/    /'
        stop
        DT=$((T - BASE_T)); DB=$((B - BASE_B))
        say "drag gestures=$STEPS  top(stretch=none) repaints=$DT  bottom(stretch=both) repaints=$DB"
        if [ "$STEPS" -lt 1 ]; then
            fail "the drag never ran"
        fi
        if [ "$DT" -ge 1 ] && [ "$DT" -le 5 ]; then
            ok "non-stretchable decoration repainted $DT times over 60 drag steps (cap 5)"
        else
            fail "non-stretchable decoration repainted $DT times, wanted 1..5"
        fi
        if [ "$DB" -ge 1 ] && [ "$DB" -le 2 ]; then
            ok "stretchable decoration repainted $DB time(s): it scaled instead"
        else
            fail "stretchable decoration repainted $DB times, wanted 1..2"
        fi
        if [ "$DB" -lt "$DT" ]; then
            ok "stretchable ($DB) repainted strictly less than non-stretchable ($DT)"
        else
            fail "stretch bought nothing: $DB >= $DT"
        fi
    else
        fail "repaint: compositor did not start"
    fi
fi

# -------------------------------------------------------------- slowdrag
if run_scenario slowdrag; then
    echo "== slowdrag: the cap holds however long the gesture lasts =="
    # A settle two thirds the length of one drag step, so a settle finishes
    # between every pair of steps. That is what a loaded machine does to a fast
    # drag, made deterministic.
    CF="$(conf slowdrag 'animations=1' 'deco_repaint_threshold=25' \
                        'deco_settle_duration=200' 'deco_settle_delay=0')"
    if start "$CF" 1; then
        BASE_T="$(logn 'deco-repaint: top')"
        for i in $(seq 1 20); do
            mango_msg dispatch decodragstep,0 >/dev/null 2>&1
            sleep 0.3
        done
        mango_msg dispatch decodragend,0 >/dev/null 2>&1
        sleep 1.5
        T="$(logn 'deco-repaint: top')"
        STARTS="$(logn 'settle-probe: drag start')"
        ENDS="$(logn 'settle-probe: drag end')"
        FINISHED="$(logn 'final=1')"
        grep 'deco-repaint: top' "$MANGO_HARNESS_LOG" | tail -8 | sed 's/^/    /'
        stop
        DT=$((T - BASE_T))
        say "20 steps 0.3s apart = 6s of gesture; drag starts=$STARTS ends=$ENDS"
        say "top(stretch=none) repaints during the gesture=$DT"
        if [ "$STARTS" != 1 ] || [ "$ENDS" != 1 ]; then
            fail "the paced drag was not one gesture: $STARTS start(s), $ENDS end(s)"
        else
            ok "the 20 steps were one gesture: 1 start, 1 end"
        fi
        if [ "$DT" -ge 1 ] && [ "$DT" -le 5 ]; then
            ok "repainted $DT times over a 6-second drag (cap 5)"
        else
            fail "repainted $DT times over a 6-second drag, wanted 1..5"
        fi
        if [ "$FINISHED" -ge 1 ]; then
            ok "the closing repaint landed: $FINISHED final=1 line(s)"
        else
            fail "no closing repaint: the decoration is left stretched"
        fi
    else
        fail "slowdrag: compositor did not start"
    fi
fi

# ---------------------------------------------------------------- budget
if run_scenario budget; then
    echo "== budget: FR-024, frame rate wins over freshness =="
    # Two decorations per window, two windows, budget of one paint per frame.
    CF="$(conf budget 'animations=1' 'deco_paint_budget=1')"
    if start "$CF" 2; then
        mango_msg dispatch decodrag,60 >/dev/null 2>&1
        sleep 2.0
        N="$(logn 'deco-budget: deferring repaint')"
        grep 'deco-budget:' "$MANGO_HARNESS_LOG" | head -2 | sed 's/^/    /'
        NAMED="$(logn "deco-budget: deferring repaint of .* decoration on 'sm-")"
        # The rate limit is one line per decoration per second. Over roughly
        # three seconds with four decorations that is a small number, never
        # one line per frame.
        stop
        say "deferral warnings=$N"
        if [ "$N" -ge 1 ]; then ok "repaints were deferred against the budget"
        else fail "budget=1 deferred nothing"; fi
        if [ "$NAMED" -ge 1 ]; then ok "the warning names the decoration and its window"
        else fail "the warning does not name the decoration"; fi
        if [ "$N" -ge 1 ] && [ "$N" -le 40 ]; then
            ok "warnings rate limited: $N over ~3s, not one per frame"
        else
            fail "warning count $N outside 1..40: either absent or not rate limited"
        fi
    else
        fail "budget: compositor did not start"
    fi
fi

echo
if [ -n "$MUTATE" ]; then
    if [ "$rc" = 0 ]; then
        echo "SETTLE MOTION MUTATION '$MUTATE': NOT DETECTED - the checks are toothless"
        exit 1
    fi
    echo "SETTLE MOTION MUTATION '$MUTATE': detected (this is the pass condition)"
    exit 0
fi

if [ "$rc" = 0 ]; then
    echo "SETTLE MOTION: all checks passed"
else
    echo "SETTLE MOTION: FAILED"
fi
exit "$rc"
