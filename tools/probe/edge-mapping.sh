#!/usr/bin/env bash
# Prove that per-edge border widths reach the edge they name.
#
# The pixel gate in tools/gate-suite.sh runs with all four widths equal, which
# is what makes it a valid reading of SC-003 — but it means an edge wired to
# the wrong edge passes it cleanly. This probe closes that hole: it temporarily
# makes client_bw_uniform() return four distinct widths, rebuilds, measures a
# real capture, and restores the source.
#
#   borderpx=3  ->  top=10  right=4  bottom=6  left=2
#
# Run it after any change to the border-width plumbing. It exits non-zero if a
# measured edge disagrees with the value it was given, and it restores the tree
# whether it passes or fails.
set -uo pipefail
cd "$(dirname "$0")/../.."

SRC=src/mango.c
BACKUP="$(mktemp /tmp/mango.c.XXXXXX)"
EXPECT="top=10 right=4 bottom=6 left=2"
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
old = """static inline struct client_bw client_bw_uniform(int32_t v) {
\treturn (struct client_bw){.top = v, .right = v, .bottom = v, .left = v};
}"""
new = """static inline struct client_bw client_bw_uniform(int32_t v) {
\t/* tools/probe/edge-mapping.sh: distinct widths, reverted by that script. */
\treturn (struct client_bw){
\t\t.top = v + 7, .right = v + 1, .bottom = v + 3, .left = v - 1};
}"""
if old not in s:
    print("edge-mapping: client_bw_uniform not in its expected form; "
          "the probe needs updating rather than skipping", file=sys.stderr)
    sys.exit(1)
p.write_text(s.replace(old, new))
PY

ninja -C build-deco >/dev/null 2>&1 || { echo "edge-mapping: build failed" >&2; exit 1; }

check() {
    local label="$1"; shift
    local shot="/tmp/edge-probe-$label.png"
    timeout 150 ./tools/gate-run.sh --conf tools/gate-conf/gaps.conf \
        --out "$shot" "$@" >/dev/null 2>&1
    local focused unfocused
    focused="$(./tools/measure-border.py "$shot" --color ff00ff 2>&1)"
    unfocused="$(./tools/measure-border.py "$shot" --color 00ffff 2>&1)"
    for m in "$focused" "$unfocused"; do
        case "$m" in
            *"$EXPECT"*) ;;
            *) echo "edge-mapping FAIL ($label): expected '$EXPECT' in: $m" >&2; rc=1 ;;
        esac
    done
    echo "  $label focused   $focused"
    echo "  $label unfocused $unfocused"
}

# Wayland only, then with an X11 client: 26 of the border sites are Xwayland
# only and a Wayland-only run exercises none of them.
check wayland --clients 2
check xwayland --clients 1 --x11

if [ "$rc" = 0 ]; then
    echo "edge-mapping PASS: every edge measured the width it was given"
fi
exit "$rc"
