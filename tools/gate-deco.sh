#!/usr/bin/env bash
# Capture the two scenarios that put the shared Cairo node on screen.
#
#   tools/gate-deco.sh <outdir> [--bin PATH]
#
# The seven scenarios in gate-suite.sh never draw a group bar or a jump label,
# so a change to src/draw/ can pass that suite while breaking both of its only
# consumers. This suite drives each one over the IPC socket and records, per
# scenario, the sha256 of the frame and the pixel count of the decoration's own
# colour. A zero count means the decoration did not draw, which is the failure
# a sha256 comparison alone cannot name.
#
# Compare two runs with diff. Same binary, two runs: identical. Two binaries:
# any difference is a rendering change.
set -uo pipefail
cd "$(dirname "$0")/.."

OUT="${1:?usage: gate-deco.sh <outdir> [--bin PATH]}"; shift
BIN="./build-deco/mango"
while [ $# -gt 0 ]; do
    case "$1" in
        --bin) BIN="$2"; shift 2 ;;
        *) echo "gate-deco: unknown argument $1" >&2; exit 2 ;;
    esac
done
mkdir -p "$OUT"
MANIFEST="$OUT/manifest.txt"
: > "$MANIFEST"

CONF=tools/gate-conf/deco.conf
BAR=ff8800     # group_bar_decorate_bg_color, the unfocused member
BARFOCUS=8800ff # group_bar_decorate_focus_bg_color, the focused member
LABEL=0088ff   # jump_label_decorate_bg_color

# Count pixels of one colour. The presence assertion: a decoration that failed
# to draw reports 0 and the diff against a known-good run shows it.
count_px() {
    python3 - "$1" "$2" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
c = sys.argv[2]
wr, wg, wb = (int(c[i:i + 2], 16) for i in (0, 2, 4))
buf = im.tobytes()
n = sum(1 for i in range(0, len(buf), 3)
        if abs(buf[i] - wr) <= 8 and abs(buf[i + 1] - wg) <= 8
        and abs(buf[i + 2] - wb) <= 8)
print(n)
PY
}

run() {
    local name="$1"; local colour="$2"; shift 2
    local shot="$OUT/$name.png"
    rm -rf "/tmp/mgh-$UID"
    if ! timeout 120 ./tools/gate-run.sh --bin "$BIN" --conf "$CONF" \
            --out "$shot" "$@" >/dev/null 2>&1; then
        echo "$name FAILED-TO-CAPTURE" >> "$MANIFEST"
        echo "  $name: FAILED" >&2
        return 1
    fi
    {
        echo "$name sha256=$(sha256sum "$shot" | cut -d' ' -f1)"
        echo "$name decoration-pixels=$(count_px "$shot" "$colour")"
        [ -r "${shot%.png}.geom" ] && sed "s/^/$name /" "${shot%.png}.geom"
    } >> "$MANIFEST"
    echo "  $name ok" >&2
}

# Two tiled windows joined into one group: draws a group bar per member.
run groupbar "$BAR" --clients 2 --dispatch "groupjoin,right"
# Same group, focus moved to the other member. The bars keep their size, so
# the buffer wrapper is reused and only the colours change. That is the path
# a stale cached texture would break, and a sha256 alone would not name it:
# the focus colour pixel count is what proves the repaint landed.
run groupbar-focus "$BARFOCUS" --clients 2 \
    --dispatch "groupjoin,right" --dispatch "groupfocus,next"
# Overview plus jump mode: draws one jump label per visible window.
run jumplabel "$LABEL" --clients 2 --dispatch "togglejump,0"

sed -i "s|$OUT/|<outdir>/|g" "$MANIFEST"
echo "manifest: $MANIFEST"

if [ -r tools/gate-deco-baseline/manifest.txt ]; then
    if diff -q tools/gate-deco-baseline/manifest.txt "$MANIFEST" >/dev/null; then
        echo "DECO GATE: identical to tools/gate-deco-baseline/manifest.txt"
    else
        echo "DECO GATE: DIFFERS from tools/gate-deco-baseline/manifest.txt"
        diff tools/gate-deco-baseline/manifest.txt "$MANIFEST" | head -40
    fi
else
    cat "$MANIFEST"
fi
