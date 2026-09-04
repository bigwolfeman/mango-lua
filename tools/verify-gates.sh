#!/usr/bin/env bash
# Re-execute every gate ledger from scratch.
#
# gate-check.mjs does not re-run a CHECK once its box is [x] with evidence, so
# "ALL MET" on a ledger someone already filled in confirms only that the boxes
# and evidence lines are present. This resets the boxes first, so every check
# actually runs.
#
# It resets ONLY gates that carry a CHECK line. A manual gate cannot be
# re-executed by the script, so clearing its box would report it unmet forever
# and bury the real failures among the noise — which is exactly what happened
# the first two times this was done by hand.
#
#   tools/verify-gates.sh [--timeout SECONDS]
#
# The default timeout is 900, not gate-check's 120: several probes here patch,
# rebuild, run scenarios and restore, and a timeout is reported as a failure.
set -uo pipefail
cd "$(dirname "$0")/.."

TIMEOUT=900
[ "${1:-}" = "--timeout" ] && TIMEOUT="$2"

python3 - <<'PY'
import pathlib, re
reset = kept = 0
for p in sorted(pathlib.Path(".agents/gates").glob("*.md")):
    lines = p.read_text().split("\n"); out, i = [], 0
    while i < len(lines):
        m = re.match(r'^- \[x\] (G\d+):', lines[i])
        if m:
            block, j = [lines[i]], i + 1
            while j < len(lines) and not re.match(r'^- \[[ x]\] G\d+:', lines[j]) \
                  and not lines[j].startswith("ABANDON"):
                block.append(lines[j]); j += 1
            if "  CHECK:" in "\n".join(block):
                block[0] = lines[i].replace("- [x]", "- [ ]", 1); reset += 1
            else:
                kept += 1
            out.extend(block); i = j; continue
        out.append(lines[i]); i += 1
    p.write_text("\n".join(out))
print(f"reset {reset} runnable gates; kept {kept} manual gates on their recorded evidence")
PY

fail=0
for f in .agents/gates/*.md; do
    name=$(basename "$f" .md)
    line=$(node ~/.claude/skills/unlazy/scripts/gate-check.mjs --timeout "$TIMEOUT" "$f" 2>&1 | tail -1)
    printf "  %-12s %s\n" "$name" "$line"
    case "$line" in *UNMET*) fail=1 ;; esac
done
[ "$fail" = 0 ] && echo "VERIFY-GATES: every ledger fully met" || echo "VERIFY-GATES: at least one ledger has an unmet gate"
exit "$fail"
