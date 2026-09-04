#!/usr/bin/env bash
# The fourth motion-end path: set_arrange_hidden() (D-09, L5-POLISH G8).
#
#   tools/probe/settle-arrange-hidden.sh
#
# research D-09 names four places where a window's motion ends. T087 wired
# three. The fourth is set_arrange_hidden() in src/animation/tag.h, which has
# two exits that both clear c->animation.running and neither of which arms a
# decoration settle:
#
#   ov_card_tree  overview: running=false, the node stays ENABLED, and
#                 animation.current is left exactly where it was.
#   else          the no-animation tag switch: the node is DISABLED and then
#                 animation.current is snapped to c->geom.
#
# The question is not whether an arm call compiles there. It is whether arming
# there produces anything a user could see. So the arm is spliced into both
# exits, with an unconditional log line beside it recording the three boxes the
# arm would work from, and the same tag switch is run with and without it.
#
# What the numbers have to distinguish:
#
#   the splice is live          the "reached" line appears
#   the arm actually fires      an "armed via arrange_hidden_*" line appears
#   it changes what is drawn    the captures differ from the unarmed run
#
# A finding of "reached, never armed, captures identical" is a reason to file
# the path rather than wire it. A finding of "armed and the captures differ" is
# a reason to wire it. The probe reports which, and fails only if the splice
# never took effect - at which point neither conclusion would be earned.
#
# Measured result, and it is not the obvious one. The snap exit IS reached with
# placed_against and animation.current disagreeing, so there is real motion
# there. The arm is still refused every time, because the animations-off path
# in client_apply_clip() has already armed a settle for the same target one
# frame earlier and client_settle_arm()'s same-target guard rejects the
# duplicate. The interleaved timeline below is what shows that; a count of arm
# lines on its own would have suggested "nothing moved", which is wrong.
#
# Runs under tools/headless-harness.sh: private HOME, private XDG_RUNTIME_DIR,
# WLR_BACKENDS=headless. It never touches wayland-0.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

SRCS=(src/mango.c src/config/parse_config.h src/deco/settle.h
      src/deco/decoration.h src/animation/client.h src/animation/tag.h)
WORK="$(mktemp -d /tmp/sah.work.XXXXXX)"
BAKDIR="$WORK/orig"
TRAIL=ff0000
rc=0
verdict=""

mkdir -p "$BAKDIR"
restore() {
    mango_stop
    for f in "${SRCS[@]}"; do
        cp "$BAKDIR/$(basename "$f")" "$f"
    done
    rm -f build-deco/mango-debug
    rm -rf "$WORK"
    ninja -C build-deco >/dev/null 2>&1
}
trap restore EXIT
for f in "${SRCS[@]}"; do cp "$f" "$BAKDIR/$(basename "$f")"; done

say()  { echo "  $*"; }
ok()   { echo "  ok   $*"; }
fail() { echo "  FAIL $*"; rc=1; }

# The decorations and the instrumented arm log line come from the motion
# probe's splice, unchanged, so this measures the same code that probe does.
python3 tools/probe/settle-splice.py . || exit 1

arm_splice() {
    python3 - <<'PY' || exit 1
p = "src/animation/tag.h"
s = open(p).read()

TRACE = ('\t\twlr_log(WLR_DEBUG,\n'
         '\t\t\t\t"probe: arrange_hidden reached exit=%s placed=%d,%d %dx%d "\n'
         '\t\t\t\t"valid=%d current=%d,%d %dx%d geom=%d,%d %dx%d enabled=%d",\n'
         '\t\t\t\t"{WHICH}", c->settle.placed_against.x,\n'
         '\t\t\t\tc->settle.placed_against.y, c->settle.placed_against.width,\n'
         '\t\t\t\tc->settle.placed_against.height,\n'
         '\t\t\t\tc->settle.placed_against_valid ? 1 : 0, c->animation.current.x,\n'
         '\t\t\t\tc->animation.current.y, c->animation.current.width,\n'
         '\t\t\t\tc->animation.current.height, c->geom.x, c->geom.y,\n'
         '\t\t\t\tc->geom.width, c->geom.height, c->scene->node.enabled ? 1 : 0);\n'
         '\t\tclient_settle_arm(c, "arrange_hidden_{WHICH}");\n')

ov = """		wlr_scene_node_set_enabled(&c->scene->node, true);
		c->animation.running = false;
		return;"""
assert s.count(ov) == 1, "settle-arrange-hidden: overview anchor moved"
s = s.replace(ov, """		wlr_scene_node_set_enabled(&c->scene->node, true);
		c->animation.running = false;
""" + TRACE.replace("{WHICH}", "ov") + """		return;""", 1)

snap = """		c->animainit_geom = c->current = c->pending = c->animation.current =
			c->geom;"""
assert s.count(snap) == 1, "settle-arrange-hidden: snap anchor moved"
s = s.replace(snap, snap + "\n" + TRACE.replace("{WHICH}", "snap"), 1)
open(p, "w").write(s)
print("settle-arrange-hidden: arm and trace spliced into both exits")
PY
}

conf() {
    local f="$WORK/hidden.conf"
    {
        cat tools/gate-conf/canvas.conf
        echo 'deco_settle_delay=0'
        echo 'deco_settle_duration=2000'
    } > "$f"
    echo "$f"
}

# One run: bring a window up, float it where its decorations are visible, then
# switch tags. Capture just after the switch and again once any settle would
# have finished. Everything measured goes into per-field files so a value that
# contains a space (a pixel-count line does) cannot be split by `read`.
one_run() { # one_run <label>
    local label="$1"
    MANGO_HARNESS_ROOT="$(mktemp -d /tmp/mgh.XXXXXX)"
    export MANGO_HARNESS_ROOT
    mango_start "$(conf)" >/dev/null || return 1
    mango_run foot --title "sah-1" -e sleep 600 >/dev/null
    sleep 1.2
    mango_run foot --title "sah-2" -e sleep 600 >/dev/null
    sleep 1.5

    # Park the second client on tag 2. Overview then builds a card for it while
    # tag 1 is current, which is the only way to reach the ov_card_tree exit:
    # set_arrange_hidden runs for clients NOT on the visible tag.
    mango_msg dispatch tag,2 >/dev/null 2>&1
    sleep 1.0

    mango_msg dispatch movewin,200,120 >/dev/null 2>&1
    sleep 0.4
    mango_msg dispatch resizewin,600,260 >/dev/null 2>&1
    sleep 3.5

    local pid="$MANGO_HARNESS_PID" cpu0 cpu1
    cpu0="$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)"

    # Two switches, so both instrumented exits are exercised in one run:
    # toggleoverview builds the card trees and takes the ov_card_tree exit,
    # view,2 hides the window and takes the snap exit.
    mango_msg dispatch toggleoverview >/dev/null 2>&1
    sleep 1.0
    mango_msg dispatch toggleoverview >/dev/null 2>&1
    sleep 1.0
    mango_msg dispatch view,2 >/dev/null 2>&1
    sleep 0.30
    mango_shot "$WORK/$label-a.png" >/dev/null 2>&1
    sleep 2.5
    cpu1="$(awk '{print $14+$15}' "/proc/$pid/stat" 2>/dev/null || echo 0)"
    mango_shot "$WORK/$label-b.png" >/dev/null 2>&1

    grep -o 'probe: arrange_hidden reached exit=[a-z]*' "$MANGO_HARNESS_LOG" |
        sort | uniq -c > "$WORK/$label.reached"
    grep -o 'deco-settle: armed via [a-z_]*' "$MANGO_HARNESS_LOG" |
        sort | uniq -c > "$WORK/$label.arms"
    grep -o 'probe: arrange_hidden reached exit=.*' "$MANGO_HARNESS_LOG" |
        sort -u > "$WORK/$label.boxes"
    # The interleaving, in order. Which guard inside client_settle_arm() turned
    # the call away depends on what had already armed for the same target, and
    # that is only readable as a sequence.
    grep -E 'probe: arrange_hidden|deco-settle: armed via' "$MANGO_HARNESS_LOG" |
        sed -e 's/^[0-9:.]* \[DEBUG\] //' -e 's/^\[[^]]*\] //' \
            -e 's/ enabled=.*//' -e 's/ moves=.*//' -e "s/on '[^']*' //" \
        > "$WORK/$label.timeline"
    cp "$MANGO_HARNESS_LOG" "$WORK/$label.log"
    mango_stop
    rm -rf "$MANGO_HARNESS_ROOT"

    sha256sum "$WORK/$label-a.png" | cut -c1-16 > "$WORK/$label.sha_a"
    sha256sum "$WORK/$label-b.png" | cut -c1-16 > "$WORK/$label.sha_b"
    python3 tools/pixel-count.py count "$WORK/$label-a.png" "$TRAIL" \
        > "$WORK/$label.pix"
    echo "$(( (cpu1 - cpu0) * 1000 / $(getconf CLK_TCK) ))" > "$WORK/$label.cpu"
    return 0
}

# The wrapper so the compositor runs with -d; the arm line is WLR_DEBUG on
# purpose, because it must be silent in normal use.
DBG=build-deco/mango-debug
printf '#!/bin/sh\nexec "$(dirname "$0")/mango" -d "$@"\n' > "$DBG"
chmod +x "$DBG"
MANGO_BIN="./$DBG"

echo "== baseline: three motion-end paths wired, set_arrange_hidden not =="
ninja -C build-deco >/dev/null 2>&1 || { echo "build failed" >&2; exit 1; }
one_run base || fail "baseline: compositor did not start"

echo "== armed: the same tag switch with both exits arming a settle =="
arm_splice
ninja -C build-deco >/dev/null 2>&1 || { echo "build failed" >&2; exit 1; }
one_run armed || fail "armed: compositor did not start"

if [ -r "$WORK/base.sha_a" ] && [ -r "$WORK/armed.sha_a" ]; then
    say "baseline 0.30s after the switch: $(cat "$WORK/base.sha_a")"
    say "armed    0.30s after the switch: $(cat "$WORK/armed.sha_a")"
    say "baseline once settled:           $(cat "$WORK/base.sha_b")"
    say "armed    once settled:           $(cat "$WORK/armed.sha_b")"
    say "decoration pixels after the switch, armed run: $(cat "$WORK/armed.pix")"
    say "compositor CPU across the settle window: baseline $(cat "$WORK/base.cpu")ms, armed $(cat "$WORK/armed.cpu")ms"
    say "exits reached, armed run:"; sed 's/^/    /' "$WORK/armed.reached"
    say "state at each exit:";       sed 's/^/    /' "$WORK/armed.boxes"
    say "timeline, armed run:";      sed 's/^/    /' "$WORK/armed.timeline"
    say "settle arms, baseline:";    sed 's/^/    /' "$WORK/base.arms"
    say "settle arms, armed run:";   sed 's/^/    /' "$WORK/armed.arms"

    if [ -s "$WORK/armed.reached" ]; then
        ok "the splice is live: set_arrange_hidden reached an instrumented exit"
    else
        fail "no exit was reached at all, so nothing here is evidence about"
        fail "      arming. Fix the scenario before reading any conclusion."
    fi

    if grep -q 'arrange_hidden' "$WORK/armed.arms"; then
        verdict="armed"
    else
        verdict="refused"
    fi

    if [ "$(cat "$WORK/base.sha_a")" = "$(cat "$WORK/armed.sha_a")" ] &&
       [ "$(cat "$WORK/base.sha_b")" = "$(cat "$WORK/armed.sha_b")" ]; then
        ok "both captures are byte-identical with and without the arm"
        if [ "$verdict" = refused ]; then
            ok "VERDICT: every call to client_settle_arm() from this exit is"
            ok "         refused. The timeline above shows why: the ordinary"
            ok "         animations-off path has already armed for the SAME"
            ok "         target before set_arrange_hidden runs, so the"
            ok "         same-target guard turns the fourth call away. The"
            ok "         window's node is disabled at that exit besides."
            ok "         File the path with this measurement; do not wire it."
        else
            ok "VERDICT: the arm fires and nothing on screen changes, because"
            ok "         the client's scene node is disabled at that exit."
            ok "         File the path; wiring it would cost frames for nothing."
        fi
        if grep -q 'exit=ov' "$WORK/armed.reached"; then
            ok "both exits were exercised"
        else
            say "NOTE: the ov_card_tree exit was never reached, in this or any"
            say "      scenario tried (overview with a client parked on another"
            say "      tag included). The measurement above covers the snap"
            say "      exit only. The ov exit leaves animation.current"
            say "      untouched, so there is nothing for a settle to cross"
            say "      there either - but that is read from the code, not run."
        fi
    else
        fail "VERDICT: the captures differ, so arming here DOES change what is"
        fail "         drawn. This path must be wired, not filed."
    fi
fi

if [ "$rc" = 0 ]; then
    echo "settle-arrange-hidden PASS ($verdict)"
else
    echo "settle-arrange-hidden FAIL" >&2
fi
exit "$rc"
