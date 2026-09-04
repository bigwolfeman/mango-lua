# Workspace bar order 9→1 → 1→9

**Date:** 2026-08-16
**Stack:** mango-lua (June 10 daily driver at `~/.local/bin`) + noctalia v5 native (not Quickshell)

## Symptom

Bar pills rendered **9 8 7 6 5 4 3 2 1**. Wanted **1 2 3 4 5 6 7 8 9**.

This was correct on noctalia v4 (Quickshell) because that shell used the mango/dwl tag list. v5 falls back to `ext-workspace` on this session.

## Cause

1. Running compositor is `~/.local/bin/mango-lua` (PATH wins over `/usr/local/bin/mango-lua`).
2. That binary does **not** export `MANGO_INSTANCE_SIGNATURE`, so noctalia logs:
   `Mango detected but MANGO_INSTANCE_SIGNATURE socket IPC is missing or unusable`
   `workspace backend=ext-workspace`
3. mango-lua never called `wlr_ext_workspace_handle_v1_set_coordinates`.
4. noctalia `ExtWorkspaceBackend::{all,forOutput}` sorted by coordinates. Empty coords → protocol announce order → 9…1.

There is still no Settings toggle for reverse order.

## Fix

### mango-lua (durable, needs re-login)

`src/ext-protocol/ext-workspace.h`: publish tag index as a single uint32 coordinate.

Applied on:
- `plan/upstream-rebase-ipc` (daily-driver tree; built → `~/.local/bin/mango-lua`)
- `rebase/lua-on-0.15.6` (so the rebase keeps it)

### noctalia (live this session)

Local rebuild of `ext_workspace_backend.cpp`: if coordinates are empty/equal, sort by numeric name.

- Binary: `~/.local/lib/noctalia/noctalia`
- Wrapper: `~/.local/bin/noctalia` sets `NOCTALIA_ASSETS_DIR=/usr/share/noctalia/assets`
- Patch: `~/.config/noctalia/patches/ext-workspace-numeric-name-sort.patch`
- `yay -S noctalia-git` overwrites `/usr/bin/noctalia` only. The local wrapper still wins on PATH.

## Verified

grim of DP-2, DP-1, HDMI-A-1 after noctalia restart: pills are **1 2 3 4 5 6 7 8 9**. Active highlight still matches the focused tag.

## Not verified

- mango-lua coordinate emission after a compositor re-login
- behavior after a stock noctalia AUR upgrade (wrapper still present)
- workspace click mapping beyond “names are still 1–9”

## Do not

- Delete `~/.local/bin/mango-lua` just to unshadow `/usr/local/bin` unless you want the Aug 11 rebase binary next login.
- Expect Super+o Workspaces settings to grow a reverse toggle.
