#!/usr/bin/env bash
# Measure on_client_resize: it fires on settle, not during motion, and the
# throttle is in C (T092, FR-027, contracts/lua-api.md §2).
#
#   tools/probe/hook-resize.sh [--only NAME] [--mutate NAME]
#
# Scenarios (--only):
#   settled   one move with a 1500ms animation. The count is 0 while the
#             animation is still running and 1 once it has finished. This is
#             the whole contract in two numbers.
#   burst     40 moves with animations off, paced ~25ms apart so the frame loop
#             runs between them and each one is its own completed gesture -
#             the held-keybind case the floor exists for. Pushed back to back
#             instead, 40 moves land inside three frames and the structural
#             once-per-frame rule alone collapses them; that version could not
#             tell the floor from its absence, measured at 3 events against a
#             ceiling of 2.
#   handlers  two handlers on the event see the same count, so the throttle is
#             per event rather than per handler.
#
# --mutate NAME breaks one thing and requires the run to FAIL:
#   nofloor   remove the CLIENT_RESIZE_NOTIFY_FLOOR_MS check. Breaks `burst`.
#   noquiet   fire on every geometry change, motion included, which is the
#             implementation FR-027 exists to forbid. Breaks `settled`.
#
# Runs under tools/headless-harness.sh: private HOME, private XDG_RUNTIME_DIR,
# WLR_BACKENDS=headless. It never touches wayland-0.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

SRC=src/client/resize_notify.h
BAK="$(mktemp /tmp/hr.notify.XXXXXX)"
WORK="$(mktemp -d /tmp/hr.work.XXXXXX)"
LUA=tools/gate-conf/lua/hook-resize.lua
ONLY=""
MUTATE=""
rc=0

while [ $# -gt 0 ]; do
    case "$1" in
        --only)   ONLY="$2"; shift 2 ;;
        --mutate) MUTATE="$2"; shift 2 ;;
        *) echo "hook-resize: unknown argument $1" >&2; exit 2 ;;
    esac
done

restore() {
    mango_stop
    cp "$BAK" "$SRC"
    rm -f "$BAK"
    rm -rf "$WORK"
    ninja -C build-deco >/dev/null 2>&1
}
trap restore EXIT
cp "$SRC" "$BAK"

if [ -n "$MUTATE" ]; then
    python3 - "$MUTATE" <<'PY' || exit 1
import sys
which = sys.argv[1]
p = "src/client/resize_notify.h"
s = open(p).read()

def sub(old, new):
    global s
    assert old in s, "hook-resize: mutation anchor missing"
    s = s.replace(old, new, 1)

if which == "nofloor":
    sub("""		uint32_t since = now - c->resize_notify.fired_ms;
		if (since < CLIENT_RESIZE_NOTIFY_FLOOR_MS)
			return true; /* held back, not dropped */""",
        """		/* MUTATED nofloor */""")
elif which == "noquiet":
    sub("""	if ((config.animations && c->animation.running) || c == grabc ||
		c->settle.running)
		return false;""",
        """	/* MUTATED noquiet: deliver while the window is still moving */""")
else:
    print("hook-resize: unknown mutation %r" % which, file=sys.stderr)
    raise SystemExit(1)
open(p, "w").write(s)
print("hook-resize: MUTATION %r applied" % which)
PY
fi

ninja -C build-deco >/dev/null 2>&1 || {
    echo "hook-resize: build failed" >&2; exit 1; }

say()  { echo "  $*"; }
ok()   { echo "  ok   $*"; }
fail() { echo "  FAIL $*"; rc=1; }

run_scenario() { [ -z "$ONLY" ] || [ "$ONLY" = "$1" ]; }

conf() { # conf <name> <lines...>
    local name="$1"; shift
    local f="$WORK/$name.conf"
    { cat tools/gate-conf/base.conf; printf '%s\n' "$@"; } > "$f"
    echo "$f"
}

start() { # start <conf>
    MANGO_HARNESS_ROOT="$(mktemp -d /tmp/mgh.XXXXXX)"
    export MANGO_HARNESS_ROOT
    mkdir -p "$MANGO_HARNESS_ROOT/home/.config/mango/lua"
    cp "$LUA" "$MANGO_HARNESS_ROOT/home/.config/mango/lua/init.lua"
    mango_start "$1" >/dev/null || return 1
    mango_run foot --title "hr-1" -e sleep 600 >/dev/null
    sleep 2.5
    return 0
}

stop() { mango_stop; rm -rf "$MANGO_HARNESS_ROOT"; }

# The `since_mark` field of the last PROBE resize_total line.
since_mark() {
    grep -o 'PROBE resize_total=[0-9]* since_mark=[0-9]*' \
        "$MANGO_HARNESS_LOG" | tail -1 | sed 's/.*since_mark=//'
}

# ------------------------------------------------------------------ settled
if run_scenario settled; then
    echo "== settled: no event while the animation runs, one after it =="
    CF="$(conf settled 'animations=1' 'animation_duration_move=1500' \
                       'animation_curve_move=0.0,0.0,1.0,1.0')"
    if start "$CF"; then
        # Float and place the window, then let everything go quiet, so the
        # measured move starts from a window nothing else is touching.
        mango_msg dispatch movewin,200,100 >/dev/null 2>&1
        sleep 3.0
        mango_msg dispatch lua,mark >/dev/null 2>&1
        sleep 0.3

        mango_msg dispatch movewin,+0,+200 >/dev/null 2>&1
        sleep 0.5   # a third of the way through a 1500ms move
        mango_msg dispatch lua,report >/dev/null 2>&1
        sleep 0.3
        MID="$(since_mark)"

        sleep 3.0
        mango_msg dispatch lua,report >/dev/null 2>&1
        sleep 0.3
        END="$(since_mark)"
        grep -o 'PROBE resize n=[0-9]* .*' "$MANGO_HARNESS_LOG" | tail -3 |
            sed 's/^/  /'
        stop

        say "events 0.5s into a 1500ms move: $MID"
        say "events once it finished:        $END"
        if [ "${MID:-x}" = 0 ]; then
            ok "nothing was delivered while the window was still moving"
        else
            fail "$MID event(s) arrived mid-motion; the event is not throttled"
        fi
        if [ "${END:-x}" = 1 ]; then
            ok "exactly one event for one gesture"
        else
            fail "wanted exactly 1 event for one gesture, got '${END:-none}'"
        fi
    else
        fail "settled: compositor did not start"
    fi
fi

# -------------------------------------------------------------------- burst
if run_scenario burst; then
    echo "== burst: 40 completed moves do not become 40 events =="
    CF="$(conf burst 'animations=0')"
    if start "$CF"; then
        mango_msg dispatch movewin,200,100 >/dev/null 2>&1
        sleep 3.0
        mango_msg dispatch lua,mark >/dev/null 2>&1
        sleep 0.3

        T0="$(date +%s%N)"
        for _ in $(seq 1 40); do
            mango_msg dispatch movewin,+0,+4 >/dev/null 2>&1
            sleep 0.025
        done
        T1="$(date +%s%N)"
        MS=$(( (T1 - T0) / 1000000 ))

        sleep 1.5
        mango_msg dispatch lua,report >/dev/null 2>&1
        sleep 0.3
        N="$(since_mark)"
        stop

        # The floor is 100ms, so the ceiling is one per 100ms of wall clock
        # plus the one the last move is owed. Computed from the measured
        # duration rather than assumed, because how long 40 mmsg round trips
        # take is a property of the machine, not of the code under test.
        CEIL=$(( MS / 100 + 2 ))
        say "40 moves took ${MS}ms; events delivered: $N; ceiling $CEIL"
        if [ "${N:-x}" = 0 ]; then
            fail "no event at all; the burst measured nothing"
        elif [ "${N:-0}" -le "$CEIL" ]; then
            ok "$N events for 40 completed moves, within the 10/s floor"
        else
            fail "$N events exceeds the ceiling of $CEIL; the floor is not held"
        fi
    else
        fail "burst: compositor did not start"
    fi
fi

# ----------------------------------------------------------------- handlers
if run_scenario handlers; then
    echo "== handlers: the throttle is per event, not per handler =="
    CF="$(conf handlers 'animations=0')"
    if start "$CF"; then
        mango_msg dispatch movewin,200,100 >/dev/null 2>&1
        sleep 3.0
        mango_msg dispatch lua,mark >/dev/null 2>&1
        sleep 0.3
        mango_msg dispatch movewin,+0,+120 >/dev/null 2>&1
        sleep 1.5
        mango_msg dispatch lua,report >/dev/null 2>&1
        mango_msg dispatch lua,report_second >/dev/null 2>&1
        sleep 0.3
        FIRST="$(grep -o 'PROBE resize_total=[0-9]*' "$MANGO_HARNESS_LOG" |
                 tail -1 | sed 's/.*=//')"
        SECOND="$(grep -o 'PROBE resize_second=[0-9]*' "$MANGO_HARNESS_LOG" |
                  tail -1 | sed 's/.*=//')"
        stop
        say "handler 1 saw $FIRST calls, handler 2 saw $SECOND"
        if [ -n "$FIRST" ] && [ "$FIRST" = "$SECOND" ] && [ "$FIRST" != 0 ]; then
            ok "both handlers ran on every delivery"
        else
            fail "handler counts disagree or are zero: $FIRST vs $SECOND"
        fi
    else
        fail "handlers: compositor did not start"
    fi
fi

if [ "$rc" = 0 ]; then
    echo "hook-resize PASS${ONLY:+ ($ONLY only)}"
else
    echo "hook-resize FAIL" >&2
fi
exit "$rc"
