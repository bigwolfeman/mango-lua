# Gates: L1-FILE — file the six deferred defects

Scope: tasks.md T098-T103. Each is a real pre-existing defect found while
researching this feature and deliberately kept out of scope, because fixing any
of them perturbs the pixel diff that makes Gate 1 meaningful. Filing them is
what stops them being lost.

Each note goes in `.agents/notes/proposed/bug-fix/` and must state the observed
wrong behaviour, the exact file and line, why it is out of scope here, and how
it would be verified with `tools/gate-suite.sh`.

- [x] G1: six notes exist, one per defect
  CHECK: ls .agents/notes/proposed/bug-fix/*.md | wc -l
  EXPECT: /^6\s*$/m
  EVIDENCE: `6` — shadow-offset-bias, config-validation-silent-success,
  blur-dead-store, window-snap-border-width, clip-over-extension-eats-border,
  smartgaps-ignored-in-center-placement (all dated 2026-09-04).

- [x] G2: each note's Status matches its folder
  CHECK: grep -L "^Status: proposed" .agents/notes/proposed/bug-fix/*.md | wc -l
  EXPECT: /^0\s*$/m
  EVIDENCE: `0` — all six files open `# Agent Note: <title>` / blank /
  `Status: proposed`.

- [x] G3: each note carries the mandatory sections
  CHECK: for f in .agents/notes/proposed/bug-fix/*.md; do grep -q "## Problem" "$f" && grep -q "## Proposal" "$f" && grep -q "## Alternatives considered" "$f" && grep -q "## Acceptance criteria" "$f" || echo "MISSING $f"; done | wc -l
  EXPECT: /^0\s*$/m
  EVIDENCE: `0` — all six also carry `## Risks`, checked separately.

- [x] G4: every claimed line number is verified against the tree, not copied
      from tasks.md. tasks.md line numbers were recorded during research and
      at least one may have drifted.
  EVIDENCE: Every citable line was opened and read (not grep-matched) against
  this worktree, fast-forwarded to `001-scriptable-decorations` (c1638b8) to
  get `specs/`/`.agents/` at all — the branch started at 3164a92, 2 commits
  behind. One drift found: `parse_config.h`'s `return parse_correct ||
  keybindings_conflict;` is at line **4445**, not the 4444 both `tasks.md`
  and `research.md` cite (4444 is now a blank line) — corrected in the T099
  note. `box_shadow.frag:73` is upstream scenefx, not vendored here; fetched
  the pinned rev (`37ccd723b`, per `flake.lock`) from `wlrfx/scenefx` via
  `gh api` and confirmed line 73 is inside `main()`'s shadow-alpha
  computation, at the true path `render/fx_renderer/shaders/box_shadow.frag`
  (not the bare filename `research.md` cites). All five remaining lines
  (`animation/client.h:318-323`, `animation/layer.h:204-208`, `mango.c:1981`,
  `animation/client.h:662-666`, `fetch/client.h:94`) matched exactly, byte
  for byte, on read. `animation/client.h:505-520` (T100) is a one-line-off
  paraphrase of the real statement span (504-521); noted and corrected in
  that note without treating it as a drift worth its own callout.

- [x] G5: T099 is marked as the highest severity of the six, with its reason.
      `parse_config()` returns `parse_correct || keybindings_conflict`, so
      `mango -p` reports success on a malformed config that also has a keybind
      conflict — and `mango -p` is the gate the Nix build-time validation runs.
  CHECK: grep -rl "keybindings_conflict" .agents/notes/proposed/bug-fix/ | wc -l
  EXPECT: /^1\s*$/m
  EVIDENCE: `1` (config-validation-silent-success.md only). That note also
  traces the exit code end to end: `mango.c:7666`
  (`return parse_config() ? EXIT_SUCCESS : EXIT_FAILURE;`) and
  `nix/hm-modules.nix:235` (`mango -c "$out" -p || exit 1`), confirmed by
  direct read, not inferred.
