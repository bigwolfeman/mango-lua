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

Leaf's corrections to the above, found by reading the file:

- The driver's list of 6 is itself one short and one wrong. Reading
  `src/lua_plugin.h`, the fire functions are `lua_fire_hook`,
  `lua_fire_focus_hook`, `lua_fire_destroy_hook`, `lua_fire_hook_status`,
  `lua_fire_tag_view_hook`, `lua_fire_rule_hook` and
  `lua_fire_config_reload_hook` — **7 functions**, and the last one contains
  **two** inline fire sites (`on_before_reload` and `on_config_reload`), so
  **8 dispatch sites** were converted. `lua_fire_hook_status` is the one the
  driver's list omits; `lua_fire_config_reload_hook` is on the list but is a
  reload driver rather than a plain fire function.
- **A design deviation, taken deliberately.** `data-model.md` E-06 gives the
  handle encoding as `(slot << 32) | generation`, and three lines later
  requires that "hook slots compact on removal to preserve registration
  order". Those two cannot both hold: after one compaction the slot index in
  a live handle names a different handler. Compaction wins, because it is the
  contract's own "handlers fire in registration order" that depends on it.
  `generation` is therefore a counter unique within the event and never
  reused, the handle packs `(generation << 8) | hook_id`, and `mango.off`
  finds its handler by scanning 16 slots. E-06's stated purpose — that a
  stale `mango.off` can never remove an unrelated handler — is met more
  strongly this way, because a never-reused counter cannot collide at all.
  G5 measures it: a handler registered after a removal still fires last.

Gate authoring note: `gate-check.mjs` matches a non-regex EXPECT with
`String.includes`, so `EXPECT: 0` passes on "10". Every EXPECT below is an
anchored regex with the `m` flag, matched against a single labelled line the
CHECK prints for the purpose. The suite gate (G10) takes about 50 s, inside
gate-check's 120 s default.

- [x] G1: the ref table is two-dimensional with a generation per slot
  CHECK: echo "twod=$(grep -c 'lua_hook_refs\[HOOK_COUNT\]\[16\]' src/lua_plugin.h) gen=$(grep -c 'uint32_t generation; /\* unique within the event' src/lua_plugin.h)"
  EXPECT: /^twod=1 gen=1$/m
  EVIDENCE: twod=1 gen=1
    `static LuaHookSlot lua_hook_refs[HOOK_COUNT][16];` with a _Static_assert
    tying the literal 16 to LUA_HOOK_SLOTS, plus `lua_hook_used[HOOK_COUNT]`
    (live count, packed at the front) and `lua_hook_seq[HOOK_COUNT]`.

- [x] G2: mango.on appends and returns a handle; mango.off is registered
  CHECK: echo "off_table=$(grep -c 'off",  *lua_api_off' src/lua_plugin.h) off_fn=$(grep -c 'lua_api_off' src/lua_plugin.h)"
  EXPECT: /^off_table=1 off_fn=2$/m
  EVIDENCE: off_table=1 off_fn=2
    Runtime confirmation from the G3 run: `[probe] handle A type number,
    handle B type number` — mango.on returned a handle for both, where it
    returned nil for both before the change.

- [x] G3: **two handlers on one event both fire.** This is the bug being fixed;
      today only the second one runs.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/two-handlers.lua --out /tmp/gh3.png --clients 1 >/dev/null 2>&1; grep -c "handler A saw client\|handler B saw client" /tmp/gh3.log
  EXPECT: /^2\s*$/m
  EVIDENCE: 2
    `[probe] handler A saw client` and `[probe] handler B saw client`, both in
    /tmp/gh3.log. Confirmed failing first on the unmodified tree: the
    same command printed 0, and `[probe] handle A type nil, handle B type nil`.

- [x] G4: a raising handler does not stop later handlers. Each handler gets its
      own lua_pcall and the loop continues past a failure.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/two-handlers.lua --out /tmp/gh4.png --clients 1 >/dev/null 2>&1; echo "raised=$(grep -c 'deliberate probe failure' /tmp/gh4.log) after=$(grep -c 'handler C ran after a raising handler' /tmp/gh4.log)"
  EXPECT: /^raised=1 after=1$/m
  EVIDENCE: raised=1 after=1
    `[lua] on_client_map handler 3/4 error: init.lua:16: deliberate probe failure`
    then `[probe] handler C ran after a raising handler`.
    CHECK strengthened over the ledger's original, which counted only the
    "after" line: with the old semantics only one handler existed and it was C,
    so that count passed 1 before the fix. Requiring the logged raise as well
    makes the gate discriminate. A non-string error object is reported by type
    rather than handed to printf as NULL — hook-mutate.lua prints
    `[lua] on_client_map handler 2/4 error: table`.

- [x] G5: mango.off removes exactly one handler, and a stale handle returns
      false rather than removing an unrelated one
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/hook-off.lua --out /tmp/gh5.png --clients 1 >/dev/null 2>&1; echo "order=$(grep -o 'map [ABCD]' /tmp/gh5.log | tr -d ' \n' | sed 's/map//g') b=$(grep -c 'map B' /tmp/gh5.log) offB=$(grep -c 'off(B) = true' /tmp/gh5.log) offB2=$(grep -c 'off(B) twice = false' /tmp/gh5.log) off0=$(grep -c 'off(0) = false' /tmp/gh5.log) offbad=$(grep -c 'off(garbage) = false' /tmp/gh5.log) e=$(grep -c 'status E' /tmp/gh5.log)"
  EXPECT: /^order=ACD b=0 offB=1 offB2=1 off0=1 offbad=1 e=0$/m
  EVIDENCE: order=ACD b=0 offB=1 offB2=1 off0=1 offbad=1 e=0
    B removed and never fires; A and C untouched; D, registered after the
    removal, still fires LAST rather than in B's hole, so compaction kept
    registration order. off twice, off(0) and off(0x7FFFFFFF) all return false.
    Removing a handler of on_status_change left on_client_map alone.

- [x] G6: slot exhaustion is reported the way mango.timer reports it — name the
      limit on stderr, return nil, register nothing. Not a silent drop.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/hook-exhaust.lua --out /tmp/gh6.png --clients 1 >/dev/null 2>&1; echo "named=$(grep -c 'on: all 16 handler slots for .on_status_change. in use' /tmp/gh6.log) accepted=$(grep -c 'accepted 16 of 17, refused 1' /tmp/gh6.log) refill=$(grep -c 'refill after off = number' /tmp/gh6.log) again=$(grep -c 'refill again = nil' /tmp/gh6.log)"
  EXPECT: /^named=2 accepted=1 refill=1 again=1$/m
  EVIDENCE: named=2 accepted=1 refill=1 again=1
    `[lua] on: all 16 handler slots for 'on_status_change' in use`, then
    `[probe] registration 17 returned nil` and `accepted 16 of 17, refused 1`.
    One mango.off frees exactly one slot (`refill after off = number`) and the
    next attempt is refused again — which is what shows the 17th registered
    nothing rather than overwriting a slot.

- [x] G7: on_rule merges field by field with later handlers winning, replaces
      geom and float_geom whole rather than deep-merging, and still produces
      exactly one setmon() and one arrange()
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/rule-merge.lua --out /tmp/gh7.png --clients 1 --settle 5 >/dev/null 2>&1; grep -o 'is_global=true is_overlay=true float_geom=[0-9]*,[0-9]* 700x500' /tmp/gh7.log | head -1; bash tools/probe/rule-apply-count.sh 2>&1 | tail -1
  EXPECT: /^rule-apply-count PASS: 3 handlers per fire, 1 setmon and 1 arrange each$/m
  EVIDENCE: is_global=true is_overlay=true float_geom=289,109 700x500 | rule-apply-count PASS: 3 handlers per fire, 1 setmon and 1 arrange each
    is_overlay=true float_geom=289,109 700x500`, and
    `handlers=3 setmon=1 arrange=1`.
    Each merge rule has a field that can only be explained one way:
    is_global (H1 only) survives; is_overlay (H3 only) is contributed;
    float_geom w/h come back 700x500 where H1 asked 400x300, so the later
    handler wins on a shared key; float_geom x/y come back 289,109 and NOT
    H1's 100,100, so H3's partial table replaced H1's whole rather than
    deep-merging. H2 returning nil cleared nothing.
    `tags=1` is NOT a merge fault: tools/gate-conf/lua/rule-single.lua, one
    handler returning the same merged table, gives the identical line, so the
    map path resets tags after applyrules in both cases. Filed below.
    tools/probe/rule-apply-count.sh instruments the two call sites, since the
    count is not observable from Lua, and restores the tree afterwards.

- [x] G8: the reload snapshot and both unref loops handle the 2-D array. Refs
      belong to a specific lua_State; unref-ing against the wrong one is the
      exact bug the comment at that site records having been fixed once.
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --lua tools/gate-conf/lua/hook-reload.lua --out /tmp/gh8.png --clients 1 --dispatch reload_config --dispatch reload_config --dispatch "lua,probe_spawn" --settle 3 >/dev/null 2>&1; echo "kept=$(grep -c 'reload failed — previous Lua config still active' /tmp/gh8.log) stale=$(grep -c 'off(pre-reload handle) = false' /tmp/gh8.log) survivors=$(grep -c 'gen2 map one\|gen2 map two' /tmp/gh8.log)"
  EXPECT: /^kept=1 stale=2 survivors=2$/m
  EVIDENCE: kept=1 stale=2 survivors=2
    Success path: gen1's three on_client_map handlers all fire, before_reload
    fires, gen2 loads, config_reload fires in the new state, and a client
    spawned after the reload reaches BOTH of gen2's handlers — a loop that
    only reached slot 0 would show one.
    Failure path: gen3 raises during load, `[lua] ERROR loading init.lua —
    keeping previous config`, gen2 is restored from its snapshot including
    `lua_hook_used`, and both of gen2's handlers still fire afterwards.
    A handle minted before a reload returns false from mango.off in both the
    gen2 and gen3 loads, so it is stale rather than dangerous.

- [x] G9: shipped assets converted, and the two live bugs actually repaired —
      rules.lua and session.lua both work at once, which they do not today
  CHECK: bash tools/gate-hook-plugins.sh 2>&1 | tail -1
  EXPECT: /^gate-hook-plugins PASS: both on_rule and both on_client_map handlers ran$/m
  EVIDENCE: gate-hook-plugins PASS: both on_rule and both on_client_map handlers ran
    spawn_target.lua on_client_map x1, session.lua on_client_map x1.
    tools/gate-hook-plugins.sh loads the three real shipped assets into one
    compositor and counts dispatches through a wrapper around mango.on, so the
    assets themselves are unedited by the test.
    **Confirmed failing before the fix.** With src/lua_plugin.h and
    session.lua reverted to HEAD and rebuilt, the same script reported
    `rules.lua on_rule never ran` and `spawn_target.lua on_client_map never
    ran`, with session.lua's two handlers the only survivors — exactly the
    bug, in the direction the load order predicts.
    T060: the two `mango.on(event, function(_) ... end)` unregister sites in
    session.lua are now one `restore_hooks_release()` call using mango.off,
    and restore_session releases before it registers, because a second restore
    would otherwise stack a duplicate pair.

- [x] G10: build clean, nothing else moved
  CHECK: ninja -C build-deco >/dev/null 2>&1; touch src/lua_plugin.h; echo "diag=$(ninja -C build-deco 2>&1 | grep -cE 'error|warning')"; bash tools/gate-suite.sh /tmp/g-l2hook 2>/dev/null | tail -1
  EXPECT: /^GATE: identical to tools\/gate-baseline\/manifest\.txt$/m
  EVIDENCE: diag=0 | GATE: identical to tools/gate-baseline/manifest.txt
    `single ok / two ok / gaps ok / gaps-focusnext ok / gaps-three ok /
    radius ok / x11 ok` then
    `GATE: identical to tools/gate-baseline/manifest.txt`.
    `./format.sh` dirtied nothing — it globs `src/*/*.h`, so `src/lua_plugin.h`
    is outside its reach and keeps the file's own 4-space aligned style.
    Files touched: src/lua_plugin.h, assets/plugins/session.lua,
    docs/lua-hooks.md (new), docs/meta.json, README.md, and new probes under
    tools/. No file owned by another leaf was modified.

## Defects found, not fixed

- **`on_rule`'s `tags` override does not survive the map path.** A handler
  returning `tags = 4` is read and applied, but the client comes back on
  tag 1. Measured identically with one handler and with three, so it is not
  a merge fault and predates this change. Consistent with the pre-map-fire
  note in `src/CLAUDE.md`: something after `applyrules` resets the mask.
  Out of L2-HOOK's scope; `assets/util/rules.lua` and `session.lua` both work
  around it in Lua.
- **`lua_fire_rule_hook` runs outside any `lua_pcall` frame.** It allocates
  Lua values (`lua_push_client`, the merge accumulator), so a Lua memory
  error there would longjmp with no handler and reach `lua_atpanic`. This is
  unchanged from the single-handler code, which had the same exposure through
  `lua_push_client`, and the merge adds one table to it. Worth a separate
  note; not repaired here because it needs the whole function moved inside a
  protected call, which is a different change.

## Not verified

- No multi-monitor run. `setmon` was counted, not observed relocating a client:
  the headless harness has one output, so `m != c->mon` is false and the call
  itself never executes. The gate proves the branch is entered once per fire,
  which is the property T058 asks for.
- `on_focus_change`, `on_client_unmap`, `on_tag_view` and `on_client_destroy`
  were converted to the same loop and compile, but only `on_client_map`,
  `on_status_change`, `on_rule`, `on_before_reload` and `on_config_reload` were
  observed dispatching to several handlers at runtime.
- Nothing was run under ASan, and no 16-handler event was driven at frame rate.
