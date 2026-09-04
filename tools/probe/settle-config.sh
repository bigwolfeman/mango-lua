#!/usr/bin/env bash
# Prove the five decoration-motion config keys parse, inherit and clamp the way
# contracts/config-keys.md §2 says they do.
#
# There is no way to read a resolved config value from outside the process, so
# this splices one fprintf into parse_config(), immediately after
# override_config() - which is where the inheritance and the clamps happen -
# and then runs the real binary in validate-only mode (mango -c FILE -p). No
# compositor starts, nothing is captured, and the whole run is under a second.
#
# The tree is restored and rebuilt whether it passes or fails, the same way
# tools/probe/edge-mapping.sh does it.
#
#   tools/probe/settle-config.sh            run every case
#   tools/probe/settle-config.sh --mutate   break one clamp first, and expect
#                                           the run to FAIL; this is the proof
#                                           that the assertions have teeth
set -uo pipefail
cd "$(dirname "$0")/../.."

SRC=src/config/parse_config.h
BACKUP="$(mktemp /tmp/parse_config.h.settle.XXXXXX)"
CONFDIR="$(mktemp -d /tmp/settle-conf.XXXXXX)"
BIN=./build-deco/mango
MUTATE=0
rc=0

while [ $# -gt 0 ]; do
    case "$1" in
        --mutate) MUTATE=1; shift ;;
        *) echo "settle-config: unknown argument $1" >&2; exit 2 ;;
    esac
done

restore() {
    cp "$BACKUP" "$SRC"
    rm -f "$BACKUP"
    rm -rf "$CONFDIR"
    ninja -C build-deco >/dev/null 2>&1
}
trap restore EXIT

cp "$SRC" "$BACKUP"

python3 - "$MUTATE" <<'PY' || exit 1
import pathlib, sys

mutate = sys.argv[1] == "1"
p = pathlib.Path("src/config/parse_config.h")
t = p.read_text()

anchor = "\toverride_config();\n"
if t.count(anchor) != 1:
    print("settle-config: anchor missing or ambiguous: override_config()",
          file=sys.stderr)
    raise SystemExit(1)

dump = anchor + '''\t/* tools/probe/settle-config.sh: spliced in, reverted by the probe. */
\tfprintf(stderr,
\t\t\t"DECOCFG duration=%d delay=%d threshold=%d budget=%d "
\t\t\t"curve=%.4f,%.4f,%.4f,%.4f\\n",
\t\t\tconfig.deco_settle_duration, config.deco_settle_delay,
\t\t\tconfig.deco_repaint_threshold, config.deco_paint_budget,
\t\t\tconfig.deco_settle_curve[0], config.deco_settle_curve[1],
\t\t\tconfig.deco_settle_curve[2], config.deco_settle_curve[3]);
'''
t = t.replace(anchor, dump, 1)

if mutate:
    # Remove the delay clamp only. Every other assertion must keep passing, so
    # a failure here names the delay case and nothing else.
    old = "\tconfig.deco_settle_delay = CLAMP_INT(config.deco_settle_delay, 0, 500);"
    if t.count(old) != 1:
        print("settle-config: mutation anchor missing", file=sys.stderr)
        raise SystemExit(1)
    t = t.replace(old, "\t/* MUTATED: delay clamp removed */", 1)

p.write_text(t)
PY

ninja -C build-deco >/dev/null 2>&1 || { echo "settle-config: build failed" >&2; exit 1; }

if [ "$MUTATE" = 1 ]; then
    if ! grep -q "MUTATED: delay clamp removed" "$SRC"; then
        echo "settle-config: mutation did not take effect; the run below would" >&2
        echo "               have proved nothing. Refusing to report a result." >&2
        exit 1
    fi
    echo "settle-config: delay clamp REMOVED (mutation active)"
fi

# Every config gets the same isolated home; parse_config() reads $HOME only when
# no -c is given, and -c is always given here.
dump() { # dump <lines...>
    local f="$CONFDIR/t.conf"
    printf '%s\n' "$@" > "$f"
    "$BIN" -c "$f" -p 2>&1 | grep '^DECOCFG ' | head -1
}

check() { # check <label> <field=value> <actual line>
    local label="$1" want="$2" line="$3"
    if [ -z "$line" ]; then
        echo "  FAIL $label: no DECOCFG line (parse rejected the config?)"
        rc=1
        return
    fi
    case " $line " in
        *" $want "*) echo "  ok   $label: $want" ;;
        *) echo "  FAIL $label: wanted $want, got: $line"; rc=1 ;;
    esac
}

echo "== defaults =="
L="$(dump 'borderpx=3')"
echo "  $L"
# animation_duration_move defaults to 500, and duration inherits it.
check "duration inherits animation_duration_move" "duration=500" "$L"
check "delay default"                             "delay=0"      "$L"
check "threshold default"                         "threshold=25" "$L"
check "budget default"                            "budget=32"    "$L"
check "curve inherits animation_curve_move" \
      "curve=0.4600,1.0000,0.2900,0.9900" "$L"

echo "== inheritance follows a changed animation_duration_move =="
L="$(dump 'animation_duration_move=900' 'animation_curve_move=0.1,0.2,0.3,0.4')"
echo "  $L"
check "duration follows move" "duration=900" "$L"
check "curve follows move"    "curve=0.1000,0.2000,0.3000,0.4000" "$L"

echo "== explicit values win over inheritance =="
L="$(dump 'animation_duration_move=900' 'deco_settle_duration=120' \
          'animation_curve_move=0.1,0.2,0.3,0.4' \
          'deco_settle_curve=0.9,0.8,0.7,0.6')"
echo "  $L"
check "explicit duration" "duration=120" "$L"
check "explicit curve"    "curve=0.9000,0.8000,0.7000,0.6000" "$L"

echo "== explicit zero is a value, not 'unset' =="
L="$(dump 'animation_duration_move=900' 'deco_settle_duration=0')"
echo "  $L"
check "duration=0 is honoured" "duration=0" "$L"

echo "== clamps, high =="
L="$(dump 'deco_settle_duration=99999' 'deco_settle_delay=99999' \
          'deco_repaint_threshold=9999' 'deco_paint_budget=9999')"
echo "  $L"
check "duration clamped to 2000" "duration=2000" "$L"
check "delay clamped to 500"     "delay=500"     "$L"
check "threshold clamped to 100" "threshold=100" "$L"
check "budget clamped to 256"    "budget=256"    "$L"

echo "== clamps, low and negative =="
L="$(dump 'deco_settle_duration=-5' 'deco_settle_delay=-5' \
          'deco_repaint_threshold=0' 'deco_paint_budget=-1')"
echo "  $L"
check "duration clamped to 0"  "duration=0"  "$L"
check "delay clamped to 0"     "delay=0"     "$L"
check "threshold clamped to 1" "threshold=1" "$L"
check "budget clamped to 1"    "budget=1"    "$L"

echo "== a malformed curve is rejected, not silently accepted =="
CF="$CONFDIR/bad.conf"
printf 'deco_settle_curve=0.1,0.2,0.3\n' > "$CF"
if "$BIN" -c "$CF" -p >/dev/null 2>&1; then
    echo "  FAIL 3-value curve: mango -p reported success"
    rc=1
else
    echo "  ok   3-value curve: mango -p reported failure"
fi
# Captured first, then matched. `mango -p | grep` under `set -o pipefail`
# reports the pipeline as failed because mango exits 1 on a bad config, which
# would read as "the message is missing" when it is present.
ERRTXT="$("$BIN" -c "$CF" -p 2>&1 || true)"
case "$ERRTXT" in
    *"Failed to parse deco_settle_curve"*)
        echo "  ok   3-value curve: named in the error" ;;
    *)
        echo "  FAIL 3-value curve: not named in the error"
        rc=1 ;;
esac

echo
if [ "$MUTATE" = 1 ]; then
    if [ "$rc" = 0 ]; then
        echo "SETTLE CONFIG MUTATION: NOT DETECTED - the assertions are toothless"
        exit 1
    fi
    echo "SETTLE CONFIG MUTATION: detected (this is the pass condition)"
    exit 0
fi

if [ "$rc" = 0 ]; then
    echo "SETTLE CONFIG: all checks passed"
else
    echo "SETTLE CONFIG: FAILED"
fi
exit "$rc"
