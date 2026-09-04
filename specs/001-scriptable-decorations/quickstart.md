# Quickstart: building, running, and proving this feature

**Feature**: `001-scriptable-decorations` | **Date**: 2026-09-04

There is no automated test suite in this repository. No `test/` directory, no meson
`test()` targets. So "verified" can only mean "observed in the guest", and this file
exists to make that a repeatable procedure rather than a claim.

---

## The one rule that matters

**The compositor under development is the developer's daily driver.** `mango-lua`
(PID varies) is the running session, launched by sddm from `/usr/local/bin/mango-lua`.

Therefore:

- **Never run `install-lua-session.sh`.** It is deliberately non-executable in the
  working tree. Clearing that bit back, or invoking it as `bash install-lua-session.sh`,
  overwrites the binary running the desktop.
- **Never write to `/usr/local/bin` or `/usr/share/wayland-sessions`.**
- **Never launch a build against the host's `wayland-0`.**

Building inside the repository is safe and touches nothing installed.

Escape hatches if the session ever does break: sddm offers `mango.desktop`
(upstream, untouched at `/usr/bin/mango`), `mango-lua-legacy.desktop`, Hyprland, and
Plasma.

---

## Build on the host

```bash
cd ~/Projects/OS-Projects/mango-lua
meson setup build-deco
ninja -C build-deco
```

Use a fresh build directory. The existing `build/` was configured against wlroots
0.19 from the archive branch and will not reconfigure cleanly against 0.20.

Formatting before any commit:

```bash
./format.sh          # clang-format, in place, per .clang-format
```

Config validation without running the compositor, useful for the parser work:

```bash
./build-deco/mango -c /path/to/test.conf -p; echo "exit=$?"
```

Note the known hole: this reports success when parsing failed if a keybind conflict
is also present. Until that is fixed separately, read the stderr output rather than
trusting the exit status alone.

---

## Run in the guest

The guest is libvirt domain `cachyos`: 8 GB, 4 vCPU, `virtio-vga-gl` with
`egl-headless`, so guest OpenGL is real and the scenefx shaders actually execute.

The operator starts the VM. Do not `virsh start` it without being asked.

```bash
# after the operator boots it, from the host
ssh <guest>                     # add an ssh alias once its address is known
cd ~/mango-lua && git pull && meson setup build && ninja -C build
```

Run the compositor from a guest TTY, not nested inside the guest's own session:

```bash
./build/mango 2>&1 | tee /tmp/mango.log
```

---

## Evidence protocol

A phase is not complete because the diff looks right. Each one produces a **named
artifact**: a screenshot, a log excerpt, or a recorded command and its exit status.

Screenshots use `grim`, which is present on the host and should be installed in the
guest:

```bash
grim ~/shots/$(date +%s)-deco-p1.png
```

State what was **not** checked, every time. Two things cannot be checked at all
with the available hardware, and must be reported as untested rather than implied:

- **Fractional output scale.** All three of the operator's displays run at scale
  1.0. Every scale-related requirement is reasoned, not observed.
- **Xwayland-specific border paths.** 26 of the 182 `bw` sites live inside
  `#ifdef XWAYLAND`. A Wayland-only test exercises none of them; an X11 client must
  be opened deliberately.

---

## Phase gates

Each gate is a thing you can see or a command that exits zero. Not a code reading.

### Gate 0 — baseline, before any change

Capture reference screenshots with the current build: a tiled window with
`borderpx=3` and `border_radius=4`, focused and unfocused, plus a rounded corner at
2x zoom. Every later border gate is a diff against these. Without this, "identical
output" (SC-003) is unfalsifiable.

### Gate 1 — the `bw` split is behaviour-neutral

Build with `struct client_bw` in place and all four values equal.

**Pass**: screenshots are pixel-identical to Gate 0. Open, close, move, resize,
switch tags, enter and leave overview, enter and leave fullscreen, drag a floating
window, and open one X11 client. Nothing shifts by a pixel.

This is the most important gate in the feature. 173 of the 182 sites are mechanical,
and a mechanical error is invisible in review and obvious in a diff.

### Gate 2 — asymmetric borders render

`borderpx=8 2 2 2` with `border_radius=6`.

**Pass**: the top border measures 8 px and the other three 2 px in a screenshot;
the bottom two corners are rounded and the top two are square mitres, per D-02.

### Gate 3 — per-state widths do not reflow

`borderpx=0`, `focusborderpx=3`.

**Pass**: focus moves between two tiled windows; the border appears and disappears;
**neither window's content origin moves by a single pixel** between the two
screenshots. This is FR-004 and SC-002, and it is the requirement most likely to
fail quietly.

### Gate 4 — hook multiplexing

Two scripts registering the same event.

**Pass**: both handlers observe every fire. `mango.off` on the first stops only the
first. A deliberately broken handler logs and does not prevent the other from
running. Shipped `session.lua` and `rules.lua` both work simultaneously, which they
do not today.

### Gate 5 — the canvas draws

A script attaching a solid-colour decoration to every window on one tag.

**Pass**: it appears at the right anchor, tracks the window through move, resize,
open and close animations, and vanishes with the window leaving no artifact.

### Gate 6 — errors are contained

A decoration whose paint function raises.

**Pass**: a traceback in the log, **the previously drawn pixels still on screen**
(not a cleared decoration, per D-18), the compositor still running, other
decorations unaffected, and the message rate-limited rather than repeating at frame
rate.

### Gate 7 — the shape library

A script drawing all 23 shapes across a grid.

**Pass**: a single screenshot in which every shape matches its name. This doubles as
the regression artifact for the vendored port.

### Gate 8 — motion and budget

Decorations on every visible window, with settle delay configured.

**Pass**: `deco_settle_delay` is visibly honoured. Dragging a window from full-screen
size to minimum repaints its decoration **at most 5 times**, counted from an
instrumented log line, against the hundreds of frames the drag spans. No dropped
frames at 144 Hz.

Gate 8 also covers the case from D-09 that is easy to miss: **drag a window as
`grabc`, and set `animations=false`, and verify the settle still fires.** Three code
paths end motion without reaching the completion block, and a settle feature hooked
only to that block silently does nothing in exactly the situations a user notices.

---

## First thing to check in the guest

Before any of the gates, confirm the one derivation the delay design hangs on
(D-08): that `find_animation_curve_at()` returns a small positive value rather than
zero for negative input. It was traced by hand through the binary search, not
executed. A five-line harness settles it, and getting it wrong produces a visible
jump at the start of every delayed transition.

---

## Debugging aids

```bash
# talk to a running compositor
mmsg get all-clients
mmsg dispatch lua,<global_fn_name>[,arg,...]

# address sanitizer build
meson setup build-asan -Dasan=true && ninja -C build-asan
```

The ASan build is worth using for the canvas work specifically. Three of the
defects this feature touches are lifetime bugs: the buffer/surface ownership window
in `text-node.c`, the paint-context epoch, and the decoration teardown ordering in
`destroynotify`.
