# Gates: guest verification (libvirt `cachyos`, 192.168.122.50)

The gates headless could never reach. Every one here is **manual**: it needs a
booted guest with a running compositor to nest inside, so it cannot be a CHECK
that `tools/verify-gates.sh` runs on the host. The reproduce command is
recorded against each so the evidence is not the only record of how it was got.

Guest: `wolfe@192.168.122.50`, hostname `cachy-vm`, wlroots **0.20.2** where
the host has 0.20.1. Source at `~/Projects/mango-lua`, built with `meson setup
build && ninja -C build`. `grim` and `wlr-randr` are not packaged there and the
guest has no network, so both binaries were copied from the host into
`~/.local/bin`; both are CachyOS x86_64 and every shared library resolved.

Reproduce, for every gate below:

    ssh wolfe@192.168.122.50
    cd ~/Projects/mango-lua
    export PATH="$HOME/.local/bin:$PATH"
    export MANGO_HARNESS_HOST_DISPLAY=/run/user/1000/wayland-0
    export MANGO_BIN=./build/mango
    ./tools/probe/scale-redraw.sh [--crossmon] [--mutate NAME]

- [x] G1: the tree builds on the guest, against a different wlroots patch
  version than the host's. This was not a given: nothing had ever compiled
  this branch anywhere but one machine.
  EVIDENCE: `ninja -C build` rc=0, 45/45 targets, `build/mango` 1329312 bytes,
    against wlroots 0.20.2 / scenefx-0.5 0.5.0 / luajit 2.1.1787165859. The
    host builds the same commit against wlroots 0.20.1.

- [x] G2: **FR-019, and it is now observed rather than read.** A decoration is
  redrawn when its display scale changes. The whole feature shipped with this
  requirement marked "reviewed, never observed" because the headless backend
  renders at 1.0 and offers no way to change it.
  EVIDENCE: `scale-redraw PASS`. Control first: an output commit that does not
    touch scale repainted nothing, paints held at 1. Then scale 1 -> 2 took
    paints 1 -> 5. The control is what makes the second number mean anything.

- [x] G3: **fractional scale, which the completion report called reasoned and
  never observed.** wlroots 0.20 ignores `WLR_HEADLESS_OUTPUT_SIZE` and the
  headless backend has no fractional mode at all, so this could not be reached
  on the host by any route.
  EVIDENCE: scale 2 -> 1.5 redrew the decoration, paints 5 -> 8, with
    `mmsg get all-monitors` reporting `"scale":1.5`.

- [x] G4: the FR-019 result depends on the scale changing, not on time passing
  or on output commits in general.
  EVIDENCE: `--mutate noscale` asks for the scale the output already has.
    Paints held at 1 and the run failed, as the mutation requires.

- [x] G5: **multi-monitor at mixed DPI**, which needs two outputs and so was
  unreachable on a backend that provides one.
  EVIDENCE: `WLR_WL_OUTPUTS=2` gives WL-1 at x=0 and WL-2 at x=568. wlr-randr
    set them to different scales and `mmsg get all-monitors` reported
    `WL-1 scale:1` beside `WL-2 scale:2`.

- [x] G6: a decoration follows its window to another display and repaints
  there.
  EVIDENCE: `scale-redraw PASS (crossmon)`. The client moved
    `"monitor":"WL-1" -> "monitor":"WL-2"` and paints went 1 -> 4.
  NOTE: this gate deliberately does NOT claim the repaint is caused by the DPI
    difference. An earlier version did, and the `samescale` mutation refuted
    it: moving between two EQUAL-scale displays also repaints, 1 -> 2 in the
    measured run. So a repaint after a cross-DPI move is explained by the move
    alone. Scale is isolated by G2 instead, where the output never changes and
    scale is the only variable. The mutation that now guards this gate is
    `nomove`, which skips the move and correctly fails with "the window did not
    change display; nothing was tested".

- [x] G7: the probe cannot be pointed at the operator's own session. It nests
  a compositor inside a running one, which is the one thing the safety rules
  forbid doing on the workstation.
  EVIDENCE: `MANGO_HARNESS_HOST_DISPLAY` has no fallback to `WAYLAND_DISPLAY`.
    Run on the host with a live session it prints `SKIP ... Run it on the
    guest.` and exits 3 without starting anything.

- [x] G8: the nested backend did not disturb the gates that came before it.
  The harness gained a backend switch, and headless stayed the default.
  EVIDENCE: on the host, `tools/gate-run.sh` still produces a capture with the
    harness unchanged in behaviour; the wayland branch is entered only when
    `MANGO_HARNESS_BACKEND=wayland` is set explicitly.

ABANDON: none
