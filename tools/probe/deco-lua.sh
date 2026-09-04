#!/usr/bin/env bash
# Prove the mango.deco Lua bindings, from a script, against real pixels.
#
#   tools/probe/deco-lua.sh [--only NAME]
#
# Unlike tools/probe/deco-canvas.sh this splices nothing into the tree: every
# scenario is driven by an init.lua under tools/gate-conf/lua/ and an
# `mmsg dispatch lua,<fn>` call, which is the path a real plugin takes.
#
# Every assertion is either a pixel count derived from the geometry the
# compositor reports, or a line the script itself logged. A hash would hide
# "drew nothing" inside a number that merely differs.
set -uo pipefail
cd "$(dirname "$0")/../.."

CONF=tools/gate-conf/canvas.conf
LUADIR=tools/gate-conf/lua
rc=0
ONLY=""
while [ $# -gt 0 ]; do
    case "$1" in
        --only) ONLY="$2"; shift 2 ;;
        *) echo "deco-lua: unknown argument $1" >&2; exit 2 ;;
    esac
done

count() { python3 tools/pixel-count.py count "$1" "$2"; }
pixel() { python3 tools/pixel-count.py at "$1" "$2" "$3"; }

expect() {
    local label="$1" got="$2" want="$3"
    if [ "$got" = "$want" ]; then
        echo "  PASS $label: $got"
    else
        echo "  FAIL $label: got '$got' want '$want'" >&2
        rc=1
    fi
}

# For assertions that are a range rather than a value: a shape that cuts its
# corners has fewer pixels than the rectangle it fits in, and more than none.
expect_between() {
    local label="$1" got="$2" lo="$3" hi="$4"
    if [ "$got" -gt "$lo" ] && [ "$got" -lt "$hi" ]; then
        echo "  PASS $label: $got, strictly between $lo and $hi"
    else
        echo "  FAIL $label: $got is not strictly between $lo and $hi" >&2
        rc=1
    fi
}

expect_log() {
    local label="$1" needle="$2"
    if grep -qF -- "$needle" "$LOG"; then
        echo "  PASS $label: log contains '$needle'"
    else
        echo "  FAIL $label: log has no '$needle'" >&2
        grep -F "PROBE" "$LOG" >&2 || true
        rc=1
    fi
}

expect_log_count() {
    local label="$1" needle="$2" want="$3"
    local got
    got="$(grep -cF -- "$needle" "$LOG")"
    expect "$label" "$got" "$want"
}

# The geometry the compositor reports, as "X Y W H FOCUS" for the Nth line.
geom_line() {
    sed -n "${1}p" "$GEOM" |
        sed 's/.*focus=\([01]\) geom=\([0-9-]*\),\([0-9-]*\)+\([0-9]*\)x\([0-9]*\).*/\2 \3 \4 \5 \1/'
}

run() {
    local name="$1" lua="$2"; shift 2
    if [ -n "$ONLY" ] && [ "$ONLY" != "$name" ]; then
        return 1
    fi
    SHOT="/tmp/deco-lua-$name.png"
    if ! timeout 180 ./tools/gate-run.sh --conf "$CONF" \
            --lua "$LUADIR/$lua" --out "$SHOT" "$@" >/dev/null 2>&1; then
        echo "  FAIL $name: capture failed" >&2
        rc=1
        return 1
    fi
    GEOM="${SHOT%.png}.geom"
    LOG="${SHOT%.png}.log"
    return 0
}

echo "== 1. a script attaches a decoration, it draws, and state.focused is real =="
if run draw deco-draw.lua --clients 2 --dispatch "lua,attach_all"; then
    cat "$GEOM"
    expect_log "attached both" "PROBE attached=2"
    for line in 1 2; do
        read -r X Y W H F <<<"$(geom_line $line)"
        colour=ff0000; label="unfocused"
        if [ "$F" = 1 ]; then colour=00ff00; label="focused"; fi
        expect "$label strip" "$(count "$SHOT" "$colour")" \
            "count=$((W * 24)) box=$X,$((Y - 28))+${W}x24"
    done
fi

echo "== 2. detach removes the node, and a stale handle reports false =="
if run detach deco-draw.lua --clients 2 \
        --dispatch "lua,attach_all" --dispatch "lua,detach_all"; then
    expect_log "both detached, neither twice" "PROBE detached=2 again=0"
    expect "no focused strip left" "$(count "$SHOT" 00ff00)" "count=0 box=none"
    expect "no unfocused strip left" "$(count "$SHOT" ff0000)" "count=0 box=none"
fi

echo "== 3. mutating APIs raise inside paint and only inside paint =="
if run mutate deco-mutate.lua --clients 2 \
        --dispatch "lua,attach_all" --dispatch "lua,report"; then
    grep -F "PROBE" "$LOG"
    expect_log "every mutator refused in paint" "in_paint=17/17"
    expect_log "none refused outside paint" "outside=0/17"
    # The one that matters: a close of a LIVE client from inside paint. An
    # argument error would refuse it for the wrong reason, so this asserts
    # the paint message specifically, and then that both windows survived.
    expect_log "a real destroy was refused" \
        "PROBE real_close=false|"
    expect_log "refused for the right reason" \
        "mango.close: not allowed inside a paint callback"
    expect_log "no client was destroyed" "clients_at_paint=2 clients_now=2"
fi

echo "== 4. an unbalanced restore raises and never reaches Cairo =="
if run restore deco-restore.lua --clients 1 \
        --dispatch "lua,attach_all" --dispatch "lua,report"; then
    grep -F "PROBE" "$LOG"
    expect_log "over-restore was caught, not executed" "PROBE restore=false|"
    expect_log "and it named itself" "restore without matching save"
    read -r X Y W H F <<<"$(geom_line 1)"
    # The strip is painted AFTER the over-restore. A latched
    # CAIRO_STATUS_INVALID_RESTORE would discard it and say nothing.
    expect "strip survives the over-restore" "$(count "$SHOT" ff0000)" \
        "count=$((W * 24)) box=$X,$((Y - 28))+${W}x24"
fi

echo "== 5. a stashed cairo_t raises on both axes =="
if run stash deco-stash.lua --clients 1 \
        --dispatch "lua,attach_all" --dispatch "lua,report"; then
    grep -F "PROBE" "$LOG"
    expect_log "the same context works inside its own paint" \
        "PROBE same_paint=true"
    expect_log "epoch axis: the decoration lives, the paint is over" \
        "cairo context used outside its paint callback (that paint has already finished)"
    expect_log "handle axis: the decoration itself is gone" \
        "cairo context used outside its paint callback (its decoration no longer exists)"
fi

echo "== 6. a paint that raises keeps the last good pixels =="
if run fail deco-fail.lua --clients 1 \
        --dispatch "lua,attach_all" --dispatch "lua,break_it"; then
    read -r X Y W H F <<<"$(geom_line 1)"
    expect "last good pixels still on screen" "$(count "$SHOT" ff0000)" \
        "count=$((W * 24)) box=$X,$((Y - 28))+${W}x24"
    expect_log "logged with a traceback" "stack traceback:"
    expect_log "named the script's own error" \
        "deliberate paint failure from the gate script"
    expect_log "rate limited" "further errors suppressed"
    expect_log "disabled after the cutoff" \
        "disabled after 10 consecutive failed paints"
    # Ten failures happened inside one second. The contract is one logged
    # line plus a count of what the window ate, not ten lines.
    expect_log_count "exactly one error line for ten failures" \
        "deco paint error:" 1
    expect_log "and the suppressed count adds up to ten" \
        "deco paint: 9 further errors suppressed"
fi

echo "== 7. unimplemented spec fields are refused by name =="
if run reject deco-reject.lua --clients 1 --dispatch "lua,report"; then
    grep -F "PROBE" "$LOG"
    expect_log "on_click" \
        "PROBE on_click=on_click: pointer interaction not yet supported"
    expect_log "on_enter" \
        "PROBE on_enter=on_enter: pointer interaction not yet supported"
    expect_log "on_leave" \
        "PROBE on_leave=on_leave: pointer interaction not yet supported"
    # G1 of the polish leaf: `settle` is wired now, so this asserts the
    # opposite of what it used to. The curve inside it stays refused, by
    # name, because it selects a baked table.
    expect_log "a settle table is accepted" "PROBE settle=accepted"
    expect_log "delay alone is accepted" "PROBE settle_only_delay=accepted"
    expect_log "settle.curve" "PROBE settle_curve=settle.curve: a per-decoration"
    expect_log "a mistyped settle key" "PROBE settle_typo=settle: unknown key"
    expect_log "settle that is not a table" \
        "PROBE settle_not_table=settle: expected a table"
    expect_log "settle.delay of the wrong type" \
        "PROBE settle_bad_delay=settle.delay: expected a number"
    expect_log "settle.delay out of range" \
        "PROBE settle_delay_range=settle.delay: must be between 0 and 500"
    expect_log "settle.duration out of range" \
        "PROBE settle_duration_range=settle.duration: must be between 0 and 2000"
    expect_log "bad anchor" "PROBE anchor_bad=anchor: expected one of"
    expect_log "missing paint" "PROBE no_paint=paint: a paint function"
    expect_log "zero extent" "PROBE zero_extent=extent: an anchored"
    # The control. Without it the refusals above prove only that attach
    # refuses everything.
    expect_log "a plain spec is accepted" "PROBE plain=accepted"
fi

echo "== 8. the vendored shape library draws through these bindings =="
if run shape deco-shape.lua --clients 1 --dispatch "lua,attach_all"; then
    grep -F "PROBE" "$LOG"
    expect_log "all 23 shapes reachable" "PROBE shape_count=23"
    expect_log "three decorations attached" "PROBE attached=3"
    read -r X Y W H F <<<"$(geom_line 1)"

    # rounded_rect spans the full strip but cannot fill its corners.
    top="$(count "$SHOT" ff0000)"
    expect "rounded_rect spans the strip" "${top#*box=}" \
        "$X,$((Y - 28))+${W}x24"
    expect_between "rounded_rect cut its corners" \
        "$(echo "${top%% *}" | cut -d= -f2)" "$((W * 24 - 400))" "$((W * 24))"

    # radial_progress paints for itself, with ten stroke calls.
    bottom="$(echo "$(count "$SHOT" 00ff00)" | cut -d' ' -f1 | cut -d= -f2)"
    expect_between "radial_progress marked the surface" "$bottom" 0 "$((W * 24))"

    # cr:transform moved the rectangle down by exactly 10 logical pixels.
    expect "transform offset the shape" "$(count "$SHOT" 0000ff)" \
        "count=$((24 * (H - 10))) box=$((X - 28)),$((Y + 10))+24x$((H - 10))"
fi

echo "== 10. a config reload destroys every decoration =="
if run reload deco-reload.lua --clients 1 \
        --dispatch "lua,attach_all" --dispatch "reload_config" \
        --dispatch "lua,check_stale"; then
    grep -F "PROBE" "$LOG"
    expect_log "attached before the reload" "PROBE attached=1"
    expect_log "reload happened" "[lua] loaded"
    expect_log "no stale handle resolves afterwards" \
        "PROBE stale_resolved=0 decos_in_new_state=0"
    expect "the strip is gone" "$(count "$SHOT" ff0000)" "count=0 box=none"
fi

echo "== 11. a plugin that attaches at load time survives its own reload =="
if run boot deco-boot.lua --clients 1 --dispatch "reload_config"; then
    grep -F "PROBE" "$LOG"
    # Twice: once at startup with no windows, once after the reload with one.
    expect_log "nothing to attach at startup" "PROBE boot_attached=0"
    expect_log "attached on reload" "PROBE boot_attached=1"
    read -r X Y W H F <<<"$(geom_line 1)"
    expect "the reload's own decoration survived the reload" \
        "$(count "$SHOT" ff0000)" "count=$((W * 24)) box=$X,$((Y - 28))+${W}x24"
fi

echo "== 12. the paint callback's registry reference is released, both routes =="
if run refs-detach deco-refs.lua --clients 1 --dispatch "lua,detach_route"; then
    grep -F "PROBE" "$LOG"
    # 100 live before, 0 after. A leaked luaL_ref pins its closure and would
    # read 100; LeakSanitizer cannot see this at all, because the registry is
    # freed wholesale when the state closes.
    expect_log "detach releases every reference" \
        "PROBE detach_route attached=100 alive_before=100 alive_after=0"
fi
if run refs-kill deco-refs.lua --clients 2 \
        --dispatch "lua,attach_route" --dispatch "killclient,0" \
        --dispatch "lua,report_after_kill"; then
    grep -F "PROBE" "$LOG"
    expect_log "100 references held while the window lives" \
        "PROBE attach_route alive_before=100"
    expect_log "the window dying releases them too" \
        "PROBE kill_route alive_after=0 clients=1"
fi

echo "== 9. patterns paint, keep their own reference, and refuse bad input =="
if run pattern deco-pattern.lua --clients 1 \
        --dispatch "lua,attach_all" --dispatch "lua,report"; then
    grep -F "PROBE" "$LOG"
    read -r X Y W H F <<<"$(geom_line 1)"
    # Both ends of the gradient, sampled two pixels in from each edge. The
    # exact values are what a red-to-blue ramp across 1160 logical pixels
    # produces at those two columns, so a gradient that collapsed to one
    # colour, ignored a stop, or ran the wrong way reads differently.
    expect "gradient starts red" "$(pixel "$SHOT" "$((X + 2))" "$((Y - 16))")" \
        "fe0001"
    expect "gradient ends blue" \
        "$(pixel "$SHOT" "$((X + W - 3))" "$((Y - 16))")" "0100fe"
    # Collected before the fill that used it; cairo_set_source() took its own
    # reference, so the strip is still there.
    expect "solid pattern survived collection" "$(count "$SHOT" 00ff00)" \
        "count=$((W * 24)) box=$X,$((Y + H + 4))+${W}x24"
    expect_log "colour stop on a solid is refused" \
        "PROBE stop_on_solid=false|"
    expect_log "unknown extend is refused" "PROBE bad_extend=false|"
    expect_log "a known extend is accepted" "PROBE good_extend=true"
fi

if [ "$rc" = 0 ]; then
    echo "deco-lua PASS${ONLY:+ ($ONLY only)}"
else
    echo "deco-lua FAIL" >&2
fi
exit "$rc"
