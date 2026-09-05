#!/usr/bin/env bash
# FR-019: a decoration is redrawn when its window's display scale changes.
#
#   tools/probe/scale-redraw.sh [--mutate NAME]
#
# THIS PROBE CANNOT RUN ON THE HEADLESS BACKEND, which is why FR-019 sat
# unverified for the whole feature. The headless backend renders at scale 1.0
# and offers no way to change it. This drives the wayland backend nested in an
# already-running compositor, where wlr-output-management can set scale at
# runtime, fractional values included.
#
# It needs, and checks for:
#   * an outer Wayland compositor (MANGO_HARNESS_HOST_DISPLAY, or WAYLAND_DISPLAY)
#   * wlr-randr on PATH
#
# Why the paint callback counts itself rather than the probe comparing pixels:
# a buffer that was stretched to the new scale looks nearly identical to one
# re-rasterised at it, so pixels cannot separate "redrew" from "scaled the old
# pixels". An invocation of the paint callback is exactly what FR-019 asks for.
#
# Why the scale change does NOT go through a config reload: a reload destroys
# and recreates every decoration (FR-015), so every decoration repaints no
# matter what the scale did. That would pass whether or not FR-019 held.
# wlr-randr changes scale with the Lua state untouched.
#
# The control is an output commit that does not change scale (a position
# change). If that repainted too, a repaint would say nothing about scale.
#
# --mutate NAME breaks one thing and requires the run to FAIL:
#   noscale   ask for the scale the output already has, so nothing changes.
#             The paint count must then stay put, which is the same evidence
#             the control provides, from the other direction.
#   nomove    with --crossmon, skip the move. The client stays put and the
#             phase must fail rather than credit a move that never happened.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

MUTATE=""
CROSSMON=0
while [ $# -gt 0 ]; do
    case "$1" in
        --crossmon) CROSSMON=1; shift ;;
        --mutate) MUTATE="$2"; shift 2 ;;
        *) echo "scale-redraw: unknown argument $1" >&2; exit 2 ;;
    esac
done

command -v wlr-randr >/dev/null || {
    echo "  SKIP wlr-randr is not on PATH; FR-019 needs runtime output management" >&2
    exit 3; }

# MANGO_HARNESS_HOST_DISPLAY must be set EXPLICITLY. There is deliberately no
# fallback to WAYLAND_DISPLAY: on the operator's workstation that variable
# names the live desktop session, and nesting a test build inside it is exactly
# the thing the safety rules forbid. An unset variable means "not here".
outer="${MANGO_HARNESS_HOST_DISPLAY:-}"
case "$outer" in
    "") echo "  SKIP MANGO_HARNESS_HOST_DISPLAY is not set. This probe nests a" >&2
        echo "       compositor inside a running one and must never be pointed at" >&2
        echo "       the operator's own session. Run it on the guest." >&2
        exit 3 ;;
    /*) ;;
    *)  outer="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/$outer" ;;
esac
[ -S "$outer" ] || { echo "  SKIP no compositor socket at $outer" >&2; exit 3; }

export MANGO_HARNESS_BACKEND=wayland
export MANGO_HARNESS_HOST_DISPLAY="$outer"
# --crossmon needs two outputs so they can be given different scales. That is
# the case the completion report called out as never exercised: a window whose
# decoration moves between displays of different DPI.
[ "$CROSSMON" -eq 1 ] && export MANGO_HARNESS_OUTPUTS=2

PAINTS="$(mktemp /tmp/scale-paints.XXXXXX)"
CONF="$(mktemp /tmp/scale-conf.XXXXXX)"
trap 'rm -f "$PAINTS" "$CONF"; mango_stop 2>/dev/null' EXIT
printf 'borderpx=3\n' > "$CONF"

export MANGO_PAINT_LOG="$PAINTS"
LUADIR_SRC=tools/gate-conf/lua/deco-scale.lua

rc=0
count() { wc -l < "$PAINTS" | tr -d ' '; }
randr() {
    env XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
        WAYLAND_DISPLAY="$MANGO_HARNESS_SOCK" wlr-randr "$@" 2>&1
}
scale_now() {
    mango_msg get all-monitors 2>/dev/null \
        | grep -oE '"scale":[0-9.]+' | head -1 | cut -d: -f2
}

mango_start "$CONF" >/dev/null || { echo "  FAIL compositor did not start" >&2; exit 1; }
# The plugin has to be in place before the client maps, because it attaches
# from on_client_map. mango_start already made the private HOME.
mkdir -p "$MANGO_HARNESS_ROOT/home/.config/mango/lua"
MANGO_PAINT_LOG="$PAINTS" envsubst </dev/null >/dev/null 2>&1 || true
sed "s|os.getenv(\"MANGO_PAINT_LOG\") or \"/tmp/deco-scale-paints.log\"|\"$PAINTS\"|" \
    "$LUADIR_SRC" > "$MANGO_HARNESS_ROOT/home/.config/mango/lua/init.lua"
mango_msg dispatch reload_config >/dev/null 2>&1
sleep 1

env HOME="$MANGO_HARNESS_ROOT/home" XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
    WAYLAND_DISPLAY="$MANGO_HARNESS_SOCK" foot -T scale-1 sh -c 'sleep 600' \
    >/dev/null 2>&1 &
sleep 3

OUT=$(randr | head -1 | awk '{print $1}')
[ -n "$OUT" ] || { echo "  FAIL wlr-randr reported no output" >&2; exit 1; }
echo "  output $OUT at scale $(scale_now), paint log $PAINTS"

base=$(count)
if [ "$base" -eq 0 ]; then
    echo "  FAIL the decoration never painted at all; nothing to measure" >&2
    exit 1
fi

if [ "$CROSSMON" -eq 1 ]; then
    # What this phase proves, and what it deliberately does NOT.
    #
    # It proves a decoration survives a move to another display and repaints
    # there, on a two-output layout whose displays have different scales. That
    # covers multi-monitor decoration tracking, which the headless backend
    # could not reach at all because it offers one output.
    #
    # It does NOT isolate the scale change, and an earlier version of this
    # phase wrongly claimed it did. The `samescale` mutation showed why:
    # moving a window between two EQUAL-scale displays also repaints, 1 -> 2
    # paints in the measured run. A repaint after a cross-DPI move is
    # therefore explained by the move alone, and asserting `paints increased`
    # would pass whether or not scale had anything to do with it.
    #
    # Scale is isolated by the single-output phase instead, where the output
    # never changes and the only variable is the scale wlr-randr sets. Read
    # the two together: the single-output phase attributes redraw to scale,
    # this phase shows the decoration follows across displays at mixed DPI.
    randr --output WL-2 --scale 2 >/dev/null
    sleep 2
    [ "$MUTATE" = "samescale" ] && { randr --output WL-2 --scale 1 >/dev/null; sleep 2; }
    moved_base=$(count)
    echo "  displays: $(mango_msg get all-monitors 2>/dev/null \
        | grep -oE '"name":"[^"]+"|"scale":[0-9.]+' | paste - - | tr '\t' ' ' | tr '\n' ' ')"

    before_mon=$(mango_msg get all-clients 2>/dev/null | grep -oE '"monitor":"[^"]+"' | head -1)
    if [ "$MUTATE" = "nomove" ]; then
        echo "  mutation: skipping the move entirely"
    else
        mango_msg dispatch tagmon,right >/dev/null 2>&1 \
            || mango_msg dispatch move_to_monitor,right >/dev/null 2>&1
    fi
    sleep 3
    moved=$(count)
    after_mon=$(mango_msg get all-clients 2>/dev/null | grep -oE '"monitor":"[^"]+"' | head -1)
    echo "  client $before_mon -> $after_mon, paints $moved_base -> $moved"

    if [ "$before_mon" = "$after_mon" ]; then
        echo "  FAIL the window did not change display; nothing was tested" >&2
        rc=1
    else
        echo "  PASS the window moved between displays"
        if [ "$moved" -gt "$moved_base" ]; then
            echo "  PASS the decoration followed and repainted on the new display"
            echo "       ($moved_base -> $moved paints). Attributable to the move,"
            echo "       not to the DPI difference; see the note above."
        else
            echo "  FAIL the decoration did not repaint after moving display" >&2
            rc=1
        fi
    fi

    if [ "$rc" -eq 0 ]; then echo "scale-redraw PASS (crossmon)"; else echo "scale-redraw FAIL (crossmon)"; fi
    exit "$rc"
fi

# Control: commit an output configuration that leaves scale alone.
randr --output "$OUT" --pos 0,0 >/dev/null
sleep 2
ctrl=$(count)
if [ "$ctrl" -eq "$base" ]; then
    echo "  PASS control: an output commit that does not change scale repaints nothing ($base)"
else
    echo "  FAIL control: a non-scale output commit repainted ($base -> $ctrl)," >&2
    echo "       so a repaint after a scale change would prove nothing" >&2
    rc=1
fi

want=2
[ "$MUTATE" = "noscale" ] && want=$(scale_now)

randr --output "$OUT" --scale "$want" >/dev/null
sleep 2
after=$(count)
now=$(scale_now)
echo "  scale is now $now, paints $ctrl -> $after"

if [ "$MUTATE" = "noscale" ]; then
    if [ "$after" -gt "$ctrl" ]; then
        echo "  FAIL mutation: scale never changed yet the decoration repainted" >&2
        rc=1
    else
        echo "  PASS mutation held the scale still and nothing repainted" >&2
        rc=1   # the mutation must make the RUN fail
    fi
else
    if [ "$after" -gt "$ctrl" ]; then
        echo "  PASS FR-019: scale 1 -> $now redrew the decoration ($ctrl -> $after paints)"
    else
        echo "  FAIL FR-019: scale changed to $now and the decoration did not redraw" >&2
        rc=1
    fi

    # Fractional, the case the completion report called reasoned but never
    # observed. Headless cannot produce it at all.
    randr --output "$OUT" --scale 1.5 >/dev/null
    sleep 2
    frac=$(count)
    fnow=$(scale_now)
    if [ "$frac" -gt "$after" ] && [ "$fnow" = "1.5" ]; then
        echo "  PASS fractional: scale $now -> $fnow redrew ($after -> $frac paints)"
    else
        echo "  FAIL fractional: scale is $fnow, paints $after -> $frac" >&2
        rc=1
    fi
fi

if [ "$rc" -eq 0 ]; then echo "scale-redraw PASS"; else echo "scale-redraw FAIL"; fi
exit "$rc"
