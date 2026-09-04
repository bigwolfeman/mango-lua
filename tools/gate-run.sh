#!/usr/bin/env bash
# Run one decoration gate scenario headlessly and capture evidence.
#
#   tools/gate-run.sh --conf FILE --out SHOT.png [--clients N] [--x11]
#                     [--dispatch CMD]... [--settle SECONDS]
#
# Launches an isolated headless mango (see headless-harness.sh), opens N
# clients, applies any mmsg dispatch commands in order, captures a frame, and
# shuts down. Prints the capture path on success.
set -uo pipefail
cd "$(dirname "$0")/.."
source tools/headless-harness.sh

CONF=""; OUT=""; CLIENTS=1; X11=0; SETTLE=2; DISPATCH=()
while [ $# -gt 0 ]; do
    case "$1" in
        --conf)     CONF="$2"; shift 2 ;;
        --out)      OUT="$2"; shift 2 ;;
        --clients)  CLIENTS="$2"; shift 2 ;;
        --x11)      X11=1; shift ;;
        --settle)   SETTLE="$2"; shift 2 ;;
        --dispatch) DISPATCH+=("$2"); shift 2 ;;
        --bin)      MANGO_BIN="$2"; shift 2 ;;
        *) echo "gate-run: unknown argument $1" >&2; exit 2 ;;
    esac
done
[ -n "$CONF" ] && [ -n "$OUT" ] || { echo "gate-run: --conf and --out are required" >&2; exit 2; }

trap 'mango_stop' EXIT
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

echo "$OUT"
