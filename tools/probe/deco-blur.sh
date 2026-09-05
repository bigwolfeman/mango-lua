#!/usr/bin/env bash
# The `blur` option on mango.deco.attach: what it accepts and what it refuses.
#
#   tools/probe/deco-blur.sh [--mutate NAME]
#
# This asserts the BINDING, not the pixels. Whether the blur looks like glass
# needs a real session with something behind the decoration to frost; a
# headless run has a flat background, and blurring a flat colour produces the
# same flat colour. So the visual claim is carried by .agents/gates/guest.md,
# and this carries the contract: every out-of-range value and unknown key is
# refused rather than clamped, which is the whole reason the option parses by
# hand instead of reading three numbers.
#
# --mutate NAME breaks one thing and requires the run to FAIL:
#   novalidate  make lua_deco_read_blur() accept the table without checking
#               it, rebuild, and require the out-of-range cases to stop being
#               refused. Without this the probe only ever proves that valid
#               input is accepted, which the happy path would show anyway.
#
# An earlier version of this mutation ran the binary from build/ instead of
# rebuilding build-deco, to reproduce a stale-artifact failure that really
# happened here: the first run of this test reported every case accepted,
# invalid ones included, because gate-run.sh defaults to build-deco while the
# change under test had been built into build/. It was dropped because once
# build/ also contains the change the mutation passes and proves nothing. The
# lesson is kept in this comment instead.
set -uo pipefail
cd "$(dirname "$0")/../.."

MUTATE=""
while [ $# -gt 0 ]; do
    case "$1" in
        --mutate) MUTATE="$2"; shift 2 ;;
        *) echo "deco-blur: unknown argument $1" >&2; exit 2 ;;
    esac
done

BIN=./build-deco/mango
SRC=src/lua_canvas.h
BACKUP=""
restore() { [ -n "$BACKUP" ] && cp "$BACKUP" "$SRC" && rm -f "$BACKUP" && \
            ninja -C build-deco >/dev/null 2>&1; }

if [ "$MUTATE" = "novalidate" ]; then
    BACKUP="$(mktemp /tmp/lua_canvas.XXXXXX.h)"
    cp "$SRC" "$BACKUP"
    # Return before any of the range or key checks run.
    python3 - "$SRC" <<'PY'
import sys, pathlib
p = pathlib.Path(sys.argv[1]); s = p.read_text()
anchor = "    const int t = lua_gettop(LL);\n    const char *err = NULL;\n\n    lua_pushnil(LL);\n    while (!err && lua_next(LL, t)) {\n        /* lua_type, not lua_isstring: lua_tostring on a number key would"
assert anchor in s, "mutation anchor not found; the probe would be testing nothing"
s = s.replace(anchor, "    spec->blur = true;\n    lua_pop(LL, 1);\n    return NULL;\n" + anchor, 1)
p.write_text(s)
print("  mutation applied to lua_deco_read_blur")
PY
    [ $? -eq 0 ] || { echo "  FAIL could not apply the mutation" >&2; exit 2; }
fi
ninja -C build-deco >/dev/null 2>&1 || { echo "  FAIL build" >&2; exit 1; }

CONF="$(mktemp /tmp/blur-conf.XXXXXX)"; printf 'borderpx=2\n' > "$CONF"
OUT="$(mktemp -u /tmp/blur-shot.XXXXXX).png"
# ONE trap. An earlier version set `trap restore EXIT` for the mutation and
# then set a second `trap ... EXIT` here for the temp files, which silently
# replaced the first: bash keeps one handler per signal. The mutation was left
# in src/lua_canvas.h and the next clean run failed against a source that was
# still neutered. A probe that edits the tree has exactly one chance to put it
# back, so it does it from one place.
cleanup() {
    restore
    rm -f "$CONF" "$OUT" "${OUT%.png}.log" "${OUT%.png}.geom"
}
trap cleanup EXIT

./tools/gate-run.sh --conf "$CONF" --lua tools/gate-conf/lua/deco-blur.lua \
    --bin "$BIN" --out "$OUT" --clients 1 >/dev/null 2>&1
LOG="${OUT%.png}.log"

rc=0
want() {
    local label="$1" expect="$2"
    local got
    got=$(grep -E "^BLURTEST $label" "$LOG" | head -1 | sed 's/.*-> //')
    if [ -z "$got" ]; then
        echo "  FAIL $label: no result in the log" >&2; rc=1; return
    fi
    case "$got" in
        $expect*) echo "  PASS $label -> $got" ;;
        *) echo "  FAIL $label: got '$got', wanted '$expect...'" >&2; rc=1 ;;
    esac
}

want "true"        "accepted"
want "full table"  "accepted"
want "omitted"     "accepted"
want "strength=3"  "rejected: blur.strength"
want "alpha=-1"    "rejected: blur.alpha"
want "radius=999"  "rejected: blur.radius"
want "unknown key" "rejected: blur: unknown key"
want "string"      "rejected: blur: expected true"

if [ "$rc" -eq 0 ]; then echo "deco-blur PASS"; else echo "deco-blur FAIL"; fi
exit "$rc"
