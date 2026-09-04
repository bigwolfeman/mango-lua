# Gates: L5-POLISH — integration repair, install rules, and documentation

Scope: tasks.md T080, T092-T095, plus two integration defects the driver found
while merging. This is the last leaf.

- [ ] G1: **Integration defect. `settle` is built but unreachable.**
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
  EVIDENCE: pending

- [ ] G2: a per-decoration delay is observably different from the global one.
      Measure it; do not infer it from the field being set.
  EVIDENCE: pending

- [ ] G3: **T092.** `on_client_resize` fires on settle, not during motion, and
      is rate-limited in C. Unthrottled it would fire at frame rate and the
      first plugin doing real work in it would tank the compositor.
  EVIDENCE: pending

- [ ] G4: **T080.** The vendored and wrapper Lua install under
      `share/mango/lua/`, following the existing `assets/util/` install rules.
      **Trap found by L3-SHAPE:** `assets/deco` must never go on `package.path`
      directly — the vendored module is required under the bare name `shape`,
      so a search path pointing at that directory resolves to
      `assets/deco/shape.lua` and recurses.
  CHECK: meson setup /tmp/build-install --prefix=/tmp/mango-install >/dev/null 2>&1 && ninja -C /tmp/build-install install >/dev/null 2>&1 && find /tmp/mango-install/share/mango/lua -name '*.lua' | wc -l
  EXPECT: /^[1-9][0-9]*\s*$/m
  EVIDENCE: pending

- [ ] G5: the installed tree actually loads — `require` resolves the wrapper,
      the vendored shapes and the colour module from the install prefix, not
      from the source tree
  EVIDENCE: pending

- [ ] G6: **T093.** `mango.deco.*` documentation exists under `docs/`, which
      had no Lua API reference at all before this feature.
  CHECK: grep -rlc "mango.deco" docs/ | wc -l
  EXPECT: /^[1-9]/
  EVIDENCE: pending

- [ ] G7: **T094.** The `Active feature work` section of the root `CLAUDE.md`
      reflects shipped state rather than a plan.
  EVIDENCE: pending

- [ ] G8: **A fourth motion-end path, found by L4-MOTION and not in T087.**
      `set_arrange_hidden()` (`src/animation/tag.h:131` and `:142`) ends motion
      and does not arm a settle; D-09 names it and the task list omitted it.
      Either arm it and show the settle fires, or file it with a reason.
  EVIDENCE: pending

- [ ] G9: **T095.** `./format.sh` produces no diff on the committed tree.
  CHECK: ./format.sh >/dev/null 2>&1; git status --porcelain -- src/ | wc -l
  EXPECT: /^0\s*$/m
  EVIDENCE: pending

- [ ] G10: every suite passes together, not one at a time. **Run them under
      load.** L4-MOTION found two defects this way that nine isolated passes
      hid: a repaint cap that reset per settle rather than per gesture, and a
      fixed 2.5s Xwayland wait in `gate-run.sh` that dropped a client.
  CHECK: echo "main=$(bash tools/gate-suite.sh /tmp/g-p1 2>/dev/null | tail -1 | grep -c 'GATE: identical') deco=$(bash tools/gate-deco.sh /tmp/g-p2 2>/dev/null | tail -1 | grep -c 'DECO GATE: identical') canvas=$(bash tools/probe/deco-canvas.sh 2>&1 | tail -1 | grep -c 'PASS') lua=$(luajit tools/deco-lua-test.lua 2>&1 | tail -1 | grep -c '0 failed')"
  EXPECT: /^main=1 deco=1 canvas=1 lua=1\s*$/m
  EVIDENCE: pending
