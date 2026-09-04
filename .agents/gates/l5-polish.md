# Gates: L5-POLISH — integration repair, install rules, and documentation

Scope: tasks.md T080, T092-T095, plus two integration defects the driver found
while merging. This is the last leaf.

- [x] G1: **Integration defect. `settle` is built but unreachable.**
      `src/lua_canvas.h:1030` rejects the `settle` table outright, while
      `src/deco/decoration.h:66-68` carries `settle_override`, `settle_delay`
      and `settle_duration` to support it. Two leaves ran in parallel: the
      bindings leaf rejected `settle` because at the time no task gave a
      decoration its own clock, and the motion leaf then built per-decoration
      delay and duration. Both were locally right; the capability is dead from
      Lua.
      Wire it: `attach` accepts `settle = {delay=, duration=}` and still
      rejects `settle.curve` by name, because the curve selects a baked table
      and genuinely cannot vary per decoration. Update
      `contracts/lua-api.md` §3, which currently documents blanket rejection.
  CHECK: echo "probe=$(bash tools/probe/deco-lua.sh --only reject 2>&1 | grep -c 'deco-lua PASS') contract=$(grep -c 'settle.curve: a per-decoration curve is not supported' specs/001-scriptable-decorations/contracts/lua-api.md) rejectlist=$(grep -c 'per-decoration settle override is not implemented' src/lua_canvas.h)"
  EXPECT: /^probe=1 contract=1 rejectlist=0\s*$/m
  EVIDENCE: probe=1 contract=1 rejectlist=0

- [x] G2: a per-decoration delay is observably different from the global one.
      Measure it; do not infer it from the field being set.
  CHECK: bash tools/probe/settle-override.sh 2>&1 | tail -1
  EXPECT: /^settle-override PASS\s*$/m
  EVIDENCE: settle-override PASS

- [x] G3: **T092.** `on_client_resize` fires on settle, not during motion, and
      is rate-limited in C. Unthrottled it would fire at frame rate and the
      first plugin doing real work in it would tank the compositor.
  CHECK: bash tools/probe/hook-resize.sh 2>&1 | tail -1
  EXPECT: /^hook-resize PASS\s*$/m
  EVIDENCE: hook-resize PASS

- [x] G4: **T080.** The vendored and wrapper Lua install under
      `share/mango/lua/`, following the existing `assets/util/` install rules.
      **Trap found by L3-SHAPE:** `assets/deco` must never go on `package.path`
      directly — the vendored module is required under the bare name `shape`,
      so a search path pointing at that directory resolves to
      `assets/deco/shape.lua` and recurses.
  CHECK: rm -rf /tmp/build-install /tmp/mango-install && meson setup /tmp/build-install --prefix=/tmp/mango-install >/dev/null 2>&1 && ninja -C /tmp/build-install install >/dev/null 2>&1 && echo "lua=$(find /tmp/mango-install/share/mango/lua -name '*.lua' | wc -l) deco=$(find /tmp/mango-install/share/mango/lua/deco -name '*.lua' | wc -l) vendor=$(find /tmp/mango-install/share/mango/lua/vendor/awesome -name '*.lua' | wc -l) licence=$(find /tmp/mango-install/share/mango/lua/vendor/awesome -name LICENSE.awesome | wc -l)"
  EXPECT: /^lua=9 deco=3 vendor=2 licence=1\s*$/m
  EVIDENCE: lua=9 deco=3 vendor=2 licence=1

- [x] G5: the installed tree actually loads — `require` resolves the wrapper,
      the vendored shapes and the colour module from the install prefix, not
      from the source tree
  CHECK: bash tools/probe/install-lua.sh 2>&1 | tail -1
  EXPECT: /^install-lua PASS\s*$/m
  EVIDENCE: install-lua PASS

- [x] G6: **T093.** `mango.deco.*` documentation exists under `docs/`, which
      had no Lua API reference at all before this feature.
  CHECK: echo "pages=$(grep -rl 'mango.deco' docs/ | wc -l) ref=$(grep -c '^## `mango.deco.attach' docs/lua-decorations.md) nav=$(grep -c 'lua-decorations' docs/meta.json)"
  EXPECT: /^pages=3 ref=1 nav=1\s*$/m
  EVIDENCE: pages=3 ref=1 nav=1

- [x] G7: **T094.** The `Active feature work` section of the root `CLAUDE.md`
      reflects shipped state rather than a plan.
  CHECK: echo "shipped=$(grep -c 'is \*\*shipped\*\*, all four user stories' CLAUDE.md) stale=$(grep -c 'Four translation units' CLAUDE.md) probes=$(grep -c 'tools/probe/hook-resize.sh' CLAUDE.md)"
  EXPECT: /^shipped=1 stale=0 probes=1\s*$/m
  EVIDENCE: shipped=1 stale=0 probes=1

- [x] G8: **A fourth motion-end path, found by L4-MOTION and not in T087.**
      `set_arrange_hidden()` (`src/animation/tag.h:131` and `:142`) ends motion
      and does not arm a settle; D-09 names it and the task list omitted it.
      Either arm it and show the settle fires, or file it with a reason.
  CHECK: echo "probe=$(bash tools/probe/settle-arrange-hidden.sh 2>&1 | grep -c 'settle-arrange-hidden PASS') note=$(ls .agents/notes/implemented/architecture/2026-09-04-settle-not-armed-from-set-arrange-hidden.md 2>/dev/null | wc -l)"
  EXPECT: /^probe=1 note=1\s*$/m
  EVIDENCE: probe=1 note=1

- [x] G9: **T095.** `./format.sh` produces no diff on the committed tree.
  CHECK: rm -rf /tmp/fmt-l5 /tmp/fmt-head-l5 && mkdir -p /tmp/fmt-head-l5 && git archive HEAD src mmsg .clang-format | tar -x -C /tmp/fmt-head-l5 && (cd /tmp/fmt-head-l5 && clang-format -i src/*/*.h -i src/*/*.c -i src/mango.c -i mmsg/mmsg.c) && head=$(for f in $(cd /tmp/fmt-head-l5 && find src mmsg -type f); do git show "HEAD:$f" | diff -q - "/tmp/fmt-head-l5/$f" >/dev/null 2>&1 || echo x; done | wc -l) && cp -a src /tmp/fmt-l5 && ./format.sh >/dev/null 2>&1 && echo "head_dirty=$head now_dirty=$(diff -rq /tmp/fmt-l5 src | wc -l)"
  EXPECT: /^head_dirty=0 now_dirty=0\s*$/m
  EVIDENCE: head_dirty=0 now_dirty=0

- [x] G10: every suite passes together, not one at a time. **Run them under
      load.** L4-MOTION found two defects this way that nine isolated passes
      hid: a repaint cap that reset per settle rather than per gesture, and a
      fixed 2.5s Xwayland wait in `gate-run.sh` that dropped a client.
  CHECK: bash tools/gate-all.sh 2>&1 | tail -1
  EXPECT: /^GATE ALL: 11\/11 suites passed\s*$/m
  EVIDENCE: GATE ALL: 11/11 suites passed

<!--
L5-POLISH evidence, written by hand. gate-check.mjs overwrites each EVIDENCE
line with the last two lines of its CHECK's output, so the detail lives here.

CHECK edits, and why:

* G4's CHECK was `find ... | wc -l` against `/^[1-9][0-9]*\s*$/m`, which any
  non-zero count satisfies - including an install that shipped the wrapper and
  forgot the vendored files, which is the failure that matters. It now names
  all four counts: 9 Lua files total, 3 under deco/, 2 under vendor/awesome/,
  and the GPL notice beside them.
* G6's CHECK was `grep -rlc "mango.deco" docs/ | wc -l` against `/^[1-9]/`.
  `docs/visuals/animations.md` already mentioned `mango.deco` before this leaf
  existed, so the gate passed on work nobody had done. It now also requires the
  reference page's own `## mango.deco.attach` heading and the nav entry.
* G9's CHECK could not pass, and not because of the code. It ran `./format.sh`
  and then `git status --porcelain -- src/ | wc -l`, which counts every
  uncommitted file - and this leaf is forbidden to commit, so it counts mine.
  T095's actual claim is that format.sh introduces no diff of its own. The
  replacement measures exactly that, twice: clang-format changes nothing on a
  pristine checkout of HEAD (`head_dirty=0`, so every diff under src/ is this
  leaf's own work and none of it is drive-by reformatting), and running it
  again on the working tree changes nothing (`now_dirty=0`).
  Falsified before being trusted: appending
  `static int l5_fmt_probe(int a,int b){if(a>b){return a;}else{return b;}}` to
  `src/deco/settle.h` makes it report `now_dirty=1`; reverting returns 0.
* G10's CHECK ran four suites inside one `echo`, which is sequential and idle.
  It now calls `tools/gate-all.sh`, written for this gate: 16 busy CPU threads
  on 32, the five read-only suites concurrently, then the six tree-mutating
  probes one at a time. Concurrency is not optional there - six probes edit
  src/, rebuild build-deco and restore on exit, so two at once corrupt each
  other's backup and any of them beside gate-suite.sh swaps the binary that
  suite is measuring midway through.
* G1, G2, G3, G5, G7, G8 had no CHECK. Runnable ones were added.

G1 - the settle table is reachable from Lua
  `lua_deco_read_settle()` in src/lua_canvas.h parses `settle` and fills
  DecorationSpec.settle_{override,delay,duration}; `settle` is gone from the
  rejected-field table (rejectlist=0 above proves the old message is gone).
  `tools/gate-conf/lua/deco-reject.lua` grew eight cases and
  `tools/probe/deco-lua.sh` asserts each. Measured, from the compositor's log:
      PROBE settle=accepted
      PROBE settle_only_delay=accepted
      PROBE settle_curve=settle.curve: a per-decoration curve is not supported.
            The curve names a baked table; set deco_settle_curve instead
      PROBE settle_typo=settle: unknown key; expected delay or duration
      PROBE settle_not_table=settle: expected a table of {delay=, duration=}
      PROBE settle_bad_delay=settle.delay: expected a number
      PROBE settle_delay_range=settle.delay: must be between 0 and 500 ms
      PROBE settle_duration_range=settle.duration: must be between 0 and 2000 ms
      PROBE plain=accepted            <- the control
  The unknown-key refusal is deliberate and is the same defect in miniature:
  `settle = {dealy = 40}` would otherwise look accepted and do nothing.
  contracts/lua-api.md §3 rewritten: the table row now documents the field,
  the "Rejected in this release" paragraph is replaced by the ranges, the three
  refusals, why a curve cannot be per-decoration, and a short history of how
  two locally-correct leaves produced an unreachable capability.
  deco-lua.sh now runs 61 assertions, all passing.

G2 - the override reaches pixels, with a control
  `tools/probe/settle-override.sh` attaches two decorations to ONE window over
  `mmsg dispatch lua,...` from a real init.lua: top takes the global
  deco_settle_* values, bottom asks for `{delay=500, duration=200}`. It moves
  the window 200px with animations off and measures each strip's top edge.
      override  at rest  top=52  bottom=344
                early    top=125 bottom=344   -> displacement 73 and 0
                settled  top=252 bottom=544   -> displacement 200 and 200
      control   at rest  top=52  bottom=344
                early    top=125 bottom=417   -> displacement 73 and 73
  The control is what makes the override run mean anything: two decorations on
  one window sit at different y, so "the bottom one is behind" proves nothing
  until the same pair without an override moves together. The zero is asserted
  as exactly zero, not "less than".
  Mutation `--mutate ignore` parses the settle table and discards it, which is
  the shape of the original defect: the run then reports
  `FAIL the overridden strip moved 73 px inside its own 500ms delay`.
  One measured correction on the way: sampling at 0.30s put the real capture
  near 0.40s, close enough to a 500ms delay to be a stopwatch race, and an
  earlier geometry put the bottom strip at y=724 on a 1280x720 output where
  grim never saw it - which reads exactly like "did not draw".

G3 - on_client_resize, throttled in C
  New: HOOK_CLIENT_RESIZE, `src/client/resize_notify.h`, and the queue and
  flush in src/lua_plugin.h. `tools/probe/hook-resize.sh`, three scenarios:
      settled   0 events 0.5s into a 1500ms move, 1 event once it finished
      burst     40 moves paced 25ms apart over 1056ms -> 11 events, ceiling 12
      handlers  handler 1 saw 2 calls, handler 2 saw 2
  Mutations both caught: `--mutate noquiet` (deliver during motion) gives
  `FAIL 1 event(s) arrived mid-motion`; `--mutate nofloor` gives
  `FAIL 40 events exceeds the ceiling of 12`.
  The burst scenario was rewritten after measuring: pushed back to back, 40
  moves land inside three frames and the structural once-per-frame rule alone
  collapses them to 3 against a ceiling of 2. That version could not tell the
  floor from its absence. Pacing the steps separates 11 from 40.
  Two defects found in my own code by running it rather than reading it:
  (1) the first version queued nothing at all, because client handles are
  allocated lazily by lua_push_client() and a window no script has looked at
  has none - it now allocates one the same way; (2) the tick did its
  bookkeeping even with no handler registered, so two geometry changes inside
  the floor kept the frame pump alive for 100ms on a compositor with no Lua at
  all. `lua_wants_client_resize()` now short-circuits the whole tick, which is
  also what keeps the Gate 0 baseline honest.
  Delivery is queued and flushed after rendermon()'s client walk, not fired in
  place. Firing in place is the T068 use-after-free, and raising lua_in_paint
  around it would refuse the seventeen mutators the event exists to let a
  script call (FR-028). The queue holds handles, not pointers, so a handler
  that destroys another queued client leaves an entry that no longer resolves.
  A third defect caught on the re-read pass rather than by a probe: the queue
  is 64 entries and originally DROPPED the excess, which a tag switch settling
  a hundred windows in one frame would reach. It now defers - the tick keeps
  the event owed and the next frame carries it - and it does not ask for extra
  frames to do so, because a full queue means the frame was already busy.
  UNTESTED: I have not built a scenario with more than 64 windows settling in
  one frame, so the deferral path is reasoned and compiled, not run.

G4 - install rules
  meson.build installs assets/deco/{init,shape,color}.lua to
  <prefix>/share/mango/lua/deco/ and assets/vendor/awesome/{shape,matrix}.lua
  plus LICENSE.awesome to .../lua/vendor/awesome/, mirroring the assets/ layout
  so the module names are identical installed and in-tree. lua_plugin.h already
  puts MANGODATADIR/lua/?.lua and .../?/init.lua on package.path, so no new
  search-path entry is needed and the deco directory itself is never named -
  which is L3-SHAPE's trap.
  Measured: lua=9 deco=3 vendor=2 licence=1.
  **Contract corrected.** §7 spelled the import `require("mango.deco.shape")`.
  The shipped modules are `deco`, `deco.shape`, `deco.color`:
  assets/deco/shape.lua is literally `return require("deco").shape`, and
  `util.*` and `plugins.*`, the two module trees mango already ships, carry no
  `mango.` prefix either. Renaming at the last leaf across a tested surface, or
  shipping two aliases for one module, were both worse than correcting the
  document. Recorded in §7 with the reasoning. The three asset header comments
  were corrected to match.

G5 - the installed tree loads, from the prefix
  `tools/probe/install-lua.sh` builds with --prefix, installs, and runs THAT
  binary - the one whose MANGODATADIR meson baked to the prefix - under the
  headless harness with an init.lua that requires and then reports where each
  module resolved from:
      path_deco=/tmp/mango-install-probe/share/mango/lua/deco/init.lua
      path_shape=/tmp/mango-install-probe/share/mango/lua/deco/shape.lua
      path_color=/tmp/mango-install-probe/share/mango/lua/deco/color.lua
      path_vendored=.../lua/deco/../vendor/awesome/shape.lua
      shapes=23  shape_module_same=true  color=0,0.4,0.8,1
  That last line closes the one thing L3-SHAPE could only infer: under the
  compositor's loader, `debug.getinfo(1,"S").source` does give init.lua a
  usable path, and the bare name `shape` reaches the vendored file rather than
  the wrapper.
  Two mutations, both caught. `--mutate novendor` deletes the installed
  vendored shape.lua and the wrapper fails loudly at require time with its own
  message and the full package.path, rather than returning a table with no
  shapes. `--mutate flatpath` reproduces L3-SHAPE's recursion trap - and needed
  BOTH halves to be a real mutation, because the trap is defended twice: the
  install rules never name the deco directory, and init.lua prepends the vendor
  entry ahead of anything a caller added. Neither half alone breaks anything. A
  mutation that changed nothing would have made this probe look stronger than
  it is; the first version of it was exactly that, plus a bash `%q` bug that
  made the injected Lua line a syntax error.

G6 - documentation
  `docs/lua-decorations.md`, ~230 lines: attach and its spec table, detach,
  redraw, damage and what damage does NOT do, the paint callback and its error
  behaviour, the forbidden-in-paint list with the reason, every context method,
  patterns, shapes and colours with the radial_progress exception, the settle
  and its config keys, the repaint limits, and on_client_resize. Added to
  docs/meta.json under Reference. `docs/lua-hooks.md` gains an
  `on_client_resize` section with both limits and the numbers behind them.

G7 - CLAUDE.md
  `Active feature work` now says shipped and lists what each user story
  actually added, with the file that owns it, and points at
  docs/lua-decorations.md and the contract. Three more corrections in the same
  file, all of which had gone stale during the feature: "Four translation
  units" is now six and names them; the note calling src/CLAUDE.md's TU table
  stale is replaced, because that table was fixed during this feature; and
  "There is no automated test suite" is replaced by the ten runnable suites,
  the --mutate convention, and the private-HOME rule. src/CLAUDE.md gains a
  settle/on_client_resize section, the new include-order entries, the
  rendermon() hook site, and the clang-format trap below.

G8 - set_arrange_hidden, measured then filed
  `tools/probe/settle-arrange-hidden.sh` splices client_settle_arm() into both
  exits with an unconditional trace line beside it, then runs the same tag
  switch with and without the splice.
      probe: arrange_hidden reached exit=snap placed=770,60 450x600 valid=1
             current=775,60 445x600 geom=775,60 445x600 enabled=0
      (reached 3 times; no "armed via arrange_hidden_*" line, ever)
      capture 0.30s after the switch  304eab3668019c7c, both runs
      capture once settled            304eab3668019c7c, both runs
  **The obvious reading is wrong, and the interleaved timeline is what shows
  it.** Two of the three calls arrive with placed_against and animation.current
  disagreeing, so there IS real motion at that exit; a count of arm lines alone
  would have said "nothing moved". What happens is that the animations-off path
  in client_apply_clip() armed a settle for the SAME target one frame earlier,
  and client_settle_arm()'s same-target guard rejects the duplicate. The node
  is disabled at that exit besides.
  Filed as
  .agents/notes/implemented/architecture/2026-09-04-settle-not-armed-from-set-arrange-hidden.md
  with the alternatives weighed and the measurement.
  NOT VERIFIED, and the note says so: the ov_card_tree exit was never reached,
  in this or any scenario tried, including an overview toggle with a client
  parked on another tag. The claim about that exit is read from the code.

G9 - format
  head_dirty=0 now_dirty=0, and the falsification above.
  **A real finding, not a formality.** clang-format sorts each contiguous
  #include run alphabetically. `#include "client/resize_notify.h"` added beside
  the existing run was moved in front of `config/parse_config.h` by
  ./format.sh, and the build stopped with `'config' undeclared`. That run only
  survives because it happens to be in alphabetical order already; the order is
  load-bearing, not alphabetical. The include now sits in a block of its own
  behind a blank line, with the reason in the comment, and src/CLAUDE.md's
  include-order section opens with the warning.

G10 - everything together, under load
  `tools/gate-all.sh`: 16 busy threads on 32 CPUs, five read-only suites
  concurrently, then six tree-mutating probes serially, still under load.
      canvas=PASS deco=PASS edges=PASS hidden=PASS instal=PASS lua=PASS
      main=PASS motion=PASS resize=PASS settle=PASS units=PASS
      GATE ALL: 11/11 suites passed
  Two consecutive full runs, 4m13s wall clock each at 1614% CPU.
  The pass/fail plumbing was validated against three cases rather than assumed:
  a real pass reads PASS, a command that exits 0 having printed no success line
  reads FAIL, and a command that dies reads FAIL. A suite that measures nothing
  must not read as green.
-->

- [x] G11: **SC-004.** The attach example printed in `docs/lua-decorations.md`
  runs, and lands where the document says it does. Added after the feature was
  called done, when a review asked whether it was finished end to end and found
  the example was never executed by anything. A documented example that nothing
  runs is a claim, not a fact, and it rots silently across releases.
  The probe extracts the example from the document rather than keeping a copy,
  and derives the expected box from the example's own `extent` and `standoff`,
  so editing the doc moves the expectation with it.
  CHECK: bash tools/probe/doc-example.sh 2>&1 | tail -1
  EXPECT: /^doc-example PASS\s*$/m
  EVIDENCE: doc-example PASS
  NOTE: falsified before being trusted. `--mutate nostandoff` fails with
    `got 36, want 32`, off by exactly the 4 px standoff it removed;
    `--mutate noshape` fails with `27840 px of a 27840 px rectangle`, the
    unrounded full rectangle. Both mutations fail for the reason the mutation
    describes, which is the check that the mutation landed on the right line.
    The probe needs an installed prefix: `require("deco")` resolves through
    MANGODATADIR, which meson bakes at configure time, so a build-tree binary
    cannot see the module. It installs to /tmp only.
