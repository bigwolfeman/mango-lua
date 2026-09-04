#!/usr/bin/env bash
# Drive one client into the urgent state and measure all three border states
# in a single capture.
#
#   tools/probe/urgent-state.sh [OUT.png]
#
# The urgent state has no dispatch command and no Lua setter, so the only way
# to reach it is a real xdg-activation request. foot sends one on BEL when
# `[bell] urgent=yes` and the window does not have keyboard focus, so the
# first client rings its own bell once the second client has taken focus.
# config.focus_on_activate must be 0, or urgent() focuses the window instead
# of marking it (src/mango.c, urgent()).
#
# Prints one line per state and exits non-zero if any state is missing.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

CONF=tools/gate-conf/urgent.conf
OUT="${1:-/tmp/urgent-state.png}"
MANGO_HARNESS_ROOT="$(mktemp -d /tmp/mgh.XXXXXX)"; export MANGO_HARNESS_ROOT
trap 'mango_stop; rm -rf "$MANGO_HARNESS_ROOT"' EXIT

mkdir -p "$MANGO_HARNESS_ROOT/home/.config/foot"
printf '[bell]\nurgent=yes\nsystem=no\n' > "$MANGO_HARNESS_ROOT/home/.config/foot/foot.ini"

mango_start "$CONF" >/dev/null || exit 1
mango_run foot --title gate-1 -e sh -c 'sleep 4; printf "\a"; sleep 600' >/dev/null
sleep 0.8
mango_run foot --title gate-2 -e sleep 600 >/dev/null
sleep 6

mango_shot "$OUT" || { echo "urgent-state: capture failed" >&2; exit 1; }
mango_msg get all-clients 2>/dev/null > "${OUT%.png}.json"

if ! grep -q '"is_urgent":true' "${OUT%.png}.json"; then
    echo "urgent-state: no client reached the urgent state" >&2
    exit 1
fi

focus=$(./tools/measure-border.py "$OUT" --color ff00ff 2>&1)
urgent=$(./tools/measure-border.py "$OUT" --color 0000ff 2>&1)
echo "  focused $focus"
echo "  urgent  $urgent"

# Both states must place content on the same reserved grid: left 5, top 8.
fo=$(sed -n 's/.* content=\([0-9]*\),\([0-9]*\) .*/\2/p' <<<"$focus")
uo=$(sed -n 's/.* content=\([0-9]*\),\([0-9]*\) .*/\2/p' <<<"$urgent")
fw=$(sed -n 's/.* top=\([0-9]*\) .*/\1/p' <<<"$focus")
uw=$(sed -n 's/.* top=\([0-9]*\) .*/\1/p' <<<"$urgent")
if [ "$fo" = "$uo" ] && [ "$fw" = 8 ] && [ "$uw" = 5 ]; then
    echo "urgent-state PASS: focus draws $fw, urgent draws $uw, both content rows at y=$fo"
else
    echo "urgent-state FAIL: focus top=$fw urgent top=$uw content rows $fo vs $uo" >&2
    exit 1
fi
