#!/usr/bin/env bash
# Measure the per-decoration `settle` override reaching pixels.
#
#   tools/probe/settle-override.sh [--mutate ignore]
#
# The capability (Decoration.settle_{override,delay,duration}) and the binding
# that reaches it (lua_deco_read_settle) were written by two leaves that never
# met. This probe is what says they compose: it drives the override from a real
# init.lua over `mmsg dispatch lua,...`, moves the window, and measures where
# each decoration is at a fixed moment.
#
#   run  "override"  top strip takes the global deco_settle_* values,
#                    bottom strip asks for delay=500 duration=200
#   run  "control"   the same two strips, neither with a settle table
#
# The control is not decoration: two decorations on one window sit at different
# y, so "the bottom one is behind" proves nothing on its own. It proves
# something once the same pair, without the override, moves together.
#
# Runs under tools/headless-harness.sh: private HOME, private XDG_RUNTIME_DIR,
# WLR_BACKENDS=headless. It never touches wayland-0.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

WORK="$(mktemp -d /tmp/so.work.XXXXXX)"
SRC=src/lua_canvas.h
BAK="$(mktemp /tmp/so.canvas.XXXXXX)"
LUA=tools/gate-conf/lua/deco-settle-override.lua
GLOBAL=ff0000   # top strip, global shaping
OTHER=00ff00    # bottom strip, per-decoration shaping
MUTATE=""
rc=0

while [ $# -gt 0 ]; do
    case "$1" in
        --mutate) MUTATE="$2"; shift 2 ;;
        *) echo "settle-override: unknown argument $1" >&2; exit 2 ;;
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

# The only mutation worth having: accept the settle table and then drop it on
# the floor, which is the shape of the defect this gate repairs. A green run
# under it would mean the measurement is not reading the override at all.
if [ "$MUTATE" = ignore ]; then
    python3 - <<'PY' || exit 1
p = "src/lua_canvas.h"
s = open(p).read()
old = """    spec->settle_override = true;
    spec->settle_delay = delay;
    spec->settle_duration = duration;"""
new = """    /* MUTATED ignore: parsed and discarded */
    (void)delay;
    (void)duration;
    spec->settle_override = false;"""
assert old in s, "settle-override: mutation anchor missing"
open(p, "w").write(s.replace(old, new, 1))
print("settle-override: MUTATION 'ignore' applied")
PY
fi

ninja -C build-deco >/dev/null 2>&1 || {
    echo "settle-override: build failed" >&2; exit 1; }

say()  { echo "  $*"; }
ok()   { echo "  ok   $*"; }
fail() { echo "  FAIL $*"; rc=1; }

CONF="$WORK/override.conf"
{
    cat tools/gate-conf/canvas.conf
    echo 'deco_settle_delay=0'
    echo 'deco_settle_duration=1000'
} > "$CONF"

# The top edge of a colour, in output pixels. A strip that is not on screen
# reports "none" and every comparison downstream refuses to run.
top_of() { # top_of <png> <hexcolour>
    python3 - "$1" "$2" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert("RGB")
c = sys.argv[2]
wr, wg, wb = (int(c[i:i + 2], 16) for i in (0, 2, 4))
w, _ = im.size
buf = im.tobytes()
best = None
n = 0
for i in range(0, len(buf), 3):
    if (abs(buf[i] - wr) <= 8 and abs(buf[i + 1] - wg) <= 8
            and abs(buf[i + 2] - wb) <= 8):
        n += 1
        y = (i // 3) // w
        if best is None:
            best = y
print("none" if best is None else "%d" % best)
PY
}

# One scenario: attach through `fn`, move the window, sample twice.
# Prints "<global_early> <other_early> <global_late> <other_late>" as
# displacements from the pre-move position, in pixels.
sample() { # sample <label> <lua entry point>
    local label="$1" fn="$2"
    MANGO_HARNESS_ROOT="$(mktemp -d /tmp/mgh.XXXXXX)"
    export MANGO_HARNESS_ROOT
    local luadir="$MANGO_HARNESS_ROOT/home/.config/mango/lua"
    mkdir -p "$luadir"
    cp "$LUA" "$luadir/init.lua"

    mango_start "$CONF" >/dev/null || { fail "$label: no compositor"; return 1; }
    mango_run foot --title "so-1" -e sleep 600 >/dev/null
    sleep 2.0

    # Float the window at a known box first, and let THAT settle finish, so the
    # move measured below starts from a decoration that is already at rest.
    # 200,80 and 600x260 keep BOTH strips on a 1280x720 headless output after
    # the 200px move below. At 600x300 from y=120 the bottom strip landed at
    # y=724 and grim never saw it, which reads exactly like "did not draw".
    mango_msg dispatch movewin,200,80 >/dev/null 2>&1
    sleep 0.4
    mango_msg dispatch resizewin,600,260 >/dev/null 2>&1
    sleep 3.0

    mango_msg dispatch "lua,$fn" >/dev/null 2>&1
    sleep 2.0

    mango_shot "$WORK/$label-0.png" >/dev/null 2>&1
    local g0 o0
    g0="$(top_of "$WORK/$label-0.png" "$GLOBAL")"
    o0="$(top_of "$WORK/$label-0.png" "$OTHER")"

    mango_msg dispatch movewin,+0,+200 >/dev/null 2>&1
    # 0.15s of shell sleep, plus the mmsg round trip and grim's own capture,
    # lands the sample around 0.25s. The override's delay is 500ms, so there is
    # a wide margin either side; sampling at 0.30 put it near 0.40s, which is
    # close enough to 500 to make the gate a stopwatch race.
    sleep 0.15
    mango_shot "$WORK/$label-1.png" >/dev/null 2>&1
    local g1 o1
    g1="$(top_of "$WORK/$label-1.png" "$GLOBAL")"
    o1="$(top_of "$WORK/$label-1.png" "$OTHER")"

    sleep 3.0
    mango_shot "$WORK/$label-2.png" >/dev/null 2>&1
    local g2 o2
    g2="$(top_of "$WORK/$label-2.png" "$GLOBAL")"
    o2="$(top_of "$WORK/$label-2.png" "$OTHER")"

    grep -F "PROBE settle_override" "$MANGO_HARNESS_LOG" | sed 's/^/  /'
    mango_stop
    rm -rf "$MANGO_HARNESS_ROOT"

    local v
    for v in "$g0" "$o0" "$g1" "$o1" "$g2" "$o2"; do
        if [ "$v" = none ]; then
            fail "$label: a strip never drew; the measurement is empty"
            return 1
        fi
    done

    say "$label at rest      top=$g0 bottom=$o0"
    say "$label early        top=$g1 bottom=$o1"
    say "$label settled      top=$g2 bottom=$o2"
    printf '%d %d %d %d\n' "$((g1 - g0))" "$((o1 - o0))" \
                           "$((g2 - g0))" "$((o2 - o0))" > "$WORK/$label.d"
    return 0
}

echo "== override: the bottom strip holds still while the top one travels =="
if sample override attach_pair; then
    read -r GE OE GL OL < "$WORK/override.d"
    say "displacement early:   top=$GE bottom=$OE"
    say "displacement settled:  top=$GL bottom=$OL"
    if [ "$GE" -le 0 ]; then
        fail "the globally-shaped strip never moved; nothing was measured"
    else
        ok "the globally-shaped strip moved $GE px inside its 1000ms duration"
    fi
    # 500ms of delay has not elapsed yet, so the overridden strip is exactly
    # where it was. Not "less than", exactly.
    if [ "$OE" -eq 0 ]; then
        ok "the overridden strip has not moved at all, inside its 500ms delay"
    else
        fail "the overridden strip moved $OE px inside its own 500ms delay"
    fi
    if [ "$GL" -eq 200 ] && [ "$OL" -eq 200 ]; then
        ok "both strips arrived at the full 200px once every clock ran out"
    else
        fail "settled displacement is top=$GL bottom=$OL, wanted 200 and 200"
    fi
fi

echo "== control: the same pair without an override moves together =="
if sample control attach_flat; then
    read -r GE OE GL OL < "$WORK/control.d"
    say "displacement early:   top=$GE bottom=$OE"
    if [ "$GE" -eq "$OE" ]; then
        ok "both strips are $GE px along; the anchor is not what lags them"
    else
        fail "top=$GE bottom=$OE without any override; the two anchors do not"
        fail "      share a clock, so the override run proves nothing"
    fi
    if [ "$GE" -le 0 ]; then
        fail "neither strip moved; the control measured nothing"
    fi
fi

if [ "$rc" = 0 ]; then
    echo "settle-override PASS"
else
    echo "settle-override FAIL" >&2
fi
exit "$rc"
