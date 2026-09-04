# Gates: L1-FILE — file the six deferred defects

Scope: tasks.md T098-T103. Each is a real pre-existing defect found while
researching this feature and deliberately kept out of scope, because fixing any
of them perturbs the pixel diff that makes Gate 1 meaningful. Filing them is
what stops them being lost.

Each note goes in `.agents/notes/proposed/bug-fix/` and must state the observed
wrong behaviour, the exact file and line, why it is out of scope here, and how
it would be verified with `tools/gate-suite.sh`.

- [ ] G1: six notes exist, one per defect
  CHECK: ls .agents/notes/proposed/bug-fix/*.md | wc -l
  EXPECT: 6
  EVIDENCE: pending

- [ ] G2: each note's Status matches its folder
  CHECK: grep -L "^Status: proposed" .agents/notes/proposed/bug-fix/*.md | wc -l
  EXPECT: 0
  EVIDENCE: pending

- [ ] G3: each note carries the mandatory sections
  CHECK: for f in .agents/notes/proposed/bug-fix/*.md; do grep -q "## Problem" "$f" && grep -q "## Proposal" "$f" && grep -q "## Alternatives considered" "$f" && grep -q "## Acceptance criteria" "$f" || echo "MISSING $f"; done | wc -l
  EXPECT: 0
  EVIDENCE: pending

- [ ] G4: every claimed line number is verified against the tree, not copied
      from tasks.md. tasks.md line numbers were recorded during research and
      at least one may have drifted.
  EVIDENCE: pending

- [ ] G5: T099 is marked as the highest severity of the six, with its reason.
      `parse_config()` returns `parse_correct || keybindings_conflict`, so
      `mango -p` reports success on a malformed config that also has a keybind
      conflict — and `mango -p` is the gate the Nix build-time validation runs.
  CHECK: grep -rl "keybindings_conflict" .agents/notes/proposed/bug-fix/ | wc -l
  EXPECT: 1
  EVIDENCE: pending
