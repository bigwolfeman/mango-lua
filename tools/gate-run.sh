#!/usr/bin/env bash
# Run one decoration gate scenario headlessly and capture evidence.
#
#   tools/gate-run.sh --conf FILE --out SHOT.png [--clients N] [--x11]
#                     [--dispatch CMD]... [--settle SECONDS] [--lua FILE]
#
# Launches an isolated headless mango (see headless-harness.sh), opens N
# clients, applies any mmsg dispatch commands in order, captures a frame, and
# shuts down. Prints the capture path on success.
set -uo pipefail
cd "$(dirname "$0")/.."
source tools/headless-harness.sh

CONF=""; OUT=""; CLIENTS=1; X11=0; SETTLE=2; LUA=""; DISPATCH=()
while [ $# -gt 0 ]; do
    case "$1" in
        --conf)     CONF="$2"; shift 2 ;;
        --out)      OUT="$2"; shift 2 ;;
        --clients)  CLIENTS="$2"; shift 2 ;;
        --x11)      X11=1; shift ;;
        --settle)   SETTLE="$2"; shift 2 ;;
        --lua)      LUA="$2"; shift 2 ;;
        --dispatch) DISPATCH+=("$2"); shift 2 ;;
        --bin)      MANGO_BIN="$2"; shift 2 ;;
        *) echo "gate-run: unknown argument $1" >&2; exit 2 ;;
    esac
done
[ -n "$CONF" ] && [ -n "$OUT" ] || { echo "gate-run: --conf and --out are required" >&2; exit 2; }

# Own a private root unless the caller pinned one, and take it with us.
MANGO_HARNESS_ROOT="${MANGO_HARNESS_ROOT:-$(mktemp -d /tmp/mgh.XXXXXX)}"
export MANGO_HARNESS_ROOT
OWN_ROOT=1
cleanup() { mango_stop; [ "$OWN_ROOT" = 1 ] && rm -rf "$MANGO_HARNESS_ROOT"; }
trap cleanup EXIT

# lua_load_init_script reads $HOME/.config/mango/lua/init.lua once at startup,
# so an init.lua has to land before the compositor comes up — and a stale one
# from an earlier run has to be gone, or a scenario that asked for no Lua
# silently gets the previous scenario's script.
LUADIR="$MANGO_HARNESS_ROOT/home/.config/mango/lua"
rm -f "$LUADIR/init.lua"
if [ -n "$LUA" ]; then
    [ -r "$LUA" ] || { echo "gate-run: no lua file at $LUA" >&2; exit 2; }
    mkdir -p "$LUADIR"
    cp "$LUA" "$LUADIR/init.lua"
fi

mango_start "$CONF" >/dev/null || exit 1

for i in $(seq 1 "$CLIENTS"); do
    # A distinct title per client so a capture can be attributed.
    mango_run foot --title "gate-$i" -e sleep 600 >/dev/null
    sleep 0.6
done
if [ "$X11" = 1 ]; then
    xdisp="$(mango_display)" || { echo "gate-run: no Xwayland socket appeared" >&2; exit 1; }
    env HOME="$MANGO_HARNESS_ROOT/home" \
        XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
        WAYLAND_DISPLAY="$MANGO_HARNESS_SOCK" \
        DISPLAY="$xdisp" \
        xterm -T gate-x11 -e sleep 600 >>"$MANGO_HARNESS_ROOT/client.log" 2>&1 &
    sleep 2.5
    # Xwayland plus xterm can take longer than 2.5s to map on a loaded machine,
    # and when it does the capture records one client instead of two: the
    # manifest then differs from the baseline for a reason that has nothing to
    # do with the change under test. Observed once during an L4-MOTION gate run,
    # where the x11 scenario reported `unfocused no pixels matching 00ffff`.
    #
    # The 2.5s sleep above is kept exactly as it was, so a client that maps in
    # time is captured at the same moment it always was and the baseline stays
    # valid. This only ever adds time, and only when the client is late.
    #
    # Captured into a variable, not piped into grep: `set -o pipefail` plus
    # grep -q closing the pipe early makes the pipeline report failure even on
    # a match, and the loop would then never break.
    #
    # Matched on client-geom.py's `xwl=1`, one field per line, rather than on
    # the raw JSON: a glob over the JSON matches "is_xwayland" followed anywhere
    # by "true", which the *wayland* client satisfies through its own
    # "is_focused": true, and the wait would break immediately having proved
    # nothing.
    #
    # Captured into a variable, not piped into grep: `set -o pipefail` plus
    # grep -q closing the pipe early makes the pipeline report failure even on
    # a match, and the loop would then never break.
    for _ in $(seq 1 40); do
        xgeom="$(mango_msg get all-clients 2>/dev/null | ./tools/client-geom.py 2>/dev/null || true)"
        case "$xgeom" in
            *xwl=1*) break ;;
        esac
        sleep 0.25
    done
fi

sleep "$SETTLE"
for d in ${DISPATCH+"${DISPATCH[@]}"}; do
    mango_msg dispatch "$d" >/dev/null 2>&1
    sleep 0.4
done
sleep 0.6

mango_shot "$OUT" || { echo "gate-run: capture failed" >&2; tail -5 "$MANGO_HARNESS_LOG" >&2; exit 1; }

# Geometry straight from the compositor. A reflow shows up here as a changed
# x/y even when a pixel diff could be explained away by colour.
mango_msg get all-clients 2>/dev/null | ./tools/client-geom.py > "${OUT%.png}.geom"

# Keep the compositor log beside the capture. Gates that assert on stderr
# need it, and the harness root is deleted on exit.
cp "$MANGO_HARNESS_LOG" "${OUT%.png}.log" 2>/dev/null || true

echo "$OUT"
