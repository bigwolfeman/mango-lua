#!/usr/bin/env bash
# Prove that a decoration draws, keeps station on its window, obeys the
# fullscreen suppression rule, and leaves nothing behind when its window goes.
#
# There is no Lua yet (that is T062-T069), so the decoration is driven from C:
# this script splices two solid-colour paint callbacks and one attach into
# mapnotify, rebuilds, measures real captures, and restores the tree whether it
# passes or fails. Same shape as tools/probe/edge-mapping.sh.
#
# Two decorations go on every window:
#
#   below   anchor=top     extent=24  standoff=4   #ff0000   layer=below
#   above   anchor=overlay standoff=-40            #00ff80   layer=above
#
# Every assertion is a count and a bounding box measured against the window
# geometry the compositor reports, not against a remembered hash. A
# decoration that failed to draw reports 0 pixels and says so by name; a
# decoration drawn in the wrong place reports the wrong box.
set -uo pipefail
cd "$(dirname "$0")/../.."

SRC=src/mango.c
SRC2=src/config/parse_config.h
BACKUP="$(mktemp /tmp/mango.c.deco.XXXXXX)"
BACKUP2="$(mktemp /tmp/parse_config.h.deco.XXXXXX)"
CONF=tools/gate-conf/canvas.conf
BELOW=ff0000
ABOVE=00ff80
HIDDEN=ff007f
FLIPPED=ff8c00
EXTENT=24
STANDOFF=4
INSET=40
rc=0
# --only NAME runs a single scenario. Each gate in .agents/gates/l2-canvas.md
# asks for one of them, and a full run costs two rebuilds plus seven captures,
# which is past gate-check's default per-check timeout.
ONLY=""
while [ $# -gt 0 ]; do
    case "$1" in
        --only) ONLY="$2"; shift 2 ;;
        *) echo "deco-canvas: unknown argument $1" >&2; exit 2 ;;
    esac
done

restore() {
    cp "$BACKUP" "$SRC"
    cp "$BACKUP2" "$SRC2"
    rm -f "$BACKUP" "$BACKUP2"
    ninja -C build-deco >/dev/null 2>&1
}
trap restore EXIT

cp "$SRC" "$BACKUP"
cp "$SRC2" "$BACKUP2"

python3 tools/probe/deco-splice.py . || exit 1

ninja -C build-deco >/dev/null 2>&1 || { echo "deco-canvas: build failed" >&2; exit 1; }

# Count pixels of one colour and report its bounding box. A decoration that
# did not draw reports "count=0 box=none" rather than disappearing into a hash.
measure() {
    python3 - "$1" "$2" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
c = sys.argv[2]
wr, wg, wb = (int(c[i:i + 2], 16) for i in (0, 2, 4))
w, h = im.size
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
        if px < x1: x1 = px
        if py < y1: y1 = py
        if px > x2: x2 = px
        if py > y2: y2 = py
print("count=%d box=%s" % (
    n, "none" if x2 < 0 else "%d,%d+%dx%d" % (x1, y1, x2 - x1 + 1, y2 - y1 + 1)))
PY
}

expect() {
    local label="$1" got="$2" want="$3"
    if [ "$got" = "$want" ]; then
        echo "  PASS $label: $got"
    else
        echo "  FAIL $label: got '$got' want '$want'" >&2
        rc=1
    fi
}

run() {
    local name="$1"; shift
    if [ -n "$ONLY" ] && [ "$ONLY" != "$name" ]; then
        return 1
    fi
    SHOT="/tmp/deco-probe-$name.png"
    if ! timeout 150 ./tools/gate-run.sh --conf "$CONF" --out "$SHOT" \
            "$@" >/dev/null 2>&1; then
        echo "  FAIL $name: capture failed" >&2
        rc=1
        return 1
    fi
    GEOM="${SHOT%.png}.geom"
    return 0
}

# The window geometry the compositor reports, as x y w h for the Nth line.
geom_field() { sed -n "${1}p" "$GEOM" | sed 's/.*geom=//' | tr '+,x' '   '; }

echo "== scenario 1: one window, both decorations draw and track it =="
if run attach --clients 1; then
    cat "$GEOM"
    read -r WX WY WW WH <<<"$(geom_field 1)"
    expect "below draws" "$(measure "$SHOT" "$BELOW")" \
        "count=$((WW * EXTENT)) box=$WX,$((WY - STANDOFF - EXTENT))+${WW}x${EXTENT}"
    expect "above draws" "$(measure "$SHOT" "$ABOVE")" \
        "count=$(((WW - 2 * INSET) * (WH - 2 * INSET))) box=$((WX + INSET)),$((WY + INSET))+$((WW - 2 * INSET))x$((WH - 2 * INSET))"
    # Same rectangle as the one above, same tree depth, different layer. The
    # red strip already proved deco_below draws, so a zero here can only mean
    # the window's own content is in front of it. That is the scene ordering
    # assertion: the two trees really do straddle scene_surface.
    expect "below layer is under the content" "$(measure "$SHOT" "$HIDDEN")" \
        "count=0 box=none"
fi

echo "== scenario 2: fullscreen suppresses the above layer, and the border rule takes the below one =="
if run fullscreen --clients 1 --dispatch "togglefullscreen,0"; then
    expect "below hidden" "$(measure "$SHOT" "$BELOW")" "count=0 box=none"
    expect "above hidden" "$(measure "$SHOT" "$ABOVE")" "count=0 box=none"
    expect "hidden stays hidden" "$(measure "$SHOT" "$HIDDEN")" "count=0 box=none"
fi

echo "== scenario 3: closing one of two windows leaves no artifact and the survivor's decoration re-tracks =="
if run close --clients 2 --dispatch "killclient,0"; then
    cat "$GEOM"
    LINES="$(grep -c . "$GEOM")"
    expect "one window left" "$LINES" "1"
    read -r WX WY WW WH <<<"$(geom_field 1)"
    expect "below re-tracked" "$(measure "$SHOT" "$BELOW")" \
        "count=$((WW * EXTENT)) box=$WX,$((WY - STANDOFF - EXTENT))+${WW}x${EXTENT}"
    expect "above re-tracked" "$(measure "$SHOT" "$ABOVE")" \
        "count=$(((WW - 2 * INSET) * (WH - 2 * INSET))) box=$((WX + INSET)),$((WY + INSET))+$((WW - 2 * INSET))x$((WH - 2 * INSET))"
    expect "below layer still under the content" "$(measure "$SHOT" "$HIDDEN")" \
        "count=0 box=none"
fi

echo "== scenario 5: a pure move takes the decoration with it =="
# smartmovewin floats the window and shifts it down. Floating also restores
# the window's float geometry, so this is a move and a resize together; the
# assertion is derived from the geometry the compositor reports afterwards,
# so it holds either way. What it proves is that the decoration reads
# c->animation.current every frame rather than a position remembered at
# attach time.
if run move --clients 1 --dispatch "smartmovewin,down"; then
    cat "$GEOM"
    read -r WX WY WW WH <<<"$(geom_field 1)"
    if [ "$WY" = 60 ]; then
        echo "  FAIL move: the window did not move, so this proves nothing" >&2
        rc=1
    else
        echo "  PASS move: window moved to $WX,$WY"
    fi
    expect "below followed" "$(measure "$SHOT" "$BELOW")" \
        "count=$((WW * EXTENT)) box=$WX,$((WY - STANDOFF - EXTENT))+${WW}x${EXTENT}"
fi

echo "== scenario 4: an Xwayland window gets the same treatment =="
if run xwayland --clients 0 --x11; then
    cat "$GEOM"
    read -r WX WY WW WH <<<"$(geom_field 1)"
    expect "x11 below draws" "$(measure "$SHOT" "$BELOW")" \
        "count=$((WW * EXTENT)) box=$WX,$((WY - STANDOFF - EXTENT))+${WW}x${EXTENT}"
fi

echo "== scenario 6: an overlay decoration does not swallow the pointer =="
# decoprobe runs the compositor's own xytonode() at the centre of the focused
# window, which is under the #00ff80 overlay. If the decoration accepted input
# the hit would stop at a buffer that is not a surface and report surface=no.
if run hittest --clients 1 --dispatch "decoprobe,0"; then
    HIT="$(grep -o 'hit-test at .*' "${SHOT%.png}.log" | tail -1)"
    echo "  observed: ${HIT:-<no hit-test line in the log>}"
    expect "hit reaches the window" "${HIT#*surface=}" "yes client=same"
fi

echo "== scenario 8: a canvas repaints when it is dirtied, and only then =="
# T048 says canvases are dirtied explicitly because C cannot hash a script
# closure's inputs. Two runs, same colour flip, differing only in whether
# decoration_redraw() is called. If the strip changed colour without one, some
# hidden per-frame repaint is doing the work and the explicit dirty flag is
# decoration. If it did not change with one, redraw does not reach the screen.
if run flip-nodirty --clients 1 --dispatch "decoflip,0"; then
    read -r WX WY WW WH <<<"$(geom_field 1)"
    expect "no redraw, no repaint" "$(measure "$SHOT" "$BELOW")" \
        "count=$((WW * EXTENT)) box=$WX,$((WY - STANDOFF - EXTENT))+${WW}x${EXTENT}"
    expect "no redraw, new colour absent" "$(measure "$SHOT" "$FLIPPED")" \
        "count=0 box=none"
fi
if run flip-dirty --clients 1 --dispatch "decoflip,1"; then
    read -r WX WY WW WH <<<"$(geom_field 1)"
    expect "redraw repaints" "$(measure "$SHOT" "$FLIPPED")" \
        "count=$((WW * EXTENT)) box=$WX,$((WY - STANDOFF - EXTENT))+${WW}x${EXTENT}"
    expect "redraw replaced the old colour" "$(measure "$SHOT" "$BELOW")" \
        "count=0 box=none"
fi

echo "== scenario 7: overview mode survives decorations =="
# Overview replaces window content with a scaled card tree while the border and
# the decorations stay on the client's own scene tree.
#
# The above-layer assertion is here because it caught a real defect.
# wlr_scene_tree_create appends, so ov_card_tree lands above every existing
# child of c->scene, deco_above included, and the card covered the decoration
# completely: this scenario measured `count=0 box=none` for above while below
# still drew. overview.h now raises deco_above the same way it already raised
# the jump label. Asserting a non-zero count is what stops that regressing.
#
# below is deliberately not asserted to be visible: it belongs under the window
# content, so the card covering it is correct behaviour, and its count is
# printed as an observation only.
if run overview --clients 2 --dispatch "toggleoverview,0"; then
    expect "still reporting clients" "$(grep -c . "$GEOM")" "2"
    echo "  observed below: $(measure "$SHOT" "$BELOW")"
    above_in_overview="$(measure "$SHOT" "$ABOVE")"
    case "$above_in_overview" in
        count=0*|count=none*)
            echo "  FAIL above draws in overview: $above_in_overview" >&2; rc=1 ;;
        *) echo "  PASS above draws in overview: $above_in_overview" ;;
    esac
fi

if [ "$rc" = 0 ]; then
    echo "deco-canvas PASS${ONLY:+ ($ONLY only)}: decorations draw, track, suppress and clean up"
else
    echo "deco-canvas FAIL" >&2
fi
exit "$rc"
