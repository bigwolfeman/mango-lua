# Session Restore Window Placement — Root Cause & Fix (2026-06-10)

## Symptom history
1. Windows spread across wrong workspaces/monitors (v1: `on_client_map` post-hoc moves)
2. "All on workspace 1 monitor 1" (v2: `on_rule` placement — looked broken)
3. "All on first workspace of selected monitor" (v3 — restored a poisoned session file)

## Two compounding root causes

### A. Pre-map rule fires (the placement bug)
kitty (and other apps) set their title/app_id **before mapping**. The
`updatetitle`/`updateappid` handlers in `mango.c` fired `lua_fire_rule_hook(c)`
with no mapped guard. Kill chain:

1. Pre-map fire → restore matcher matches by PID, **consumes its entry**,
   returns overrides → C applies them to the unmapped client
2. `commitnotify` (initial_commit) deliberately resets `c->mon = NULL`
   ("reapply rules in mapnotify")
3. Map-time `applyrules` fires `on_rule` again → matcher sees handle already
   matched → returns nil
4. `if (c->rule_target_monitor && c->mon)` — c->mon is NULL → falls through
5. `setmon(c, selmon, 0)` → `client_reset_mon_tags` → window lands on
   **selmon's currently-viewed tag**

This is why kitty piled up while firefox/cursor (xwayland / late app_id)
placed fine.

**Fix 1 (Lua, hot-loaded):** `on_restore_rule` skips fires where
`client.stack_index < 0` — a pre-map client isn't in the `clients` wl_list
yet (mapnotify inserts it), so stack_index is the reliable discriminator.

**Fix 2 (C, needs reinstall+relogin):** mapped guard around the
`lua_fire_rule_hook` calls in `updatetitle`/`updateappid` (mango.c) —
matching the guard `applyrules` itself already had.

### B. Session file poisoning (the data bug)
The 5-minute autosave saved the *aftermath* of broken restores, overwriting
good session files. Every later restore faithfully reproduced the pile.
Confirmed: the Jun 9 restore log showed 16 kitties matched to entries all
reading "HDMI-A-1 tag 1" — the *file* contained the pile.

**Fixes:**
- Autosave **disarmed** until first F2 save, completed F3 restore, or 30 min
  uptime (prevents post-login clobber)
- Rotating backups `session-bak-<ts>.json` (max 1/30min, keep 8) before
  every overwrite
- Degenerate-save warning when >50% of windows sit on one tag

## Verification infrastructure (NEW — closes the intent/outcome gap)
- `on_restore_map` now **verifies outcome**: compares actual `c.monitor` +
  `c.tags` against the matched entry; logs `verified [...]` or
  `MISMATCH [...]` and force-corrects mismatches
- `restore_selftest` global: drives one kitty through the EXACT restore path
  (spawn_pid → on_rule → verify). Run from a shell inside the session:
  ```
  build/mmsg -s -d lua,restore_selftest,DP-1,7
  ```
  then grep `~/.local/share/sddm/wayland-session.log` for verified/MISMATCH.

## Live test results (old binary + Lua guard)
- Without guard: `MISMATCH ... got tags=32` / `tags=256` (= selmon's viewed tag)
- With guard: `verified [kitty] on DP-2 tag 5` and `verified [kitty] on DP-1 tag 7`

## Gotchas discovered
- `/usr/bin/mmsg` is upstream mangowm 0.14.2 — needs `MANGO_INSTANCE_SIGNATURE`,
  incompatible with this fork. **Use `build/mmsg`.**
- `reload_config` dispatch is flaky-looking: always confirm with
  `grep "loaded /home" wayland-session.log` after reloading.
- Compositor stderr → `~/.local/share/sddm/wayland-session.log` (SDDM session).

## Remaining steps
- [ ] `sudo ./install-lua-session.sh` to install the rebuilt binary (C fix)
- [ ] Relogin, then full restore test with a real multi-window session
- [ ] 3 leftover selftest kitty windows to close (DP-1 tag 7 ×2-3, DP-2 tag 5)
