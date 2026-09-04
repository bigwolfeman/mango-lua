#!/usr/bin/env bash
# Prove the two duplicate-registration bugs are repaired, on the real shipped
# assets rather than on a probe script.
#
#   assets/util/rules.lua        registers on_rule
#   assets/plugins/session.lua   registers on_rule and on_client_map
#   assets/util/spawn_target.lua registers on_client_map
#
# mango.on used to unref the previous handler, so whichever of each pair loaded
# last silently disabled the other, and plugin load order is raw readdir order.
# This script loads all three into one compositor, maps a client, and checks
# that BOTH members of each pair observe it.
#
# It observes them without editing the assets: every handler is wrapped in the
# init.lua below, so what is measured is the shipped registration reaching the
# shipped callback.
set -uo pipefail
cd "$(dirname "$0")/.."
source tools/headless-harness.sh

MANGO_HARNESS_ROOT="${MANGO_HARNESS_ROOT:-$(mktemp -d /tmp/mgh.XXXXXX)}"
export MANGO_HARNESS_ROOT
cleanup() { mango_stop; rm -rf "$MANGO_HARNESS_ROOT"; }
trap cleanup EXIT

HOMEDIR="$MANGO_HARNESS_ROOT/home"
LUADIR="$HOMEDIR/.config/mango/lua"
mkdir -p "$LUADIR/util" "$LUADIR/plugins"
cp assets/util/rules.lua "$LUADIR/util/rules.lua"
cp assets/util/spawn_target.lua "$LUADIR/util/spawn_target.lua"
cp assets/plugins/session.lua "$LUADIR/plugins/session.lua"

# session.lua's restore_session returns before registering its hooks when
# there is no session file, so give it an empty but well-formed one.
cat > "$HOMEDIR/.config/mango/session.json" <<'JSON'
{"version":1,"monitors":[]}
JSON

cat > "$LUADIR/init.lua" <<'LUA'
-- Count every registration and every dispatch, without touching the assets.
local counts = {}
local real_on = mango.on
mango.on = function(event, fn)
    local owner = debug.getinfo(2, "S").short_src:match("([^/]+)$") or "?"
    local key = owner .. " " .. event
    return real_on(event, function(...)
        counts[key] = (counts[key] or 0) + 1
        io.stderr:write("[plug] " .. key .. "\n")
        return fn(...)
    end)
end

require "util.rules"
require "util.spawn_target"
local session = require "plugins.session"
if type(session) == "table" and type(session.setup) == "function" then
    session.setup()
end

-- session.lua only registers its on_rule / on_client_map handlers inside
-- restore_session, so drive that too. It runs against an absent session.json,
-- which is enough to register and then release the hooks.
_G.plug_restore = function()
    if _G.session_restore then _G.session_restore() end
end
LUA

mango_start tools/gate-conf/gaps.conf >/dev/null || exit 1

# Register session.lua's restore hooks, then map a client so every on_rule and
# on_client_map handler that is live gets a chance to run.
mango_msg dispatch "lua,plug_restore" >/dev/null 2>&1
sleep 0.5
mango_run foot --title plug-1 -e sleep 600 >/dev/null
sleep 3

LOG="$MANGO_HARNESS_LOG"
cp "$LOG" /tmp/gate-hook-plugins.log 2>/dev/null || true
rc=0
want() {
    local n
    # -F: the markers contain [ ] which grep would read as a character class.
    n="$(grep -cF -- "$1" "$LOG" || true)"
    if [ "$n" -lt 1 ]; then
        echo "gate-hook-plugins FAIL: '$1' never ran" >&2
        rc=1
    else
        echo "  $1 x$n"
    fi
}

want "[plug] rules.lua on_rule"
want "[plug] session.lua on_rule"
want "[plug] spawn_target.lua on_client_map"
want "[plug] session.lua on_client_map"

if grep -q "on: all 16 handler slots" "$LOG"; then
    echo "gate-hook-plugins FAIL: slot exhaustion during plugin load" >&2
    rc=1
fi

if [ "$rc" = 0 ]; then
    echo "gate-hook-plugins PASS: both on_rule and both on_client_map handlers ran"
fi
exit "$rc"
