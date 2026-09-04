#!/usr/bin/env bash
# T053 under AddressSanitizer: open and close windows carrying decorations,
# repeatedly, and see whether anything is used after it was freed or left
# behind when it should not have been.
#
# Reading the teardown order is not evidence. src/mango.c iterates clients with
# wl_list_for_each, not the _safe variant, in the per-frame draw loop, so a
# Decoration that outlives its Client is a real use-after-free of a pointer the
# draw chain follows every frame.
#
# The run is controlled. The same open/close loop runs twice against the same
# ASan build:
#
#   before  the unmodified tree, no decorations   -> the compositor's own noise
#   after   with decorations spliced in           -> noise plus anything we add
#
# A leak report is only interesting if a frame in it names this feature, so the
# comparison is what makes the result readable rather than a wall of upstream
# allocations.
set -uo pipefail
cd "$(dirname "$0")/.."/..

SRC=src/mango.c
SRC2=src/config/parse_config.h
BACKUP="$(mktemp /tmp/mango.c.asan.XXXXXX)"
BACKUP2="$(mktemp /tmp/parse_config.h.asan.XXXXXX)"
CONF=tools/gate-conf/canvas.conf
CYCLES="${CYCLES:-12}"
rc=0

restore() {
    cp "$BACKUP" "$SRC"
    cp "$BACKUP2" "$SRC2"
    rm -f "$BACKUP" "$BACKUP2"
}
trap restore EXIT
cp "$SRC" "$BACKUP"
cp "$SRC2" "$BACKUP2"

if [ ! -d build-asan ]; then
    meson setup build-asan -Dasan=true >/dev/null || {
        echo "deco-lifetime: meson setup build-asan failed" >&2; exit 1; }
fi

source tools/headless-harness.sh
export MANGO_BIN=./build-asan/mango
# halt_on_error=0 so one report does not stop the run and hide the next.
export ASAN_OPTIONS="detect_leaks=1:halt_on_error=0:abort_on_error=0:log_path=stderr"

cycle() {
    local label="$1"
    local out="/tmp/deco-lifetime-$label.log"

    ninja -C build-asan >/dev/null 2>&1 || {
        echo "deco-lifetime: build-asan failed for $label" >&2; return 1; }

    MANGO_HARNESS_ROOT="$(mktemp -d /tmp/mgh.XXXXXX)"
    export MANGO_HARNESS_ROOT
    mango_start "$CONF" >/dev/null || { rm -rf "$MANGO_HARNESS_ROOT"; return 1; }

    local i
    for i in $(seq 1 "$CYCLES"); do
        mango_run foot --title "life-$i" -e sleep 600 >/dev/null
        sleep 0.8
        # Two windows alive at once for half the cycles, so a close happens
        # both with and without a surviving neighbour to re-tile against.
        if [ $((i % 2)) = 0 ]; then
            mango_msg dispatch "killclient,0" >/dev/null 2>&1
            sleep 0.4
        fi
    done
    # Drain whatever is still open, so teardown runs through destroynotify
    # rather than only through the compositor's exit path.
    for i in $(seq 1 "$CYCLES"); do
        mango_msg dispatch "killclient,0" >/dev/null 2>&1
        sleep 0.25
    done
    sleep 1

    mango_stop
    cp "$MANGO_HARNESS_LOG" "$out"
    rm -rf "$MANGO_HARNESS_ROOT"
    unset MANGO_HARNESS_ROOT

    echo "$out"
}

report() {
    local label="$1" log="$2"
    echo "== $label =="
    echo "  errors:  $(grep -c "ERROR: AddressSanitizer" "$log")"
    echo "  leaked:  $(sed -n 's/^SUMMARY: AddressSanitizer: \([0-9]*\) byte.*/\1/p' "$log" | tail -1)"
    echo "  frames naming this feature:"
    grep -nE "decoration_|mango_canvas_|deco_below|deco_above|src/draw/canvas\.c" \
        "$log" | head -10 | sed 's/^/    /'
    grep -A15 "ERROR: AddressSanitizer" "$log" | head -30 | sed 's/^/    /'
}

echo "deco-lifetime: $CYCLES open/close cycles per pass, ASan build"

BEFORE="$(cycle before)" || exit 1
python3 tools/probe/deco-splice.py . || exit 1
AFTER="$(cycle after)" || exit 1

report before "$BEFORE"
report after "$AFTER"

# Without these two the pass would be vacuous: a run with no decoration in it
# leaks nothing new for the same reason an empty run does.
# grep -c, not grep -q: this script runs under `set -o pipefail`, and grep -q
# exits on the first match, which SIGPIPEs nm and makes the pipeline report
# 141. The -q form therefore fails exactly when the symbol IS present, which
# is how this check first reported a working splice as a missing one.
if [ "$(nm build-asan/mango 2>/dev/null | grep -c probe_paint_below)" = 0 ]; then
    echo "deco-lifetime FAIL: the 'after' binary carries no spliced decoration, so the pass proves nothing" >&2
    rc=1
fi
if grep -q "attach failed" "$AFTER"; then
    echo "deco-lifetime FAIL: decoration_attach refused, so the pass proves nothing" >&2
    rc=1
fi

if grep -q "ERROR: AddressSanitizer" "$AFTER"; then
    echo "deco-lifetime FAIL: AddressSanitizer reported an error with decorations attached" >&2
    rc=1
fi
if grep -qE "^ *#[0-9]+ .*(decoration_attach|mango_canvas_init|src/draw/canvas\.c)" "$AFTER"; then
    echo "deco-lifetime FAIL: a leak report names the decoration allocation path" >&2
    rc=1
fi

if [ "$rc" = 0 ]; then
    echo "deco-lifetime PASS: no ASan error, and no leak frame names a decoration"
fi
exit "$rc"
