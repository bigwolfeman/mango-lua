#!/usr/bin/env bash
# Run the decoration gate scenario matrix and emit a manifest.
#
#   tools/gate-suite.sh <outdir> [--bin PATH] [--conf-dir DIR]
#
# Each scenario captures one frame headlessly and records its sha256 plus the
# measured border geometry of each visible window. The manifest is the gate
# artifact: comparing two manifests answers "did anything move by a pixel"
# without anyone eyeballing a screenshot.
#
# Captures are byte-reproducible across compositor launches (verified: three
# runs, identical sha256), which is what makes a sha256 comparison a valid
# reading of SC-003.
set -uo pipefail
cd "$(dirname "$0")/.."

OUT="${1:?usage: gate-suite.sh <outdir> [--bin PATH] [--conf-dir DIR]}"; shift
BIN="./build-deco/mango"
CONFDIR="tools/gate-conf"
while [ $# -gt 0 ]; do
    case "$1" in
        --bin)      BIN="$2"; shift 2 ;;
        --conf-dir) CONFDIR="$2"; shift 2 ;;
        *) echo "gate-suite: unknown argument $1" >&2; exit 2 ;;
    esac
done
mkdir -p "$OUT"
MANIFEST="$OUT/manifest.txt"
: > "$MANIFEST"

FOCUS=ff00ff   # focuscolor
UNFOCUS=00ffff # bordercolor

run() {
    local name="$1"; shift
    local shot="$OUT/$name.png"
    # No shared root to clear: gate-run.sh makes and removes its own.
    if ! timeout 120 ./tools/gate-run.sh --bin "$BIN" --out "$shot" "$@" >/dev/null 2>&1; then
        echo "$name FAILED-TO-CAPTURE" >> "$MANIFEST"
        echo "  $name: FAILED" >&2
        return 1
    fi
    {
        echo "$name sha256=$(sha256sum "$shot" | cut -d' ' -f1)"
        echo "$name focused   $(./tools/measure-border.py "$shot" --color $FOCUS 2>&1 | head -1)"
        echo "$name unfocused $(./tools/measure-border.py "$shot" --color $UNFOCUS 2>&1 | head -1)"
        [ -r "${shot%.png}.geom" ] && sed "s/^/$name /" "${shot%.png}.geom"
    } >> "$MANIFEST"
    echo "  $name ok" >&2
}

run single         --conf "$CONFDIR/base.conf" --clients 1
run two            --conf "$CONFDIR/base.conf" --clients 2
run gaps           --conf "$CONFDIR/gaps.conf" --clients 2
run gaps-focusnext --conf "$CONFDIR/gaps.conf" --clients 2 --dispatch "focusstack,1"
run gaps-three     --conf "$CONFDIR/gaps.conf" --clients 3
run radius         --conf "$CONFDIR/radius.conf" --clients 2
run x11            --conf "$CONFDIR/gaps.conf" --clients 1 --x11

# Make the manifest path-independent so two runs can be diffed directly.
sed -i "s|$OUT/|<outdir>/|g" "$MANIFEST"

echo "manifest: $MANIFEST"
if [ -r tools/gate-baseline/manifest.txt ]; then
    if diff -q tools/gate-baseline/manifest.txt "$MANIFEST" >/dev/null; then
        echo "GATE: identical to tools/gate-baseline/manifest.txt"
    else
        echo "GATE: DIFFERS from tools/gate-baseline/manifest.txt"
        diff tools/gate-baseline/manifest.txt "$MANIFEST" | head -40
    fi
fi
