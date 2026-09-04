#!/usr/bin/env bash
# Splice the two curve functions out of src/animation/common.h and build the
# probe against them, so the probe tests shipped code rather than a copy.
set -euo pipefail
cd "$(dirname "$0")/../.."
SRC=src/animation/common.h
OUT=tools/probe

# calculate_animation_curve_at: from its signature to its closing brace.
awk '/^struct dvec2 calculate_animation_curve_at/,/^}$/' "$SRC"  > "$OUT/curve-spliced.inc"
echo "" >> "$OUT/curve-spliced.inc"
awk '/^void init_baked_points/,/^}$/'                    "$SRC" >> "$OUT/curve-spliced.inc"
echo "" >> "$OUT/curve-spliced.inc"
awk '/^double find_animation_curve_at/,/^}$/'            "$SRC" >> "$OUT/curve-spliced.inc"

for fn in calculate_animation_curve_at init_baked_points find_animation_curve_at; do
    grep -q "$fn" "$OUT/curve-spliced.inc" || { echo "splice missed $fn" >&2; exit 1; }
done

# Remove the old binary first. Otherwise a build failure leaves a stale
# probe that still runs and still prints a plausible answer about source
# it no longer compiles against.
rm -f "$OUT/curve-probe"
cc -O0 -g -Wall -Wextra -I"$OUT" -o "$OUT/curve-probe" "$OUT/curve-probe.c" -lm
echo "built $OUT/curve-probe from $(wc -l < "$OUT/curve-spliced.inc") spliced lines"
