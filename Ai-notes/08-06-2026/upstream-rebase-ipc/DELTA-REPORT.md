# Delta Report — Reference (dd27ef8) → New Base (c33047e, MangoWC 0.15.6)

**Date:** 2026-08-11
**Purpose:** Evidence for SURGERY-PLAN.md Phases P1–P6. All line numbers cite the
NEW base (`mango-lua-rebase` @ c33047e) unless marked "reference".
**Status:** P1–P5 already applied in the worktree (see SURGERY-PLAN §5). This
report is the record of what was found; keep for review + future upstream bumps.

---

## 1. Client struct (mango.c:343-494)

All Lua-touched fields exist unchanged:
`mon` (349), `geom`/`float_geom` (346), `link` (365), `tags`/`oldtags` (390),
`isfloating`/`isfullscreen`/`isminimized`/`isoverlay` (394-395),
`ismaximizescreen` (398), `pid` (450), `nofocus` (456),
`focused_opacity` (461), `unfocused_opacity` (462), `noblur` (464).

- **`Client.id`** = `uint32_t` at mango.c:489; `generate_client_id()` in
  `src/action/client.h:72-73` (`++next_client_id`), assigned in mapnotify at
  mango.c:4798.
- **`rule_target_monitor` absent** (reference had it at mango.c:418 + logic at
  1596/3524/3710). Re-added by porter after `oldmonname` (~line 469), freed in
  destroynotify before `free(c)`.
- `swallowdby` (not `swallowedby`) is the upstream spelling.

## 2. Monitor struct (mango.c:567-613)

Lua-touched fields all present: `wlr_output` (569), `m` (578), `sel` (594),
`pertag` (591), `tagset[2]`/`seltags` (581-582), `visible_clients` (599).

- **`dwl_ipc_outputs` removed** (reference mango.c:533) — do not re-add.
- **Tags are NOT fixed 9**: `config.tag_num` (1..31, parse_config.h:279,
  `tag_num_MAX 31` preset.h:5, `tags[]` 31 entries preset.h:6).
  `TAGMASK` = global `tagmask` (mango.c:144-145, default `(1<<9)-1`), updated by
  `update_global_var()` at parse_config.h:3852. Pertag arrays sized
  `LENGTH(tags)+1` (mango.c:1116-1128).
- Reference had fixed 9 (`static const char *tags[] = {"1".."9"}`, reference
  preset.h:3-5) — all Lua tag-range logic must use `config.tag_num`, not
  `LENGTH(tags)` or hardcoded 9.

## 3. printstatus

- Forward-decl mango.c:779; def **mango.c:5385-5387**:
  `void printstatus(enum ipc_watch_type type) { wl_signal_emit(&mango_print_status, &type); }`
- Enum at **mango.c:233-245**: NONE, MONITOR, CLIENT, TAGS, ALL_MONITORS,
  ALL_TAGS, ALL_CLIENTS, KEYMODE, KB_LAYOUT, LAST_OPEN_SURFACE, FOCUSING_CLIENT
  (bits 0-9); plus `#define IPC_WATCH_ARRANGGE` (union of most) at
  mango.c:171-174.
- Signal init/add at mango.c:6431-6432; listener `print_status_listener`
  (mango.c:1134) → `handle_print_status` (mango.c:6218-6271) fans out to
  `ipc_notify_*` + `mango_ext_workspace_printstatus(m)` per monitor (6269).
  Removed at cleanup via cleanuplisteners:2670.
- **All 28 call sites** (all pass masks — never reintroduce zero-arg form):
  mango.c 2840 (closemon), 3710 (createmon), 4203 (focusclient),
  4621 (keypressmod, KB_LAYOUT), 4950 (mapnotify),
  5128 (motionnotify, MONITOR|ALL_MONITORS), 5724 (run), 5882 (setfloating),
  6696 (tag_client), 6964 (unmapnotify), 7133 (updatetitle), 7153 (urgent),
  7215 (view_in_mon), 7387 (activatex11), 7495 (sethints);
  parse_config.h:4800 (reload_config);
  bind_define.h:741 (setlayout), 755 (setkeymode, KEYMODE),
  1207 (switch_keyboard_layout, KB_LAYOUT), 1252+1263 (switch_layout),
  1613 (toggletag), 1639 (toggleview), 1811 (comboview);
  layout/arrange.h:1252 (arrange); ext-protocol/tablet.h:285 (tablettoolmotion).
- Vestigial `struct mango_print_status_manager *print_status_manager;` at
  mango.c:1023 (dead decl, never defined elsewhere).

## 4. Include order in mango.c (new base)

system headers 4-98 → `common/util.h` 101 → `draw/text-node.h` 102 →
macros/enums (ipc_watch_type 233) → Arg struct 259-270 → Client 343 →
Monitor 567 → forward-decls (printstatus 779, setfullscreen 791, etc. ~681-982)
→ `data/static_keymap.h` 984 → `dispatch/bind_declare.h` 985 →
`layout/layout.h` 986 → globals 988-1113 (`mango_print_status` 1132, listener
1134) → `client/client.h` 1114 → `config/preset.h` 1115 → Pertag 1116-1128 →
`config/parse_config.h` 1130 → `action/client.h` 1192 → `action/monitor.h` 1193
→ `animation/*` 1194-1197 → `dispatch/bind_define.h` 1198 →
`ext-protocol/all.h` 1199 → `fetch/fetch.h` 1200 → **`ipc/ipc.h` 1201** →
`layout/arrange.h` 1202 → dwindle 1203 → horizontal 1204 → overview 1205 →
scroll 1206 → vertical 1207 → `overview/overview.h` 1208.

**Applied by porter:** Lua system headers after line 102; `static lua_State *L;`
+ `lua_ipc_dispatch` forward-decls between 1198 and 1201 (before ipc.h);
`lua_plugin.h` then `ui_client.h` after 1208.

## 5. setup() / cleanup()

- **setup() (6273-6665):** setenv→`parse_config()` (6278) → init_baked_points →
  set_env_without_display → sigaction → `dpy = wl_display_create()` (6304) →
  event_loop (6308) → **`ipc_init(event_loop)` (6310)** →
  backend/scene/renderer/protocols → **`wl_signal_init/add mango_print_status`
  (6431-6432)** → lists → xdg_shell etc → `workspaces_init()` (6645) →
  XWayland → end 6665.
  `lua_plugin_init()` slots at end of setup (~6664) — after ipc_init so env
  exists when init.lua runs. **Applied.**
- **`MANGO_INSTANCE_SIGNATURE`** set in `ipc_init` at ipc.h:1066; socket path
  `$XDG_RUNTIME_DIR/mango-<pid>.sock` (ipc.h:1028).
- **cleanup() (2716-2747):** `allow_frame_scheduling=false` (2717) →
  **`ipc_cleanup()` (2719)** → cleanuplisteners (2720) → xwayland → clients →
  scene. `lua_plugin_shutdown()` goes at 2718, before ipc_cleanup. **Applied.**

## 6. Lifecycle call sites (new base)

| Event | Function / site | Notes |
|-------|-----------------|-------|
| Map | mapnotify mango.c:4792 | id assigned 4798; printstatus 4950; hook after it |
| Unmap | unmapnotify 6816 | iskilling=1 at 6822; printstatus 6964 |
| Destroy | destroynotify 4033 | free(c) at 4056 — handle-free + destroy hook before it, after listener removals |
| Focus | focusclient 4086 | `last_focus_client` local 4088, set 4120; printstatus 4203 — hook after |
| Keybind | keybinding 4358 | sig `keybinding(uint32_t state, bool locked, uint32_t mods, xkb_keysym_t sym, uint32_t keycode)` returns int32_t handled; insert lua_check_keybinding after inhibitor check ~4370 |
| Rules | applyrules 1724 | rule hook before tail (mirrors reference mango.c:1595) |
| Title | updatetitle 7112 | printstatus 7133 only if `c == focustop(c->mon)` |
| Appid | **NO updateappid in new base** | no `set_app_id` listener; app_id flows only via ext_foreign_toplevel at 7129. Re-fire needs new plumbing or is dropped (porter dropped it, title path kept the mapped guard) |
| Tag view | view_in_mon 7155 / printstatus 7215 | `view()` wrapper at 7218 |
| Config reload | parse_config.h:4795 `void reload_config(const Arg *arg)` | calls parse_config/reset_tag/reset_option/printstatus(4800); declared bind_declare.h:46 |
| Fullscreen | fullscreennotify 4250 | calls `setfullscreen(c, client_wants_fullscreen(c), true)` at 4256 — rule_target_monitor setmon block goes before |
| setmon | mango.c:6122 | `(Client *c, Monitor *m, uint32_t newtags, bool focus)` |

## 7. Dispatch layer

- `typedef void (*FuncType)(const Arg *)` at **parse_config.h:461** — reference
  was `int32_t (*)(const Arg *)`, **breaking change** for lua_api_dispatch.
- `parse_func_name(char *func_name, Arg *arg, char *arg_value, …, char *arg_value5)`
  at parse_config.h:1101.
- `Arg` struct mango.c:259-270: `i,i2,f,f2,v,v2,v3,ui,ui2` **plus `Client *tc`**
  (269).
- spawn bind_define.h:1101, spawn_shell 1072, spawn_on_empty 1138 (all
  `void(const Arg *)`). **No spawn_with_pid** — porter re-added it after
  upstream spawn, child body mirroring upstream's spawn (SIG_DFL resets, fd
  closing, whole-string wordexp).
- Upstream spawn no longer mutates `arg->v` (wordexp on whole string).

## 8. src/ipc/ipc.h surgery site

- `handle_command` spans **ipc.h:239-450**.
- Commas→spaces normalization of `cmd` at 244-248 (dispatch branch re-reads raw
  `cmd_raw`).
- `dispatch ` branch **367-430**: `client,<id>` extraction 368-387; tokenizer
  into `tokens[6]` 389-404; `parse_func_name` call 407-411;
  `arg.tc = client_by_id(...)` 413-414; invoke +
  `send_static_json(client_fd, "{\"success\":true}\n")` 416-421;
  arg.v/v2/v3 free 423-429.
- **Insertion point for `tokens[0]=="lua"`: after tokenizing (404), before
  parse_func_name (407).** **Applied** — dispatches to `lua_ipc_dispatch(fd,
  tokens, token_count)`, frees `dispatch_copy`, returns early.
- `send_static_json` helper ipc.h:233-236. `client_by_id` 55-62,
  `monitor_by_name` 46-53. ipc_init 1021-1071, ipc_cleanup 1073-1083.

## 9. Deps (meson.build:30-38)

`wlroots-0.20 >=0.20.0`, `scenefx-0.5 >=0.5.0`, cJSON dep name **`libcjson`**,
wayland-server ≥1.23.1, libinput ≥1.27.1, libpcre2-8, pangocairo. All present
on the host (verified clean build). Lua port present (luajit→lua-5.4 fallback,
`-DLUA_PLUGIN`, `-DMANGODATADIR`, json_mini.c compiled).

## 10. Pre-flight breakage list (reference → new base)

- `lua_api_dispatch` (reference lua_plugin.h:608): `int32_t (*func)(const Arg *)`
  → `FuncType` (`void (*)(const Arg *)`).
- `lua_plugin.h:1634` `setfullscreen(c, val)` → 3-arg `setfullscreen(c, val,
  true)`; decl mango.c:791.
- `lua_plugin.h:587, 656` `printstatus()` → needs mask (`IPC_WATCH_ARRANGGE`).
- `c->rule_target_monitor` (lua_plugin.h:1332-1333) — re-added (§1).
- `m->dwl_ipc_outputs` — gone, do not re-add.
- `LENGTH(tags)` bounds checks (lua_plugin.h:376, 1727) compile (31-entry
  array) but tag range is `config.tag_num`-bounded — semantic fix required.
- No `updateappid` in new base — appid rule re-fire dropped (title path keeps
  the pre-map guard). **Session-restore implication:** xdg apps that only ever
  change app_id (not title) pre-map no longer re-fire on_rule; map-time fire in
  applyrules still runs, which is the load-bearing one. Watch in VM smoke tests.
- Reference ext-protocol/dwl-ipc.h bridge (290-318) deleted upstream;
  greenfield into ipc.h dispatch branch (**applied**).
- `config.gappih`/`gappov` are `uint32_t` in new base (parse_config.h:364/367).
- Verified compatible: `setmon(c, m, tags, false)` (mango.c:6122),
  `arrange(m, false, false)`, `resize(c, geo, 0)`, `view(&arg, true)`,
  `focusclient(c, 1)`, `focustop`, `client_get_title/appid`,
  `client_send_close`, `client_set_opacity`, `Monitor.visible_clients`.
