#!/usr/bin/env bash
# T088: the settle lands before client_draw_border().
#
# This one is a static property, so it is checked statically. client_draw_border()
# mutates c->bw in place and sets c->fake_no_border, and client_draw_shadow(),
# client_draw_shield(), client_draw_blur() and client_draw_decorations() all read
# what it left behind. Anything that participates in a frame's geometry has to
# have settled before that call or it is one frame stale in every one of them.
#
# Three places have to hold, and each is checked by line number in the real
# source rather than by reading:
#
#   1. client_draw_frame()  advances the settle before client_apply_clip(),
#                           which is what calls client_draw_border().
#   2. client_apply_clip()  arms from the animations=0 branch before that
#                           branch's own client_draw_border().
#   3. resize()             arms from the grabc branch before that branch's
#                           client_draw_border().
#
# Exits non-zero and names the failing case. `--mutate` swaps one pair and
# requires the run to fail, which is how the check is known to have teeth.
set -uo pipefail
cd "$(dirname "$0")/../.."

SRC=src/animation/client.h
BACKUP="$(mktemp /tmp/settle-order.XXXXXX)"
MUTATE=0
rc=0

while [ $# -gt 0 ]; do
    case "$1" in
        --mutate) MUTATE=1; shift ;;
        *) echo "settle-order: unknown argument $1" >&2; exit 2 ;;
    esac
done

restore() { cp "$BACKUP" "$SRC"; rm -f "$BACKUP"; }
trap restore EXIT
cp "$SRC" "$BACKUP"

if [ "$MUTATE" = 1 ]; then
    python3 - <<'PY' || exit 1
import pathlib
p = pathlib.Path("src/animation/client.h")
t = p.read_text()
old = '''		client_settle_arm(c, "grab-drag");

		client_draw_border(c, offsets);
		client_get_clip(c, &clip);'''
if t.count(old) != 1:
    raise SystemExit("settle-order: mutation anchor missing")
new = '''		client_draw_border(c, offsets);
		client_settle_arm(c, "grab-drag");
		client_get_clip(c, &clip);'''
p.write_text(t.replace(old, new, 1))
PY
    grep -q 'client_draw_border(c, offsets);\s*$' "$SRC" || true
    echo "settle-order: MUTATION applied (arm moved after client_draw_border)"
fi

# Line number of the Nth match of a pattern.
at() { grep -n -- "$2" "$SRC" | sed -n "$1p" | cut -d: -f1; }

check() { # check <label> <line-before> <line-after>
    local label="$1" a="$2" b="$3"
    if [ -z "$a" ]; then
        echo "  FAIL $label: the settle call was not found at all"
        rc=1
        return
    fi
    if [ -z "$b" ]; then
        echo "  FAIL $label: no client_draw_border() follows line $a, so the"
        echo "       settle is no longer ahead of it"
        rc=1
        return
    fi
    if [ "$a" -lt "$b" ]; then
        echo "  ok   $label: line $a precedes line $b"
    else
        echo "  FAIL $label: line $a does NOT precede line $b"
        rc=1
    fi
}

# 1. the tick, versus the client_apply_clip() call that runs the draw chain
TICK="$(at 1 'client_apply_decoration_settle(c)')"
CLIP="$(grep -n 'client_apply_clip(c, 1.0);' "$SRC" | sed -n 1p | cut -d: -f1)"
check "client_draw_frame: tick before client_apply_clip" "$TICK" "$CLIP"

# 2. the animations=0 branch of client_apply_clip()
AOFF="$(grep -n 'client_settle_arm(c, "animations-off")' "$SRC" | cut -d: -f1)"
AOFF_BORDER="$(awk -v s="$AOFF" 'NR>s && /client_draw_border\(c, offsets\);/ {print NR; exit}' "$SRC")"
check "animations=0 branch: arm before client_draw_border" "$AOFF" "$AOFF_BORDER"

# 3. the grabc branch of resize()
GRAB="$(grep -n 'client_settle_arm(c, "grab-drag")' "$SRC" | cut -d: -f1)"
GRAB_BORDER="$(awk -v s="$GRAB" 'NR>s && /client_draw_border\(c, offsets\);/ {print NR; exit}' "$SRC")"
check "grabc branch: arm before client_draw_border" "$GRAB" "$GRAB_BORDER"

# The grabc branch's border call has to be the one inside that branch, not a
# later one in the file. Prove the two are inside the same block by requiring
# no intervening closing brace at the branch's indentation.
if [ -n "$GRAB" ] && [ -n "$GRAB_BORDER" ]; then
    BETWEEN="$(awk -v a="$GRAB" -v b="$GRAB_BORDER" 'NR>a && NR<b && /^\t\}/ {n++} END {print n+0}' "$SRC")"
    if [ "$BETWEEN" = 0 ]; then
        echo "  ok   grabc branch: the two calls are in the same block"
    else
        echo "  FAIL grabc branch: $BETWEEN block(s) close between them"
        rc=1
    fi
fi

echo
if [ "$MUTATE" = 1 ]; then
    if [ "$rc" = 0 ]; then
        echo "SETTLE ORDER MUTATION: NOT DETECTED - the check is toothless"
        exit 1
    fi
    echo "SETTLE ORDER MUTATION: detected (this is the pass condition)"
    exit 0
fi

if [ "$rc" = 0 ]; then
    echo "SETTLE ORDER: all three orderings hold"
else
    echo "SETTLE ORDER: FAILED"
fi
exit "$rc"
