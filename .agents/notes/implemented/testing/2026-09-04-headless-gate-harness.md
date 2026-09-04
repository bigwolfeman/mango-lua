# Agent Note: Headless gate harness replaces guest-VM screenshot review

Status: implemented

## Problem

`specs/001-scriptable-decorations/quickstart.md` defines nine phase gates and
states that "verified" can only mean "observed in the guest", because this
repository has no test suite. That protocol has three costs:

1. It needs the operator to boot a libvirt guest by hand before any gate runs.
2. Its evidence is a screenshot a human eyeballs, so SC-003's "pixel-identical
   output" is a judgment call rather than a measurement.
3. Xwayland border paths (26 of the 182 `bw` sites) need a deliberate X11
   client that a casual pass forgets to open.

The obvious alternative, running a build on the host, is forbidden: the
compositor under development is the operator's daily driver.

## Decision

Run the build under the wlroots headless backend on the host, in a private
`HOME` and a private `XDG_RUNTIME_DIR`, and capture frames through the
compositor's own `wlr_screencopy` (`src/mango.c:6504`) with `grim`.

Three properties make this safe rather than merely convenient:

- `WLR_BACKENDS=headless` builds neither a DRM nor a libinput backend, so the
  process cannot take an output or grab an input device.
- A private `XDG_RUNTIME_DIR` puts the Wayland socket in its own namespace, so
  the instance's own `wayland-0` is a different socket from the session's.
- A private `HOME` is what stops it reading the operator's `config.conf`.

The third is not cosmetic and was learned the hard way. The operator's config
runs `exec-once=systemctl --user import-environment WAYLAND_DISPLAY`, so a test
instance started with the real `HOME` rewrites the live session's systemd and
dbus environment to point at the test compositor's socket. That happened once
during this work and needed manual repair.

`tools/`:

| File | Role |
|---|---|
| `headless-harness.sh` | start, stop, capture, run a client, talk over IPC |
| `gate-run.sh` | one scenario: N clients, dispatches, capture, geometry dump |
| `gate-suite.sh` | the scenario matrix, emitting a manifest |
| `measure-border.py` | per-edge drawn widths, content origin, corner shape |
| `client-geom.py` | `mmsg get all-clients` as one stable line per window |

## Consequences

Captures are byte-reproducible across compositor launches. Three independent
runs of the same scenario produce one sha256 and zero differing pixels, so
SC-003 is a `sha256sum` comparison and Gate 1 is falsifiable by command.

Every gate reports two independent readings. Pixels come from the capture;
geometry comes from `mmsg get all-clients`, which gives exact `x,y,w,h` per
window. A reflow that a colour change could disguise still moves the geometry.

The full seven-scenario matrix runs in about 30 seconds, so gates are cheap
enough to run on every build rather than once at the end of a phase.

Two limits stand. Output is fixed at 1280x720; `WLR_HEADLESS_OUTPUT_SIZE` is
not honoured by wlroots 0.20, so a resolution-dependent bug would be missed.
And the headless backend renders at scale 1.0, so every fractional-scale
requirement remains reasoned rather than observed, exactly as the quickstart
already warned.

`measure-border.py` takes the bounding box of one border colour, so a scenario
with two windows in the same state measures their union rather than either
window. Two-window scenarios put one window in each state and are the reliable
shape; the three-client scenario is kept for its geometry line only.

## Alternatives considered

**Boot the guest for every gate.** Rejected as the default, not on principle.
It needs the operator in the loop for work that should be a command, and it
gives screenshots rather than numbers. It remains the right check for anything
touching real DRM, real input, or a second monitor, none of which the headless
backend exercises.

**Run nested against the host's `wayland-0`.** Rejected. It is the cheapest
path to a visible window and it is explicitly forbidden by the safety rule in
`CLAUDE.md`, for a good reason: a nested compositor still shares the session
bus and the operator's `HOME`.

**Compare screenshots by hand against the Gate 0 set.** Rejected once the
captures proved byte-reproducible. A human comparing two 1280x720 images cannot
see a one-pixel shift that `sha256sum` reports for free.

**A unit-test harness around the border geometry functions.** Rejected. The
`bw` sites live inside `mango.c`'s inlined header set and reach its statics, so
extracting them for a unit test would mean restructuring the code under test.
The one place this does work is a pure leaf function, and it is used there: see
`tools/probe/` and [[2026-09-04-curve-probe-negative-t]].
