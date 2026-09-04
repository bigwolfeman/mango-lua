# Remaining work: 001-scriptable-decorations

Written 2026-09-04 as a handover. State at the time: branch
`001-scriptable-decorations`, 39 commits ahead of `main`, 0 behind, nothing
uncommitted, `ninja -C build` ok, 13 of 13 gate ledgers and 115 of 115 gates
met, no ABANDON.

Read `specs/001-scriptable-decorations/traceability.md` first. It maps every
requirement to the gate that verifies it and marks each one **observed** (a
gate ran code and asserted) or **read** (nobody ran it).

## Safety, unchanged and non-negotiable

The running desktop is `mango-lua` from `/usr/local/bin/mango-lua`, dated
Aug 11 and untouched by this work. **The feature is built but not deployed.**

- Never run `install-lua-session.sh`, by any means, including `bash`. It is
  mode 644 on purpose. Running it overwrites the binary serving the session.
- Never write to `/usr/local/bin` or `/usr/share/wayland-sessions`.
- Never launch a build against the host's `wayland-0`.
- Never run a build with the real `HOME`. It executes the operator's
  `exec-once` lines, one of which rewrites the live session's systemd and dbus
  environment. This already happened once in this project and the damage is in
  the "Waiting on the operator" section below.
- Guest testing needs the operator to boot the libvirt guest `cachyos`. Do not
  `virsh start` unasked.

## Cannot be closed on this machine

Three specification items. All need the guest or a person.

1. **SC-006, sustained frame rate with a decoration on every window.** Nothing
   measures it. The headless backend has no refresh cycle to drop frames
   against, so this cannot be faked on the host.
2. **FR-019, redraw when display scale changes.** Implemented at
   `src/draw/canvas.c:151`, where `scale != canvas->scale` forces
   re-rasterisation. Read, never run. Headless renders at 1.0 only and wlroots
   0.20 ignores `WLR_HEADLESS_OUTPUT_SIZE`.
3. **SC-011, whether a newcomer can configure a border from the docs alone.**
   Never trialled with a person.

Also unexercised, and the reason `tasks.md` annotates every "in the guest"
task: real DRM, real input devices, multi-monitor. T006, T024 and T096 say
"in the guest" and were run headless. The header explains the substitution.

## Waiting on the operator

- **Stale systemd user environment.** `DISPLAY=:1` is set and `:1` is dead;
  only `:0` answers. Anything started by a systemd user unit or dbus
  activation that reads `DISPLAY` will fail to reach X. `WAYLAND_DISPLAY` has
  already recovered to `wayland-0`. The repair, which I cannot run:

      systemctl --user set-environment DISPLAY=:0
      dbus-update-activation-environment --systemd DISPLAY=:0

- **5.3 GB of agent worktrees** under `.claude/worktrees/`. All six are clean
  and fully contained in HEAD, so nothing would be lost, but four are locked
  and deleting them is the operator's call.

- **The branch is not merged.** 39 commits ahead of `main`. Nobody has asked
  for a merge or a PR.

## Decisions open

**Seven defects are filed and unfixed** in `.agents/notes/proposed/bug-fix/`.
They were left alone deliberately: each perturbs the pixel diff that makes
SC-003's "no visible change for existing configs" a real gate. That reasoning
expires the moment the feature merges, and then they should be fixed.

Ranked by what they cost:

1. `group-bar-height-zero-segv` - SIGSEGV on the first window map, reachable
   from a value the parser explicitly accepts. The parser clamps the key to
   `[0,500]`, so zero is legal input. Reproduced at exit 139 on a clean tree.
2. `config-validation-silent-success` - `mango -p` exits 0 for a malformed
   config when a duplicate keybind is also present. `nix/hm-modules.nix:235`
   runs exactly that command as the module's only validation, so a broken
   config can pass a Nix build. This is also what keeps FR-006 only half met.
3. The other five: `blur-dead-store`, `clip-over-extension-eats-border`,
   `shadow-offset-bias`, `smartgaps-ignored-in-center-placement`,
   `window-snap-border-width`.

**T004 and T005 stay unchecked** in `tasks.md`, annotated SUPERSEDED in place.
They asked for an ssh alias and a `grim` install in a guest that was never
booted; `tools/headless-harness.sh` replaced both. Leave them unchecked. A
tick would claim work nobody did.

## How to verify anything here

    tools/gate-all.sh            # eleven suites, 16 busy threads
    tools/verify-gates.sh        # resets every CHECK-bearing gate and re-runs it

`verify-gates.sh` takes roughly 20 minutes, mostly because
`tools/probe/edge-mapping.sh` and `tools/probe/doc-example.sh` each build the
tree. It ends with `VERIFY-GATES: every ledger fully met`.

Two traps worth remembering, both of which produced a false green during this
work:

- **Most probes take `--mutate NAME`.** Use it, then check the mutation
  actually landed on the line you meant. A mutation that edits the wrong line
  makes a weak suite look strong. This happened twice.
- **A stale artifact outlives a broken build.** `tools/probe/curve-probe`
  kept printing the right answer after it stopped compiling. Its build script
  now deletes the binary first. Assume any other cached artifact can do the
  same.
