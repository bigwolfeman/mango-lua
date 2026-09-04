#!/usr/bin/env bash
# Run the attach example printed in docs/lua-decorations.md, exactly as a
# reader would copy it, and assert on where its pixels land (SC-004).
#
#   tools/probe/doc-example.sh [--mutate NAME]
#
# The example is EXTRACTED FROM THE DOCUMENT, never copied into this file.
# A copy would drift: the doc could rot for a release and this probe would
# keep passing against the stale text it remembered.
#
# It needs an installed tree, not the build tree. require("deco") resolves
# through MANGODATADIR, which meson bakes to the configure-time prefix, so a
# build-tree binary cannot see the module at all. That is not a defect and it
# is the reason a reader's first copy-paste works while this probe needs a
# prefix: install first, then run THAT binary.
#
# The geometry is derived from the example's own numbers, not hardcoded, so
# editing the doc's extent or standoff moves the expectation with it.
#
# --mutate NAME breaks one thing and requires the run to FAIL:
#   nostandoff  drop `standoff` from the extracted example. The decoration
#               then sits flush against the window and the expected y is
#               wrong by exactly the standoff.
#   noshape     replace the deco.shape call with a plain rectangle. The
#               rounded corners disappear, so the pixel count rises to the
#               full rectangle.
#
# Never touches wayland-0 and never installs anywhere but /tmp.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

DOC=docs/lua-decorations.md
PREFIX=/tmp/mango-install-docex
BUILD=/tmp/build-install-docex
MUTATE=""
rc=0

while [ $# -gt 0 ]; do
    case "$1" in
        --mutate) MUTATE="$2"; shift 2 ;;
        *) echo "doc-example: unknown argument $1" >&2; exit 2 ;;
    esac
done

WORK="$(mktemp -d /tmp/docex.XXXXXX)"
trap 'rm -rf "$WORK"' EXIT

# The first fenced lua block that both calls mango.deco.attach and is a
# complete program. The second such block in the document is a fragment that
# references an out-of-scope `c`, so arity alone is not enough to pick.
awk '/```lua/{f=1;n=0;buf="";next}
     /```/{if(f&&buf~/mango\.deco\.attach/&&buf~/mango\.on/&&!done){printf "%s",buf;done=1};f=0}
     f{n++;buf=buf $0 "\n"}' "$DOC" > "$WORK/init.lua"

lines=$(wc -l < "$WORK/init.lua")
if [ "$lines" -eq 0 ]; then
    echo "  FAIL no complete attach example found in $DOC" >&2
    exit 1
fi
echo "  extracted a $lines-line example from $DOC"
if [ "$lines" -ge 20 ]; then
    echo "  FAIL SC-004 wants fewer than 20 lines; the doc example is $lines" >&2
    rc=1
fi

EXTENT=$(grep -oE 'extent *= *[0-9]+' "$WORK/init.lua" | head -1 | grep -oE '[0-9]+')
STANDOFF=$(grep -oE 'standoff *= *[0-9]+' "$WORK/init.lua" | head -1 | grep -oE '[0-9]+')
STANDOFF=${STANDOFF:-0}

case "$MUTATE" in
    nostandoff) sed -i '/standoff *=/d' "$WORK/init.lua" ;;
    noshape)    sed -i 's/deco\.shape\.rounded_rect(cr, w, h, 6)/cr:rectangle(0, 0, w, h)/' "$WORK/init.lua" ;;
    "")         ;;
    *) echo "doc-example: unknown mutation $MUTATE" >&2; exit 2 ;;
esac

# Gaps of 60 so the decoration is not clipped by the top of the output. At the
# default gap the example needs extent+standoff px above a window that sits 10
# px down, so most of it renders off-screen. That is correct behaviour and it
# would make this probe assert on a clipped box.
GAP=60
printf 'borderpx=0\ngappoh=%s\ngappov=%s\n' "$GAP" "$GAP" > "$WORK/mango.conf"

if [ ! -x "$PREFIX/bin/mango" ]; then
    echo "  building and installing to $PREFIX"
    rm -rf "$BUILD" "$PREFIX"
    meson setup "$BUILD" --prefix="$PREFIX" >/dev/null 2>&1 || {
        echo "  FAIL meson setup" >&2; exit 1; }
    ninja -C "$BUILD" install >/dev/null 2>&1 || {
        echo "  FAIL ninja install" >&2; exit 1; }
fi

SHOT="$WORK/shot.png"
./tools/gate-run.sh --conf "$WORK/mango.conf" --lua "$WORK/init.lua" \
    --bin "$PREFIX/bin/mango" --out "$SHOT" --clients 1 >/dev/null 2>&1

if grep -qiE '\[lua\].*(ERROR|not found)' "${SHOT%.png}.log" 2>/dev/null; then
    echo "  FAIL the documented example raised a Lua error:" >&2
    grep -iE '\[lua\]' "${SHOT%.png}.log" | head -3 >&2
    exit 1
fi

geom=$(cat "${SHOT%.png}.geom" 2>/dev/null)
read -r wx wy ww _wh <<<"$(echo "$geom" | grep -oE 'geom=[0-9]+,[0-9]+\+[0-9]+x[0-9]+' \
    | head -1 | sed 's/geom=//;s/[,+x]/ /g')"
if [ -z "${ww:-}" ]; then
    echo "  FAIL no client geometry; the compositor may not have mapped a window" >&2
    exit 1
fi

want_y=$(( wy - STANDOFF - EXTENT ))
observed=$(python3 - "$SHOT" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB"); px = im.load(); w, h = im.size
# rgba(1, 0.2, 0.6, 1) is the focused branch of the documented paint callback.
xs = []; ys = []
for y in range(h):
    for x in range(w):
        if px[x, y] == (0xff, 0x33, 0x99):
            xs.append(x); ys.append(y)
if not xs:
    print("none"); raise SystemExit
print(f"{min(xs)} {min(ys)} {max(xs)-min(xs)+1} {max(ys)-min(ys)+1} {len(xs)}")
PY
)

if [ "$observed" = "none" ]; then
    echo "  FAIL the documented example drew nothing" >&2
    exit 1
fi
read -r ox oy ow oh n <<<"$observed"

check() {
    if [ "$2" = "$3" ]; then
        echo "  PASS $1: $2"
    else
        echo "  FAIL $1: got $2, want $3" >&2
        rc=1
    fi
}
check "decoration x matches the window" "$ox" "$wx"
check "decoration width matches the window" "$ow" "$ww"
check "decoration y is window.y - standoff - extent" "$oy" "$want_y"
check "decoration height is the declared extent" "$oh" "$EXTENT"

# rounded_rect(6) removes a little from each corner, so a full rectangle is an
# upper bound the shape must come in under, and a bare majority is the lower.
full=$(( ow * oh ))
if [ "$n" -lt "$full" ] && [ "$n" -gt $(( full * 9 / 10 )) ]; then
    echo "  PASS the corners are rounded, not square: $n px of $full"
else
    echo "  FAIL corner rounding: $n px of a $full px rectangle" >&2
    rc=1
fi

if [ "$rc" -eq 0 ]; then
    echo "doc-example PASS${MUTATE:+ (mutated $MUTATE, should have failed)}"
else
    echo "doc-example FAIL${MUTATE:+ (mutated $MUTATE, as required)}"
fi
exit "$rc"
