#!/usr/bin/env bash
# Prove the INSTALLED Lua tree loads, from the compositor, out of the install
# prefix and not out of the source tree (T080).
#
#   tools/probe/install-lua.sh [--mutate NAME]
#
# `meson install` putting files somewhere is not the claim. The claim is that
# require("deco"), require("deco.shape") and require("deco.color") resolve from
# a prefix, that assets/deco/init.lua finds the vendored `shape` module from
# its own installed location, and that every one of those resolutions is a file
# under the prefix. So this builds with --prefix, installs, and runs THAT
# binary - the one whose MANGODATADIR meson baked to the prefix - under the
# headless harness with an init.lua that requires and then reports where each
# module came from.
#
# It also covers the one thing L3-SHAPE could only infer: whether
# debug.getinfo(1, "S").source yields a usable path under the compositor's
# loader, which is how init.lua finds the vendor directory.
#
# --mutate NAME breaks one thing and requires the run to FAIL:
#   novendor    delete the installed vendored shape.lua. The wrapper must fail
#               loudly at require time, not return a table with no shapes.
#   flatpath    reproduce the recursion trap L3-SHAPE found: put the deco
#               directory itself on package.path AND neuter init.lua's own
#               add_search_paths, so the bare name `shape` resolves to
#               deco/shape.lua, which requires deco, which requires shape.
#               Both halves are needed. The trap is defended twice over -
#               these install rules never name the deco directory, and
#               init.lua prepends the vendor entry ahead of anything a caller
#               added - so neither half alone breaks anything, and a mutation
#               that changed nothing would have made this probe look stronger
#               than it is.
#
# Never touches wayland-0 and never installs anywhere but /tmp.
set -uo pipefail
cd "$(dirname "$0")/../.."
source tools/headless-harness.sh

PREFIX=/tmp/mango-install-probe
BUILD=/tmp/build-install-probe
MUTATE=""
rc=0

while [ $# -gt 0 ]; do
    case "$1" in
        --mutate) MUTATE="$2"; shift 2 ;;
        *) echo "install-lua: unknown argument $1" >&2; exit 2 ;;
    esac
done

cleanup() {
    mango_stop
    rm -rf "$PREFIX" "$BUILD" "$WORK"
}
WORK="$(mktemp -d /tmp/il.work.XXXXXX)"
trap cleanup EXIT

say()  { echo "  $*"; }
ok()   { echo "  ok   $*"; }
fail() { echo "  FAIL $*"; rc=1; }

rm -rf "$PREFIX" "$BUILD"
meson setup "$BUILD" --prefix="$PREFIX" >/dev/null 2>&1 || {
    echo "install-lua: meson setup failed" >&2; exit 1; }
ninja -C "$BUILD" install >/dev/null 2>&1 || {
    echo "install-lua: install failed" >&2; exit 1; }

LUAROOT="$PREFIX/share/mango/lua"
say "installed $(find "$LUAROOT" -name '*.lua' | wc -l) Lua files under $LUAROOT"

case "$MUTATE" in
    novendor)
        rm -f "$LUAROOT/vendor/awesome/shape.lua"
        echo "install-lua: MUTATION 'novendor' applied"
        ;;
    flatpath)
        # Half two. Without it init.lua puts the vendor directory in front of
        # whatever the caller added and the flat entry never resolves `shape`.
        python3 - "$LUAROOT/deco/init.lua" <<'MUT' || exit 1
import sys
p = sys.argv[1]
s = open(p).read()
call = "\nadd_search_paths()"
assert call in s, "install-lua: add_search_paths call site moved"
s = s.replace(call, "\n-- MUTATED flatpath: add_search_paths()", 1)
open(p, "w").write(s)
MUT
        echo "install-lua: MUTATION 'flatpath' applied"
        ;;
    "") ;;
    *) echo "install-lua: unknown mutation $MUTATE" >&2; exit 2 ;;
esac

# The script under test. It reports where each module resolved FROM, so a
# module that quietly came out of the source tree is visible rather than
# indistinguishable from a correct install.
INIT="$WORK/init.lua"
{
    if [ "$MUTATE" = flatpath ]; then
        # Lua string quoting, not %q: bash's %q leaves a bare path unquoted
        # and the generated line is then a Lua syntax error, which fails the
        # script for a reason that has nothing to do with the trap.
        printf 'package.path = "%s/deco/?.lua;" .. package.path\n' "$LUAROOT"
    fi
    cat <<'LUA'
local function where(name)
    return tostring(package.searchpath(name, package.path))
end

mango.log("PROBE install path_deco=" .. where("deco"))
mango.log("PROBE install path_shape=" .. where("deco.shape"))
mango.log("PROBE install path_color=" .. where("deco.color"))

local ok_deco, deco = pcall(require, "deco")
if not ok_deco then
    mango.log("PROBE install require_failed=" .. tostring(deco))
    return
end

local n = 0
for _ in pairs(deco.shape) do n = n + 1 end
mango.log("PROBE install shapes=" .. n)

-- The vendored module, reached the way init.lua reaches it: under the bare
-- name, from the search path init.lua derived from its own file location.
mango.log("PROBE install path_vendored=" .. where("shape"))

mango.log("PROBE install shape_module_same="
    .. tostring(require("deco.shape") == deco.shape))

local color = require("deco.color")
local r, g, b, a = color.parse_color("#0066cc")
mango.log("PROBE install color=" .. tostring(r) .. "," .. tostring(g)
    .. "," .. tostring(b) .. "," .. tostring(a))
LUA
} > "$INIT"

MANGO_HARNESS_ROOT="$(mktemp -d /tmp/mgh.XXXXXX)"
export MANGO_HARNESS_ROOT
mkdir -p "$MANGO_HARNESS_ROOT/home/.config/mango/lua"
cp "$INIT" "$MANGO_HARNESS_ROOT/home/.config/mango/lua/init.lua"

MANGO_BIN="$BUILD/mango"
if ! mango_start tools/gate-conf/base.conf >/dev/null; then
    fail "the installed binary did not start"
    echo "install-lua FAIL" >&2
    exit 1
fi
sleep 1.5
grep -F "PROBE install" "$MANGO_HARNESS_LOG" | sed 's/^/  /'
LOG="$WORK/mango.log"
cp "$MANGO_HARNESS_LOG" "$LOG"
mango_stop
rm -rf "$MANGO_HARNESS_ROOT"

field() { grep -o "PROBE install $1=.*" "$LOG" | tail -1 | sed "s/PROBE install $1=//"; }

expect() { # expect <label> <got> <want>
    if [ "$2" = "$3" ]; then ok "$1: $2"; else fail "$1: got '$2' want '$3'"; fi
}

expect_prefix() { # expect_prefix <label> <got>
    case "$2" in
        "$LUAROOT"/*) ok "$1: $2" ;;
        *) fail "$1 did not resolve inside the install prefix: '$2'" ;;
    esac
}

expect_prefix "deco resolved from the prefix"    "$(field path_deco)"
expect_prefix "deco.shape resolved from the prefix"  "$(field path_shape)"
expect_prefix "deco.color resolved from the prefix"  "$(field path_color)"
expect "the wrapper loaded with all 23 shapes" "$(field shapes)" "23"
expect "deco.shape is the same table"  "$(field shape_module_same)" "true"
expect "the colour module parses"      "$(field color)" "0,0.4,0.8,1"

# The one L3-SHAPE could only infer: init.lua derived the vendor directory
# from its own file location under the compositor's loader, so the bare name
# `shape` resolves to the VENDORED file and not to the wrapper's shape.lua.
# realpath -m, because init.lua builds the entry as "<dir>/../vendor/awesome",
# which is the right file spelled with a `..` in it.
VEND="$(realpath -m "$(field path_vendored)" 2>/dev/null)"
case "$VEND" in
    "$LUAROOT"/vendor/awesome/shape.lua)
        ok "the bare name 'shape' reaches the vendored module: $VEND" ;;
    *)
        fail "the bare name 'shape' resolved to '$VEND', not the vendored file"
        fail "      this is the recursion trap: deco/shape.lua requires deco" ;;
esac

if [ "$rc" = 0 ]; then
    echo "install-lua PASS"
else
    echo "install-lua FAIL" >&2
fi
exit "$rc"
