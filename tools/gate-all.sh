#!/usr/bin/env bash
# Every gate and probe, together and under CPU load, in one run.
#
#   tools/gate-all.sh [--load N] [--no-load]
#
# WHY UNDER LOAD, AND WHY TOGETHER
#
# L4-MOTION found two defects this way that nine isolated passes had hidden: a
# repaint cap that reset per settle instead of per gesture, because a loaded
# machine completes settles between drag steps and turned one drag into
# several; and a fixed 2.5-second Xwayland wait in gate-run.sh that silently
# dropped a client. Neither is reachable on an idle machine running one suite.
#
# WHY TWO PHASES AND NOT ONE
#
# Six of these probes edit the source tree, rebuild build-deco, and restore it
# on exit. Two of them running at once corrupt each other's backup, and any of
# them running beside gate-suite.sh replaces the binary that suite is measuring
# midway through. So:
#
#   phase 1  the probes that only READ the tree, all at once, under load
#   phase 2  the probes that MUTATE it, one at a time, still under load
#
# That is the strongest arrangement the file ownership actually permits, and it
# is stated here rather than left for the next person to rediscover by
# corrupting a tree.
#
# The load is CPU only. Nothing here touches the GPU beyond the headless
# compositor's own rendering.
set -uo pipefail
cd "$(dirname "$0")/.."

LOAD="$(( $(nproc) / 2 ))"
while [ $# -gt 0 ]; do
    case "$1" in
        --load)    LOAD="$2"; shift 2 ;;
        --no-load) LOAD=0; shift ;;
        *) echo "gate-all: unknown argument $1" >&2; exit 2 ;;
    esac
done

OUT="$(mktemp -d /tmp/gate-all.XXXXXX)"
LOADPIDS=()
rc=0

cleanup() {
    local p
    for p in ${LOADPIDS+"${LOADPIDS[@]}"}; do kill "$p" 2>/dev/null; done
    rm -rf "$OUT"
}
trap cleanup EXIT

start_load() {
    [ "$LOAD" -gt 0 ] || { echo "load: disabled"; return; }
    local i
    for i in $(seq 1 "$LOAD"); do
        ( while :; do :; done ) &
        LOADPIDS+=($!)
    done
    echo "load: $LOAD busy threads on $(nproc) CPUs"
}

# Record one suite's result as PASS/FAIL by matching its own success line, not
# by exit code alone: a suite that dies early exits non-zero AND prints no
# success line, and one that exits 0 having measured nothing prints none
# either. Both must read as FAIL.
record() { # record <name> <needle> <logfile> <exit code>
    local name="$1" needle="$2" log="$3" code="$4"
    if [ "$code" = 0 ] && grep -qF -- "$needle" "$log"; then
        echo "$name=PASS"
    else
        echo "$name=FAIL"
    fi
}

run_one() { # run_one <name> <needle> <command...>
    local name="$1" needle="$2"; shift 2
    local log="$OUT/$name.log"
    timeout 1800 "$@" > "$log" 2>&1
    local code=$?
    record "$name" "$needle" "$log" "$code" >> "$OUT/results"
}

: > "$OUT/results"
start_load

echo "== phase 1: read-only suites, concurrently =="
run_one main   "GATE: identical"      bash tools/gate-suite.sh "$OUT/g-main" &
P1=$!
run_one deco   "DECO GATE: identical" bash tools/gate-deco.sh "$OUT/g-deco" &
P2=$!
run_one lua    "deco-lua PASS"        bash tools/probe/deco-lua.sh &
P3=$!
run_one units  "0 failed"             luajit tools/deco-lua-test.lua &
P4=$!
run_one instal "install-lua PASS"     bash tools/probe/install-lua.sh &
P5=$!
wait $P1 $P2 $P3 $P4 $P5

echo "== phase 2: tree-mutating probes, one at a time =="
run_one canvas "deco-canvas PASS"          bash tools/probe/deco-canvas.sh
run_one edges  "edge-mapping PASS"         bash tools/probe/edge-mapping.sh
run_one motion "SETTLE MOTION: all checks passed" bash tools/probe/settle-motion.sh
run_one settle "settle-override PASS"      bash tools/probe/settle-override.sh
run_one resize "hook-resize PASS"          bash tools/probe/hook-resize.sh
run_one hidden "settle-arrange-hidden PASS" bash tools/probe/settle-arrange-hidden.sh

for p in ${LOADPIDS+"${LOADPIDS[@]}"}; do kill "$p" 2>/dev/null; done
LOADPIDS=()

sort "$OUT/results" | sed 's/^/  /'
if grep -q FAIL "$OUT/results"; then
    rc=1
    echo "failing logs:"
    while IFS= read -r line; do
        case "$line" in
            *=FAIL) n="${line%%=*}"; echo "--- $n ---"; tail -25 "$OUT/$n.log" ;;
        esac
    done < "$OUT/results"
fi

n_pass="$(grep -c '=PASS' "$OUT/results")"
n_all="$(wc -l < "$OUT/results")"
echo "GATE ALL: $n_pass/$n_all suites passed"
exit "$rc"
