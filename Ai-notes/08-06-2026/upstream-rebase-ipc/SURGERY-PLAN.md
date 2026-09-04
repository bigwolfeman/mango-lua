# Upstream Rebase + IPC Rewrite — Surgery Plan

**Status:** Planning only. No compositor code changes yet.  
**Branch:** `plan/upstream-rebase-ipc` (from `main` @ `dd27ef8`)  
**Date:** 2026-08-06  
**Authors:** Wolfe + Grok

---

## 0. References (do not lose these)

| What | Where | SHA / notes |
|------|--------|-------------|
| **Our fork (Lua reference)** | this repo `main` / this branch tip | `dd27ef8` — treat as **read-only reference** after merge base work starts |
| **Upstream clean tree** | sibling worktree | `/home/wolfe/Projects/OS-Projects/mangowc-upstream-ref` @ `c33047e` (`upstream/main`, 0.15.6+19) |
| **Fork base (shared ancestor)** | `bb0160d` | `feat(nix): add build-time configuration validation` (~0.12.8 era) |
| **Divergence** | — | **426 behind**, **3 ahead** (all Lua) |

Commands to refresh the upstream worktree later:

```bash
git -C /home/wolfe/Projects/OS-Projects/mangowc-upstream-ref fetch origin  # if needed
# Or from mango-lua:
git fetch upstream
git -C ../mangowc-upstream-ref checkout --detach upstream/main
```

**Rule of the road:** The current Lua stack is a **behavioral spec + algorithm reference**, not a patch series to rebase. After taking upstream as the new base, we **re-implement** the Lua layer against new types, new IPC, and new include graph.

---

## 1. What changed (the two worlds)

### 1.1 Old world (our fork — the reference)

```
shell/script
    │
    │  mmsg -s -d lua,session_save
    │  (Wayland client, dwl-ipc-unstable-v2)
    ▼
zdwl_ipc_manager_v2 / zdwl_ipc_output_v2
    │
    ▼
src/ext-protocol/dwl-ipc.h :: dwl_ipc_output_dispatch()
    │  if dispatch == "lua" → lua_getglobal + lua_pcall
    │  else → parse_func_name + compositor dispatch
    ▼
static lua_State *L   (forward-decl before ext-protocol/all.h)
```

Status path:

```
printstatus(void)
  → wl_signal_emit(&mango_print_status, NULL)
  → lua_fire_hook_status()          [LUA_PLUGIN]
  → (listener) dwl_ipc_output_printstatus / ext-workspace
```

Client identity for Lua: **private 512-slot handle table** (`uint64` gen+slot), not a compositor-stable id.

### 1.2 New world (upstream — the target)

```
shell/script
    │
    │  mmsg dispatch togglefloating
    │  mmsg get focusing-client
    │  mmsg watch all-clients
    │  (AF_UNIX SOCK_STREAM, path from $MANGO_INSTANCE_SIGNATURE)
    ▼
src/ipc/ipc.h :: handle_command / handle_watch_command
    │  text protocol, JSON responses (cJSON)
    │  dispatch <fn>[,args...] [client,<id>]
    ▼
parse_func_name + Arg (now void (*)(const Arg *); optional arg.tc = client_by_id)
```

Status path:

```
printstatus(enum ipc_watch_type type)
  → wl_signal_emit(&mango_print_status, &type)
  → handle_print_status() fans out:
        ipc_notify_keymode / kb_layout / focusing_client /
        all_tags / all_clients / all_monitors /
        per-client / per-monitor / tags / last_open_surface /
        mango_ext_workspace_printstatus
```

Client identity for IPC: **`uint32_t Client.id`** from `generate_client_id()` in `src/action/client.h` (`++next_client_id` at map time).

**dwl-ipc is gone:** protocol XML deleted, `DwlIpcOutput` gone, `mmsg` is a 157-line socket client. Deprecation commit: `0182e24 deprecate: not need dwl ipc anymore`.

### 1.3 Side-by-side CLI (user-visible break)

| Old (our docs / plugins) | New (upstream) |
|--------------------------|----------------|
| `mmsg -s -d lua,session_save` | **Must invent** e.g. `mmsg dispatch lua,session_save` |
| `mmsg -s -d reload_config` | `mmsg dispatch reload_config` |
| `mmsg -g` / `-w` flag soup | `mmsg get …` / `mmsg watch …` |
| Wayland protocol, no env required beyond compositor | **Requires `$MANGO_INSTANCE_SIGNATURE`** (socket path) |
| Status events via protocol objects | NDJSON lines on the unix socket |

Anything in README, session plugin comments, or user muscle memory that uses `-s -d` is dead until we document the new form.

---

## 2. Strategy (agreed direction)

1. **Do not merge-resolve our 3 commits onto 426 upstream commits** as the primary path.  
   Preferred: **reset base to upstream**, then **rebuild Lua** with this doc as checklist.  
   Alternative (only if preferred later): merge with heavy conflict resolution — same touch list, worse noise.
2. Keep **`main` / `dd27ef8` and files under `src/lua_plugin.h` etc. as the reference implementation**.  
   Copy algorithms (handles, hooks, rules, timers, ui_client) by re-typing into the new tree.
3. **IPC bridge is greenfield** on `src/ipc/ipc.h` — do not try to preserve `dwl-ipc.h`.
4. **No code in this phase.** This doc + branch + upstream worktree only.

---

## 3. Inventory of our Lua stack (what must come back)

### 3.1 Files that are “ours” (entirely or majority)

| Path | Role | Re-home notes |
|------|------|----------------|
| `src/lua_plugin.h` | Core: handles, hooks, mango.* API, timers, rules | Port onto new Client/Monitor; fix any field renames |
| `src/ui_client.h` | mango-ui unix socket client | Mostly independent of compositor IPC; still needs `L`, event loop |
| `src/common/json_mini.c` / `.h` | NDJSON for ui_client | Keep; upstream uses **libcjson** for compositor IPC — two JSON stacks is OK |
| `assets/init.lua.default` | Plugin loader | Update any mmsg examples |
| `assets/util/*.lua` | spawn_target, rules | Audit for Client field names / mmsg |
| `assets/plugins/session.lua` | session save/restore; **documents `mmsg -s -d lua,session_*`** | **Must change docs + global names stay** |
| `assets/plugins/per_tag_mode.lua` | per-tag mode | Audit |
| `install-lua-session.sh` | parallel session install | Keep fork hygiene |
| `meson.build` Lua bits | luajit / lua-5.4, `-DLUA_PLUGIN`, asset install | Re-apply on upstream meson |
| `README.md` fork sections | | Rewrite against new mmsg |
| `src/CLAUDE.md` / `CLAUDE.md` | | Rewrite include order + IPC section |

### 3.2 Files we patched that upstream also owns (conflict / re-apply sites)

| Path | Our delta | Upstream reality |
|------|-----------|------------------|
| `src/mango.c` | Lua includes, `L` forward-decl, hook call sites, `rule_target_monitor`, old `printstatus(void)` | Massive rewrite; new `printstatus(type)`, `ipc_init/cleanup`, Client.id, groups, HDR, … |
| `src/ext-protocol/dwl-ipc.h` | **IPC→Lua bridge** | **DELETED** |
| `src/config/parse_config.h` | `lua_fire_config_reload_hook` after reload | `printstatus(IPC_WATCH_ARRANGGE)` + `void`/`return` shape changes |
| `src/dispatch/bind_define.h` | `spawn_with_pid()` + `int32_t spawn_on_empty` | `void` return types, many new dispatches |
| `meson.build` | Lua deps + `json_mini.c` | cJSON dep, no dwl-ipc scanner for mmsg |
| `README.md` | Fork identity | Upstream rewrite |

### 3.3 Dry-run merge conflict map (already executed, then aborted)

Recorded for historical conflict shape — **not the preferred apply strategy**:

| File | Markers | Nature |
|------|---------|--------|
| `src/mango.c` | 10 | Lua hooks vs printstatus/ipc/overview |
| `meson.build` | 3 | Lua vs new sources |
| `README.md` | 2 | Docs |
| `src/config/parse_config.h` | 1 | reload hook vs new printstatus |
| `src/dispatch/bind_define.h` | 1 | spawn_with_pid vs spawn_on_empty signature |
| `src/ext-protocol/dwl-ipc.h` | modify/delete | **Must not resurrect**; port bridge only |

---

## 4. IPC surgery — annotated target map

Work against the **upstream worktree** file:

`/home/wolfe/Projects/OS-Projects/mangowc-upstream-ref/src/ipc/ipc.h` (~1083 lines)

### 4.1 Architecture of upstream IPC (annotated regions)

| Lines (approx, @ c33047e) | Region | Surgery? |
|---------------------------|--------|----------|
| 12–30 | `ipc_watch_client`, watch list | No — leave as-is |
| 32–39 | `ipc_client_state` | No |
| 46–72 | `monitor_by_name`, `client_by_id` | **Use** for Lua-facing client targeting if we expose ids |
| 74–231 | JSON builders (`build_client_json`, monitors, tags) | Optional: mirror fields into `lua_push_client` later |
| **239–450** | **`handle_command`** | **PRIMARY SURGERY SITE** |
| 367–429 | `dispatch ` branch: tokenize, `parse_func_name`, optional `client,<id>` | **Insert `lua` dispatch branch here** |
| 452–650 | Watch mode | Optional: `watch` for Lua status is **not required** if we keep internal hooks |
| 654–726 | Socket accept / read loop | No |
| 728–1014 | `ipc_notify_*` | No (Lua status stays on compositor hooks) |
| 1016–1083 | `ipc_init` / `ipc_cleanup` | **Ensure `lua_plugin_init` order relative to `ipc_init`** (see §6) |

### 4.2 Exact insertion point: Lua dispatch (new bridge)

**Old code location (reference only):**  
`src/ext-protocol/dwl-ipc.h` → `dwl_ipc_output_dispatch()` lines ~290–318 (`#ifdef LUA_PLUGIN` block).

**New code location:**  
`src/ipc/ipc.h` → inside `handle_command`, in the  
`else if (strncmp(cmd, "dispatch ", 9) == 0)` branch, **after** tokenizing into `tokens[]`, **before** `parse_func_name`.

Proposed semantics (design, not code):

```
Input:  "dispatch lua,session_save" 
        "dispatch lua,session_restore,foo"
        optional: "dispatch lua,fn,a,b client,12"  — client arg ignored unless we want it later

tokens[0] == "lua"
tokens[1] == global function name
tokens[2..] == string args to lua_pcall

On success: send_static_json(fd, "{\"success\":true}\n");
On missing L / not a function / pcall error: send JSON error; never crash
```

**CLI form for users/plugins:**

```bash
# NEW
mmsg dispatch lua,session_save
mmsg dispatch lua,session_restore

# OLD (dead)
mmsg -s -d lua,session_save
```

**Optional later enhancement:** allow `mmsg dispatch lua,fn` to pass JSON-encoded args (beyond 5 comma tokens). Not required for parity with old bridge (old bridge also maxed at ~5 string args).

**Do not** put the bridge in `mmsg.c` — mmsg is a dumb pipe; compositor owns policy.

### 4.3 What we deliberately do **not** put on the new IPC

| Concern | Why internal hooks stay |
|---------|-------------------------|
| `on_client_map` / unmap / destroy | Need Client* at exact compositor call sites; socket is too late/early |
| `on_focus_change` | Same |
| `on_rule` | Must run inside `applyrules` / title-appid re-fire path |
| `on_tag_view` | Needs old/new tag bitmasks at `view()` |
| `on_status_change` | Can fire from `printstatus` / `handle_print_status` without socket |
| `on_config_reload` / `on_before_reload` | Tied to `reload_config` in parse_config |
| Keybinds `mango.bind` | Must intercept in `keybinding()` before compositor default |

IPC is **only** for out-of-process → in-process Lua entry (`session_save`, debug helpers, etc.).

### 4.4 `printstatus` — coupling without reusing dwl-ipc

**Upstream signature:**

```c
void printstatus(enum ipc_watch_type type);
// emits mango_print_status with &type
// handle_print_status fans out to ipc_notify_*
```

**Our old hook:**

```c
void printstatus(void) {
  wl_signal_emit(&mango_print_status, NULL);
  lua_fire_hook_status();
}
```

**Re-implementation options (pick one when coding):**

| Option | Pros | Cons |
|--------|------|------|
| **A. Call `lua_fire_hook_status()` at end of `printstatus(type)`** | Matches old behavior (every status pulse) | May fire more often with bitmask spam; need reentrancy guard (already have `lua_in_hook`) |
| **B. Call only when `type & IPC_WATCH_ARRANGGE` (or a subset)** | Less noise | Must document which events reach Lua |
| **C. Call from `handle_print_status` after fan-out** | Keeps printstatus pure | Depends on listener registration order |

**Recommendation:** **A** for behavioral parity with the reference; refine with **B** if profiling shows hook storms.

**Every call site** of `printstatus` in upstream already passes a mask — when porting hooks, **never** reintroduce zero-arg `printstatus()`.

### 4.5 mmsg binary / docs

| Item | Action |
|------|--------|
| Upstream `mmsg/mmsg.c` | Take as-is (no Lua knowledge) |
| Our `mmsg/mmsg.c` (825 lines, wayland) | **Discard** after reference notes |
| Protocol `dwl-ipc-unstable-v2.xml` | **Gone** — do not re-add |
| `docs/ipc.md` | Replace with upstream content + **fork section** for `dispatch lua,...` |
| README mmsg examples | Rewrite |
| `session.lua` comments (lines ~685) | Rewrite IPC examples |
| `init.lua.default` comments | Rewrite |

### 4.6 Env / session integration

Upstream IPC requires:

- Compositor: `ipc_init(event_loop)` creates socket, sets `MANGO_INSTANCE_SIGNATURE` (verify exact setenv site when implementing — search `ipc_socket_path` / `setenv` in `ipc.h` + `setup`).
- Clients (terminals, scripts): inherit env from compositor-spawned children.

**Fork check:** `install-lua-session.sh` / desktop entry must still launch the Lua binary so children get the env. No special Lua env var required beyond that.

---

## 5. Full touch-point checklist (compositor re-port)

When the new base is upstream, re-apply in this order.

### Phase P0 — Build skeleton (no behavior)

| # | Touch point | File (upstream base) | What to do |
|---|-------------|----------------------|------------|
| P0.1 | Meson Lua detect | `meson.build` | Port luajit/lua-5.4 block + `-DLUA_PLUGIN` |
| P0.2 | Compile units | `meson.build` | Keep `json_mini.c`; do **not** require dwl-ipc codegen |
| P0.3 | cJSON | `meson.build` | Already required upstream — leave |
| P0.4 | Install assets | `meson.build` | `init.lua.default`, util/, plugins/ |
| P0.5 | Binary/session names | install scripts / desktop | Keep `mango-lua` parallel install |

### Phase P1 — Include graph & globals

Canonical **new** include order (draft — refine when coding):

1. System headers (upstream order, incl. color mgmt / tablet / etc.)
2. `common/util.h`, `draw/text-node.h` (upstream)
3. **`#ifdef LUA_PLUGIN` lua headers**
4. Macros, `enum ipc_watch_type`, structs (Client **with** `id`, groups, …)
5. Static globals
6. action/, animation/, client/, config/, dispatch/, …
7. **`#ifdef LUA_PLUGIN` `static lua_State *L;` forward-decl**  
   - Old reason: dwl-ipc needed L early.  
   - **New reason:** `ipc.h` is included in the same TU and the Lua dispatch branch needs `L`. Place forward-decl **before** `#include "ipc/ipc.h"` (or wherever ipc lands in the include list).
8. `ext-protocol/all.h` (no dwl-ipc)
9. **`#include "ipc/ipc.h"`** (new; not under ext-protocol)
10. layout/, overview/, fetch/, …
11. **`lua_plugin.h` last among large plugins**
12. **`ui_client.h` after lua_plugin.h**

**Update `src/CLAUDE.md`** when this is verified — current CLAUDE.md still describes dwl-ipc ordering.

### Phase P2 — Client / Monitor struct deltas

| Field / concept | Our reference | Upstream | Port action |
|-----------------|---------------|----------|-------------|
| `Client.rule_target_monitor` | `char *` (Lua rules) | absent | **Re-add field** + free in destroy |
| `Client.id` | absent (Lua handles only) | `uint32_t id` at map | Keep; optionally expose as `client.id` in Lua tables **in addition to** `handle` |
| Groups / HDR / shield / force_render / … | absent or older | present | Lua `lua_push_client` may gain fields later — not blocking |
| `Monitor.dwl_ipc_outputs` | present | **gone** | Do not re-add |
| Tag count | fixed | customizable `tagmask` | `lua_push_monitor` / tag hooks must not assume 9 |

### Phase P3 — Lifecycle hooks in `mango.c` (and friends)

Exact **reference** call sites (function names from `dd27ef8`). Re-find equivalents after rebase — names may shift.

| Event | Reference function | Call | Notes |
|-------|-------------------|------|-------|
| Init | `setup()` end | `lua_plugin_init()` | **After** `ipc_init`? Prefer: parse_config → ipc_init → … → lua_plugin_init so scripts can already use IPC if needed. Verify env is set before init.lua runs. |
| Shutdown | `cleanup()` start | `lua_plugin_shutdown()` | **Before** `ipc_cleanup()` so scripts aren't mid-call on dead socket |
| Map | `mapnotify` | `lua_fire_hook(HOOK_CLIENT_MAP, c)` | After client is fully linked; id should exist |
| Unmap | `unmapnotify` | `lua_fire_hook(HOOK_CLIENT_UNMAP, c)` | |
| Destroy | `destroynotify` | copy appid/title/pid → `lua_handle_free` → `lua_fire_destroy_hook` | Order matters: free handle before Client freed |
| Focus | `focusclient` | `lua_fire_focus_hook(c, last)` | After `printstatus(...)` or before — pick consistent order |
| Status | `printstatus` | `lua_fire_hook_status()` | See §4.4 |
| Keybind | key handling | `lua_check_keybinding(mods, sym)` | Return early if consumed |
| Rules | `applyrules` | `lua_fire_rule_hook(c)` | Tier 1 |
| Title | `updatetitle` | `lua_fire_rule_hook` **if mapped** | Pre-map guard — **do not drop** (session restore bug class) |
| Appid | `updateappid` | same mapped guard | xdg only historically |
| Tag view | `view` / tag switch | `lua_fire_tag_view_hook` if tags changed | |
| Config reload | `reload_config` in parse_config | `lua_fire_config_reload_hook()` | Signature of `reload_config` may be `void` now — match upstream return style |
| Fullscreen relocate | `fullscreennotify` / similar | honor `rule_target_monitor` | Re-port block that `setmon`s before fullscreen math |

### Phase P4 — Dispatch / spawn

| Item | File | Notes |
|------|------|-------|
| `spawn_with_pid` | `dispatch/bind_define.h` (or `action/`) | Re-add next to `spawn`; used by `mango.spawn_pid` |
| Dispatch function pointer type | throughout | Upstream uses `void (*)(const Arg *)` in places we used `int32_t` — **lua_api_dispatch** must match |
| `parse_func_name` | | New dispatches exist (group, dwindle, hdr, …) — free win for `mango.dispatch` |
| `arg.tc` / client targeting | ipc dispatch | Lua may later accept client id; handles remain primary for scripts |

### Phase P5 — IPC bridge (the named surgery)

| # | Step | Location |
|---|------|----------|
| P5.1 | Add `#ifdef LUA_PLUGIN` branch for `tokens[0]=="lua"` | `src/ipc/ipc.h` `handle_command` |
| P5.2 | Ensure `L` is visible | Forward-decl order (§P1) |
| P5.3 | JSON success/error responses | Match surrounding `send_static_json` style |
| P5.4 | **No** changes required to `mmsg.c` for basic bridge | |
| P5.5 | Document CLI | `docs/ipc.md` fork appendix + README |
| P5.6 | Update `session.lua` / `init.lua.default` comments | |

### Phase P6 — lua_plugin.h / ui_client.h body port

Port as a unit from reference, then fix compile errors against new fields:

**Hooks to preserve:**

- `on_client_map`, `on_client_unmap`, `on_client_destroy`
- `on_focus_change`, `on_status_change`, `on_rule`
- `on_config_reload`, `on_before_reload`, `on_tag_view`

**mango.* API to preserve (registration table):**

`log`, `get_clients`, `get_monitors`, `get_pertag`, `get_focused`, `spawn`, `spawn_pid`, `proc_ancestors`, `readlink`, `list_dir`, `stat`, `set_tags`, `focus`, `dispatch`, `set_layout`, `set_floating`, `set_fullscreen`, `resize`, `close`, `move_to_monitor`, `set_pertag`, `view_tag`, `get_active_monitor`, `on`, `bind`, `timer`, `timer_cancel`, `get_config`, `set_config`, `get_client_by_pid`, `set_opacity`, `setenv`, `get_clients_by_appid`, `set_master`, `swap_clients`, `insert_after`, `get_output_modes`, `set_output_mode`, plus `mango.ui.*`.

**Handle table:** keep ABA-safe 512 slots; optionally **also** push `id` from `c->id` for alignment with mmsg.

**ui_client.h:** independent of compositor IPC; still needs:

- `event_loop` / `wl_event_loop_add_fd` / timers  
- `L` and registry refs  
- `json_mini` (not cJSON)

### Phase P7 — Userland / packaging

| Item | Action |
|------|--------|
| Plugins under `assets/plugins/` | Runtime smoke after port |
| `~/.config/mango/lua/init.lua` users | Document mmsg CLI break |
| Nix modules | Rebase on upstream nix; re-add any Lua package options if we had them |
| AUR/desktop | `mango-lua` only |

### Phase P8 — Validation (no automated tests exist)

Manual matrix:

1. Nested compositor starts; Lua `init.lua` loads without stderr spam  
2. `mmsg get version` works with `MANGO_INSTANCE_SIGNATURE`  
3. `mmsg dispatch lua,<test_fn>` hits a global that logs  
4. Map/unmap/focus hooks fire (log from init.lua)  
5. `on_rule` + session restore path (pre-map title guard still holds)  
6. Config reload fires before/after hooks  
7. Keybind `mango.bind` consumes key  
8. `mango.ui.ping` if mango-ui present  
9. Session save/restore end-to-end  
10. Build **without** Lua (regression: pure upstream behavior)

---

## 6. Ordering constraints (easy to get wrong)

```
setup():
  parse_config()
  ... create dpy, backend, event_loop ...
  ipc_init(event_loop)          // sets socket + env
  ... globals, protocols ...
  lua_plugin_init()             // loads init.lua — may call mango.spawn etc.
  // do NOT call lua before L is ready; do NOT fire hooks before init

cleanup():
  lua_plugin_shutdown()         // first: cancel timers, drop L
  ipc_cleanup()                 // then socket
  ... rest of compositor teardown
```

**Reentrancy:** keep `lua_in_hook`. New IPC dispatch can re-enter compositor → hooks → Lua; guard must cover IPC-entered pcalls too (old bridge did not set `lua_in_hook` — **consider fixing** when redoing: wrap IPC lua pcall with same guard or a sibling flag).

**Destroynotify:** always `lua_handle_free` before free(Client).

**printstatus from Lua:** if a Lua API calls something that printstatus-es, status hook must not recurse infinitely — existing guard.

---

## 7. Explicit non-goals for the first re-port

- Perfect field parity in `lua_push_client` with every new IPC JSON field (groups, HDR, foreign_toplevel_id, …) — add as needed by plugins  
- Watching compositor state **via** Lua over the socket (we have hooks)  
- Preserving old `mmsg -s -d` CLI (breaking change accepted; document it)  
- Resurrecting dwl-ipc “for compatibility”  
- Auto-merging the 426 commits as a single merge commit without reset (optional later)

---

## 8. Suggested git workflow (when we leave planning)

```text
main (dd27ef8) ──────────────────── reference only
         \
          plan/upstream-rebase-ipc ── this doc

Later:
  git checkout -b rebase/lua-on-0.15.6 upstream/main
  # cherry-pick or re-apply Lua files from main
  # implement P0–P8 against this checklist
  # never force-push main until smoke tests pass
```

Optional: tag `pre-upstream-rebase-lua` on `dd27ef8` for permanent reference.

---

## 9. Risk register

| Risk | Severity | Mitigation |
|------|----------|------------|
| `printstatus` call-site flood → Lua hook storms | Med | Option B bitmask filter; measure |
| Pre-map rule re-fire bug class returns | High | Keep mapped guards; re-read CLAUDE.md section |
| `spawn` / dispatch signature `void` vs `int` | Med | Match upstream; adjust lua wrappers |
| wlroots 0.20 build deps | Med | Build on upstream tree first without Lua |
| Two JSON libraries (cJSON + json_mini) | Low | Accept; different domains |
| Users’ shell scripts use old mmsg flags | High | Loud README + migration snippet |
| `L` visibility into `ipc.h` include order | High | Single TU discipline; CLAUDE.md update |
| Session plugin relies on old IPC comments only | Low | Runtime uses globals, not mmsg internally — verify |

---

## 10. Migration cheat sheet (for eventual user docs)

```bash
# Status / query
# old: mmsg -g
# new: mmsg get focusing-client   # or get all-clients, etc.

# Dispatch compositor
# old: mmsg -s -d killclient
# new: mmsg dispatch killclient

# Dispatch Lua global
# old: mmsg -s -d lua,session_save
# new: mmsg dispatch lua,session_save

# Reload config
# old: mmsg -s -d reload_config
# new: mmsg dispatch reload_config

# Requires:
export MANGO_INSTANCE_SIGNATURE   # set by compositor for children
```

---

## 11. API exposure policy (non-IPC behavior vs Lua surface)

Non-IPC upstream commits (layouts, groups, tag count, hide logic, overview, …)
change **what Lua should expose** less often than they change the **meaning** of
what we already expose. Do not grow the Lua surface to match every new
`Client` field. Use the layers below.

### 11.1 Two impact classes

**A. Semantic drift on the existing surface (high risk)**

| Existing Lua surface | Upstream behavior that can change it | Why it matters |
|----------------------|--------------------------------------|----------------|
| `client.tags` (bitmask int) | Custom tag **count** (`tagmask` not fixed 9) | Session + `per_tag_mode` walk bit positions; N is no longer constant. |
| `client.stack_index` / `set_master` / `swap_clients` / `insert_after` | Dwindle tree, fair/grid, scroller rewrite | “Tiling order” is not always a flat list. Session stack order may be wrong on dwindle tags. |
| `is_fullscreen` (ORs maximize today) | Separate fullscreen / maximize / fake-fs in IPC JSON | Lua is slightly untruthful; session may mis-save. |
| `get_clients` membership | `is_logic_hide`, groups, overview hide paths | “Save all windows” may silently drop or include clients. |
| `on_rule` timing / pre-map | Map/commit/swallow/group paths rewritten | Session restore bug class can return even if the hook still exists. |
| `on_tag_view(mon, new, old)` | Tag mask semantics, multi-tag, carousel | `first_set_bit(new_tags)` in per_tag_mode may be wrong if multi-tag views are common. |
| `mango.dispatch("…")` | New/removed dispatches (`tgmix` gone, multi-trigger binds gone, …) | Pass-through; breaks are config-level, not API-level. |
| `get_pertag` layout name/symbol | New symbols (`DW`, `F`, …) | Session saves layout string; restore may not find old names. |

**B. Brand-new compositor features (groups, HDR, tablet, force_render, …)**

Only force Lua exposure when a **plugin** needs to reason about them.
Not blockers for the first re-port.

### 11.2 What our plugins actually use today (Layer A evidence)

From `session.lua`, `spawn_target.lua`, `rules.lua`, `per_tag_mode.lua`:

**In use:**  
`handle`, `app_id`, `title`, `pid`, `tags`, `monitor`, `is_floating`,
`float_geom`, `stack_index`, `get_clients` filters, `get_monitors`,
`get_pertag`, `on_rule` return table, `on_client_map`, `on_client_destroy`,
`on_tag_view`, `spawn_pid` + `proc_ancestors`, set_tags / move_to_monitor /
set_floating / resize, output modes.

**Not used:**  
groups, HDR/VRR, xwayland flag, scroller proportion, foreign toplevel id,
overview state, dwindle-specific APIs.

So v1 re-port needs **re-validation of old semantics on new physics**, not a
big new surface.

### 11.3 Three layers (do not collapse them)

| Layer | What | Rule |
|-------|------|------|
| **A. Stable core** | Current plugin needs + existing hooks | Port first. Freeze shape unless semantics force a break. |
| **B. Compositor mirror** | Selective parity with upstream IPC JSON | Additive only. Does not block P0–P5. |
| **C. Layout / feature specific** | dwindle tree, groups, overview, HDR control | Only when a plugin or real workflow demands it. |

Do **not** mirror every `Client` field into Lua because upstream grew fields.
That freezes internals that upstream renames often (`opt: rename some var`).

### 11.4 Upstream IPC JSON as an external guide (not a mandate)

Upstream already maintains a public client/monitor schema in
`src/ipc/ipc.h` (`build_client_json` / `build_monitor_json`):

- Client: `id`, `pid`, `appid`, `title`, `monitor`, `tags` **as array**, many
  `is_*` flags, flat geom, `scroller_proportion`, group/swallow/xwayland, …
- Monitor: name, active, HDR/VRR, geom, scale, layout_index/symbol, tags, …

Our Lua table is a **different** contract on purpose:

- `handle` (ABA-safe, in-process) vs IPC `id` (uint32 at map)
- `app_id` vs IPC `appid`
- `tags` as bitmask int vs IPC tag **array**
- nested `geom` vs flat x/y/width/height

Policy when re-porting `lua_push_client` / mutators:

| Decision | Choice |
|----------|--------|
| Primary mutator key | Keep **`handle`** for `mango.focus` / `set_tags` / etc. |
| Compositor id | Also push read-only **`id`** when present so scripts can correlate with `mmsg get client N`. |
| `app_id` name | **Keep** `app_id` (do not rename to `appid`). Optional alias later. |
| Tags | Keep **bitmask** for set/rules (matches compositor). Expose `mango.tag_count()` or `monitor.tag_count` so plugins stop hardcoding 9. |
| Fullscreen / maximize | Split (`is_fullscreen`, `is_maximized`); old combined field can be computed or deprecated. |
| `stack_index` + list ops | Keep for session; document “list layouts; best-effort on dwindle/fair.” No full tree API until session fails for real. |
| Groups / HDR / force_render / tablet | Layer **C** — zero exposure in first port. |

### 11.5 Six decisions to lock before rewriting `lua_push_client`

1. **Identity:** `handle` primary + `id` secondary (recommended: yes).  
2. **Tag model:** bitmask + dynamic tag count discovery (yes).  
3. **Visibility:** should `get_clients()` default-hide `is_logic_hide` /
   overview-hidden / non-focused group members? Session save depends on this.  
4. **Layout restore:** save layout **name** vs symbol; unknown → fallback.  
5. **Tiling order API:** keep list ops; dwindle stack surgery unsupported until proven.  
6. **`on_rule` return table:** re-audit against new `applyrules`/`setmon`
   (monitor+tags together is load-bearing for session).

### 11.6 Process (when coding)

1. Port **Layer A** with eyes open (build + load `init.lua`).  
2. Immediately smoke **session + rules** on dwindle / scroller / multi-tag /
   group-ish workflows — that experiment decides Layer B/C growth.  
3. Only then widen `lua_push_client` toward IPC parity where session/logs
   prove a gap.

Designing “Lua = every Client field in 0.15” up front overfits to churn.

### 11.7 Bottom line

| Question | Answer |
|----------|--------|
| Do non-IPC commits change what Lua should expose? | **Yes for semantics of the old surface; mostly no for brand-new features.** |
| Redesign whole API before porting? | **No.** Freeze Layer A; add `id` + tag_count; fix truthfulness (fullscreen/maximize, visibility). |
| Decision process? | Plugin demand + session smoke on new layouts — not “commit title said feat: group.” |
| Best external guide for “what’s public”? | Upstream `build_client_json` / `build_monitor_json` — **mirror selectively**, don’t become a second IPC. |

---

## 12. Document index

| Doc | Path |
|------|------|
| This plan | `Ai-notes/08-06-2026/upstream-rebase-ipc/SURGERY-PLAN.md` (local; gitignored) |
| Upstream clean tree | `../mangowc-upstream-ref` (worktree) |
| Reference Lua architecture | `src/CLAUDE.md` on this branch (pre-rewrite) |
| Dry-run conflict notes | §3.3 above |
| API exposure policy | §11 above |

---

## 13. Next actions (when Wolfe says go)

1. Tag `dd27ef8` as `pre-upstream-rebase-lua`  
2. Create implementation branch from `upstream/main`  
3. P0 meson + empty `#ifdef LUA_PLUGIN` compile  
4. P1–P3 hooks until `init.lua` loads  
5. P5 IPC bridge + session_save via new mmsg  
6. P6 full API + ui_client (respect §11 Layer A first)  
7. P8 manual matrix + session smoke on new layouts  

**No code until then.**
