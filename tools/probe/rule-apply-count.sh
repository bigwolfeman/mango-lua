#!/usr/bin/env bash
# Prove that on_rule with several handlers still applies once.
#
# The contract says the merged override table produces exactly one setmon() and
# one arrange() no matter how many handlers returned a table. That count is not
# observable from Lua, so this probe instruments the two call sites in
# lua_fire_rule_hook, rebuilds, runs three handlers against one client, counts
# the lines, and restores the source.
#
# Expected per rule fire, with three handlers of which two return a table:
#   3 x "[rule] handler"   the handlers themselves
#   1 x "[rule] setmon"    one pass through the monitor branch
#   1 x "[rule] arrange"   one re-tile
#
# The probe sits before the `m != c->mon` guard, so it counts entries to the
# monitor branch rather than actual relocations — with one headless output the
# client is already on the right monitor. Entering that branch once per fire is
# the property under test.
#
# applyrules fires again from updatetitle, so the ratio is what matters, not
# the absolute count: setmon and arrange must each equal the number of fires,
# and handler lines must be three times that.
set -uo pipefail
cd "$(dirname "$0")/../.."

SRC=src/lua_plugin.h
BACKUP="$(mktemp /tmp/lua_plugin.h.XXXXXX)"
SHOT="/tmp/rule-apply-count.png"
rc=0

restore() {
    cp "$BACKUP" "$SRC"
    rm -f "$BACKUP"
    ninja -C build-deco >/dev/null 2>&1
}
trap restore EXIT

cp "$SRC" "$BACKUP"

python3 - "$SRC" <<'PY' || exit 1
import pathlib, sys
p = pathlib.Path(sys.argv[1]); s = p.read_text()

subs = [
 ("""        Monitor *m = lua_find_monitor(mon_name);
        if (m && m != c->mon)
            setmon(c, m, c->tags, false);""",
  """        Monitor *m = lua_find_monitor(mon_name);
        fprintf(stderr, "[rule] setmon\\n");
        if (m && m != c->mon)
            setmon(c, m, c->tags, false);"""),
 ("""    if (c->mon)
        arrange(c->mon, false, false);
}""",
  """    fprintf(stderr, "[rule] arrange\\n");
    if (c->mon)
        arrange(c->mon, false, false);
}"""),
 ("""    while (lua_hook_next(&r)) {
        lua_push_client(L, c);
        if (!lua_hook_call(&r, 1, 1)) continue; /* error already reported */""",
  """    while (lua_hook_next(&r)) {
        fprintf(stderr, "[rule] handler\\n");
        lua_push_client(L, c);
        if (!lua_hook_call(&r, 1, 1)) continue; /* error already reported */"""),
]
for old, new in subs:
    if s.count(old) != 1:
        print("rule-apply-count: anchor not found exactly once; the probe "
              "needs updating rather than skipping:\n" + old.splitlines()[0],
              file=sys.stderr)
        sys.exit(1)
    s = s.replace(old, new)
p.write_text(s)
PY

ninja -C build-deco >/dev/null 2>&1 || {
    echo "rule-apply-count: build failed" >&2; exit 1; }

timeout 150 ./tools/gate-run.sh --conf tools/gate-conf/gaps.conf \
    --lua tools/gate-conf/lua/rule-merge-mon.lua \
    --out "$SHOT" --clients 1 >/dev/null 2>&1

LOG="${SHOT%.png}.log"
handlers=$(grep -c '^\[rule\] handler$' "$LOG" || true)
setmons=$(grep -c '^\[rule\] setmon$' "$LOG" || true)
arranges=$(grep -c '^\[rule\] arrange$' "$LOG" || true)

echo "  handlers=$handlers setmon=$setmons arrange=$arranges"

if [ "$arranges" -lt 1 ]; then
    echo "rule-apply-count FAIL: on_rule never applied" >&2; rc=1
elif [ "$setmons" -ne "$arranges" ]; then
    echo "rule-apply-count FAIL: $setmons setmon for $arranges arrange" >&2; rc=1
elif [ "$handlers" -ne $((arranges * 3)) ]; then
    echo "rule-apply-count FAIL: $handlers handler calls for $arranges applies," \
         "expected $((arranges * 3))" >&2; rc=1
else
    echo "rule-apply-count PASS: 3 handlers per fire, 1 setmon and 1 arrange each"
fi
exit "$rc"
