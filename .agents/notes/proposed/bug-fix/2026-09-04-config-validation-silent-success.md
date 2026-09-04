# Agent Note: parse_config() reports success on a malformed-but-conflicting config

Status: proposed

## Problem

`mango -c FILE -p` is the compositor's only automated config validation, and
it can report success on a file that failed to parse.

`parse_config()` (`src/config/parse_config.h:4350`) tracks two independent
booleans and returns their `||`:

```c
bool parse_correct = true;
bool keybindings_conflict = false;
...
parse_correct = parse_config_file(&config, filename, true);
...
keybindings_conflict = check_key_binding_conflicts(&config);
keybindings_conflict |= check_mouse_binding_conflicts(&config);
keybindings_conflict |= check_axis_binding_conflicts(&config);
keybindings_conflict |= check_switch_binding_conflicts(&config);
keybindings_conflict |= check_gesture_binding_conflicts(&config);
...
return parse_correct || keybindings_conflict;
```

The return statement is at line **4445**. `tasks.md` and `research.md` both
cite line 4444; that line is now the blank line directly above the `return`
(a `file_paths_count = 0;`/cleanup block ends at 4443, then a blank line at
4444). One-line drift, corrected here.

`keybindings_conflict` is **true when a conflict is found**, i.e. when
validation *fails*. So the final line reads: report success if parsing
succeeded, *or if a keybind conflict was found*. A config that fails to
parse (`parse_correct = false`) and also happens to define two conflicting
keybindings (`keybindings_conflict = true`) evaluates
`false || true = true` and the function reports success.

This return value is not cosmetic. `main()`'s `-p` flag forwards it directly
as the process exit code (`src/mango.c:7666`):

```c
} else if (c == 'p') {
	return parse_config() ? EXIT_SUCCESS : EXIT_FAILURE;
```

And the Nix Home Manager module runs exactly that at derivation build time
as its only config validation (`nix/hm-modules.nix:235`):

```sh
${cfg.package}/bin/mango -c "$out" -p || exit 1
```

So a generated config that is both malformed and keybind-conflicting passes
Nix's build-time check, gets installed, and only misbehaves once the
compositor actually loads it at runtime — silently, in the one place this
project has automated validation.

## Demonstrated, not only traced

Run against the unmodified tree at c1638b8, `build-deco/mango`:

```
$ printf 'borderpx=notanumber\ntotally_bogus_key=1\n' > bad.conf
$ mango -c bad.conf -p ; echo "exit=$?"
exit=1                          # correctly rejected

$ printf 'borderpx=notanumber\ntotally_bogus_key=1\nbind=SUPER,Return,spawn,foot\nbind=SUPER,Return,spawn,foot\n' > both.conf
$ mango -c both.conf -p ; echo "exit=$?"
exit=0                          # accepted
```

The second config is the first one with a **second** defect added, and that is
what makes it pass. Adding a keybind conflict to a malformed config converts a
build failure into a build success.

`nix/hm-modules.nix:235` is exactly `${cfg.package}/bin/mango -c "$out" -p ||
exit 1`, and it is the only build-time validation in the module. So a Nix
configuration carrying both a typo and a duplicate binding builds green and
installs the broken config.

## Proposal

Separate the two failure modes instead of OR-ing them into one boolean.
`parse_config()` should return failure whenever parsing itself failed,
independent of whether a keybind conflict was also found:

```c
return parse_correct;
```

with `keybindings_conflict` reported separately (it already appears to log
or warn elsewhere in the conflict-check calls; verifying and preserving that
reporting is part of the fix, not addressed by this note). If both signals
are meant to gate the exit code, the correct combination is a conflict being
a hard failure too:

```c
return parse_correct && !keybindings_conflict;
```

Which of the two matches the project's intended semantics for "keybind
conflict exists but the rest of the file is valid" is a product decision for
whoever picks this note up, not something this filing resolves.

## Alternatives considered

**Fix inline in this feature.** Rejected per `PLAN.md`'s scope decision.
`parse_config.h` is one of the two files L2-CONFIG owns in this same feature
tree, but the fix here has zero interaction with the border-width config
keys this feature adds, and folding an unrelated correctness fix into that
diff would make it harder to bisect if the border-key change itself needs
reverting.

**Leave it and rely on `keybindings_conflict` being rare in practice.**
Rejected: rarity is not a bound. The point of `mango -c FILE -p` existing as
a Nix build-time gate is to catch exactly this class of "file has a bug it
would otherwise be a lucky guess to find" case; a validator that can be
defeated by an unrelated, plausible second bug (a keybind conflict, which a
large user-authored config is not unlikely to have) is close to not
validating at all.

## Acceptance criteria

This defect has no pixel signature; `tools/gate-suite.sh` cannot see it and
should not be extended to try. Proof is a direct exit-code check:

```sh
# malformed config (e.g. an unterminated bind= line) that also defines a
# conflicting keybinding
./build/mango -c /tmp/bad-and-conflicting.conf -p; echo "exit=$?"
```

- Before the fix: exit code `0` (`EXIT_SUCCESS`) despite the malformed line.
- After the fix: exit code `1` (`EXIT_FAILURE`).

A second case must not regress: a config that is syntactically valid but has
a keybind conflict and nothing else wrong. Whichever return expression is
chosen (see Proposal) must have an explicit, deliberate answer for that case
rather than inheriting whatever the OR happened to produce.

## Risks

- Changing the return expression changes `mango -c FILE -p`'s exit code for
  any currently-passing config that has a keybind conflict but is otherwise
  valid. That is a user-visible behaviour change for the Nix build-time gate
  and should ship with a changelog note, since a config that built cleanly
  before could start failing the Nix build after.
- `keybindings_conflict` accumulates via `|=` across five independent
  checkers; confirming each of the five actually surfaces its own failure
  (via stderr or similar) before conflicts start hard-failing the build is
  part of doing this fix responsibly, not just flipping the boolean logic.
