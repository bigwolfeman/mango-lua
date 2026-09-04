# Gates: L2-HOOK — additive hook registration and mango.off

Scope: tasks.md T054-T061. Contract:
`specs/001-scriptable-decorations/contracts/lua-api.md` §1-2.

Facts verified by the driver against the tree, which correct `tasks.md`:

- There are **6** fire functions, not seven: `lua_fire_hook` (generic),
  `lua_fire_config_reload_hook`, `lua_fire_destroy_hook`, `lua_fire_focus_hook`,
  `lua_fire_rule_hook`, `lua_fire_tag_view_hook`. `HOOK_COUNT` is 9, so hook
  ids and fire functions are not one to one. Convert them by reading the file,
  not by counting to seven.
- T060 says three unregister-idiom sites in `session.lua:671-672`. There are
  **two**, at those lines, and neither has the `function() end` shape: both take
  an argument.
- Both duplicate registrations are real: `assets/util/rules.lua:56` against
  `assets/plugins/session.lua:609` for `on_rule`, and
  `assets/util/spawn_target.lua:119` against `session.lua:610` for
  `on_client_map`. `lua_api_on` unrefs the previous handler before storing the
  new one, so whichever loads last silently disables the other.

- [ ] G1: the ref table is two-dimensional with a generation per slot
  CHECK: grep -c "lua_hook_refs\[HOOK_COUNT\]\[16\]" src/lua_plugin.h
  EXPECT: /^1\s*$/m
  EVIDENCE: pending

- [ ] G2: mango.on appends and returns a handle; mango.off is registered
  CHECK: grep -c '"off"' src/lua_plugin.h
  EXPECT: /[1-9]/
  EVIDENCE: pending

- [ ] G3: **two handlers on one event both fire.** This is the bug being fixed;
      today only the second one runs.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/two-handlers.lua --out /tmp/gh3.png --clients 1 >/dev/null 2>&1; grep -c "handler A saw client\|handler B saw client" /tmp/gh3.log
  EXPECT: /[2-9]/
  EVIDENCE: pending

- [ ] G4: a raising handler does not stop later handlers. Each handler gets its
      own lua_pcall and the loop continues past a failure.
  CHECK: grep -c "handler C ran after a raising handler" /tmp/gh3.log
  EXPECT: /[1-9]/
  EVIDENCE: pending

- [ ] G5: mango.off removes exactly one handler, and a stale handle returns
      false rather than removing an unrelated one
  EVIDENCE: pending

- [ ] G6: slot exhaustion is reported the way mango.timer reports it — name the
      limit on stderr, return nil, register nothing. Not a silent drop.
  EVIDENCE: pending

- [ ] G7: on_rule merges field by field with later handlers winning, replaces
      geom and float_geom whole rather than deep-merging, and still produces
      exactly one setmon() and one arrange()
  EVIDENCE: pending

- [ ] G8: the reload snapshot and both unref loops handle the 2-D array. Refs
      belong to a specific lua_State; unref-ing against the wrong one is the
      exact bug the comment at that site records having been fixed once.
  EVIDENCE: pending

- [ ] G9: shipped assets converted, and the two live bugs actually repaired —
      rules.lua and session.lua both work at once, which they do not today
  EVIDENCE: pending

- [ ] G10: build clean, nothing else moved
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning"; bash tools/gate-suite.sh /tmp/g-l2hook 2>/dev/null | tail -1
  EXPECT: GATE: identical
  EVIDENCE: pending
