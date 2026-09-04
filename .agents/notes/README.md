# Agent Notes

Durable, versioned decision records that ship with the code, per the project's
`.agents/` standard (see root `CLAUDE.md`). Not a scratch pad and not a
duplicate of `docs/experiments/` — a note records a decision and its
alternatives, an experiment records a measured claim.

## Layout

```
.agents/notes/{lifecycle}/{class}/yyyy-mm-dd-topic-title.md
```

- **Lifecycle**: `proposed/` (not built, or partly built), `implemented/`
  (shipped), `rejected/` (declined, kept while the rationale still prevents a
  tempting mistake), `archived/` (frozen, never edited again).
- **Class**, closed set: `feature`, `bug-fix`, `simplification`,
  `architecture`, `process`, `testing`. There is no `refactor` class.
- The date in the filename is when the topic was first proposed, not when the
  note's status last changed.

Every note opens with `# Agent Note: <title>`, a blank line, then
`Status: <status>` matching its folder. A `proposed` note carries five
sections: Problem, Proposal, Alternatives considered, Acceptance criteria,
Risks. An `implemented` note carries: Problem, Decision, Alternatives
considered, Consequences. Alternatives considered must record what was
actually weighed, not be filled in after the fact to satisfy the heading.

## Index

### implemented/testing

- `2026-09-04-headless-gate-harness.md`
- `2026-09-04-curve-probe-negative-t.md`

### proposed/bug-fix

Six pre-existing defects found while researching `001-scriptable-decorations`
and deliberately kept out of that feature's diff, because fixing any of them
would perturb the pixel-identity gate (`SC-003`) the feature's border-width
split depends on. `tasks.md` T098-T103; full evidence trail in
`specs/001-scriptable-decorations/research.md`, "Bugs found, deliberately out
of scope".

- `2026-09-04-shadow-offset-bias.md` — every shadow sits `shadows_size` px
  down and right of its window or layer; upstream (also in the layer path).
- `2026-09-04-config-validation-silent-success.md` — `mango -c FILE -p`, the
  Nix build-time validation gate, reports success on a malformed config that
  also has a keybind conflict. Highest severity of the six: it defeats the
  project's only automated config validation, silently.
- `2026-09-04-blur-dead-store.md` — `client_draw_blur`'s
  ignore-output-clip branch is unconditionally overwritten four lines later;
  blur is mis-sized whenever that branch should apply.
- `2026-09-04-window-snap-border-width.md` — `apply_window_snap` reads the
  global `config.borderpx` instead of the client's own `c->bw`, with the
  reserved/not-reserved condition inverted relative to every other
  border-aware site in the file.
- `2026-09-04-clip-over-extension-eats-border.md` — a visible border stripe
  is eaten when a window slides off an output edge by less than a border
  width.
- `2026-09-04-smartgaps-ignored-in-center-placement.md` — offset-placement
  clamping in `setclient_coordinate_center` ignores `config.smartgaps`, so it
  disagrees with `client_draw_border` about how much space a hidden border
  reserves.
