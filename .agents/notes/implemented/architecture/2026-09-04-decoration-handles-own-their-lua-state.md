# Agent Note: A decoration handle records the Lua state its callback lives in

Status: implemented

## Problem

`mango.deco.attach` keeps the script's paint function alive with
`luaL_ref(LL, LUA_REGISTRYINDEX)`. That reference is an entry in one specific
`lua_State`, and a config reload closes one state and opens another. So every
live decoration has to be destroyed before the state its callback lives in is
closed, or its next paint calls `lua_rawgeti` on freed memory.

The obvious reading of `contracts/lua-api.md` §3, "a reload destroys every
decoration", turns into one line: destroy everything just before
`lua_close(L)`. That is what the first implementation did, and it is wrong.

`lua_load_init_script()` runs the new `init.lua` inside `L_new` **before** it
closes the old state. The order is deliberate — it is what lets a failed
reload keep the previous config. But it means a plugin that attaches its
decorations at load time, which is the ordinary shape for a plugin, creates
them in `L_new` and then watches the reload delete them a moment later. The
window ends up bare after every reload, and nothing logs anything.

Two smaller versions of the same confusion sat beside it. `luaL_unref` was
called against the global `L`, which for the length of a reload is not the
state the reference was taken in. And a partial `init.lua` that attached a
decoration before raising left it referencing the `L_new` that the failure
path closes.

## Decision

The handle slot records the owning `lua_State *` alongside the decoration
pointer and its generation. Three things key off it:

- `lua_canvas_destroy_for_state(state)` destroys only the decorations owned by
  the state about to be closed. It is called from all three `lua_close` sites:
  the reload success path with `L`, the reload failure path with `L_new`, and
  `lua_plugin_shutdown` with `L`.
- `lua_canvas_forget()` unrefs against the slot's owner, not the global `L`.
- The paint thunk calls into the owner rather than the global `L`, so the two
  cannot disagree even for the moment a reload has both states open.

`decoration.h` forward-declares `lua_canvas_forget()` and `decoration_destroy()`
calls it, guarded by `LUA_PLUGIN`. Without that hook the Lua layer never hears
about a decoration that dies with its client: the reference leaks and the
handle slot keeps pointing at freed memory.

## Alternatives considered

- **Destroy everything at the top of `lua_load_init_script()`, before the new
  state exists.** Simplest, and it fixes the ordering. Rejected because a
  reload that fails to parse would still have deleted the decorations of the
  config that is being kept, with no way for the surviving script to notice or
  re-create them.
- **Snapshot `deco_generation_counter` before the pcall and destroy only
  decorations below it.** Works for the success path, but the failure path
  needs the opposite half of the same partition and would still be unrefing
  against the wrong state. Two rules where one suffices.
- **Take no reference at all and re-fetch the callback from a Lua table keyed
  by handle.** Moves the same lifetime problem into Lua and adds a table
  lookup per paint.
- **Forbid attaching during load, and document it.** Rejected outright: the
  documented example in `contracts/lua-api.md` is a plugin that decorates
  windows, and load time is where a plugin does its setup.

## Consequences

- A decoration survives the reload that created it, measured:
  `tools/gate-conf/lua/deco-boot.lua` attaches at load time and its strip is
  on screen after `reload_config` (27840 pixels at the expected box). With the
  blunt teardown the same script measures `count=0`.
- Decorations from the previous state are gone after a reload, and a handle
  held across one resolves to nothing: `stale_resolved=0`.
- The paint reference is released by every death route. 100 closures tracked
  through a weak-valued table drop to 0 after detach and after the window is
  killed; LeakSanitizer cannot see this class of leak at all, because the
  registry is freed wholesale at `lua_close`.
- The slot table costs one pointer per slot, 256 slots.
- Gates: `.agents/gates/l3-lua.md` G12 and G13, both mutation-tested.
