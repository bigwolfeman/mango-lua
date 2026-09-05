#!/usr/bin/env bash
# Headless verification harness for mango.
#
# Runs a mango build under the wlroots headless backend inside a private HOME
# and a private XDG_RUNTIME_DIR. It never connects to, and cannot disturb, the
# operator's live wayland-0 session:
#
#   - WLR_BACKENDS=headless creates no DRM and no libinput backend, so the
#     compositor cannot take an output or grab an input device.
#   - A private XDG_RUNTIME_DIR puts its wayland socket in its own namespace.
#   - A private HOME stops it reading the operator's config.conf and lua/,
#     which is what makes exec-once lines and plugins unreachable.
#
# The last point is not cosmetic. The operator's config runs
# `systemctl --user import-environment WAYLAND_DISPLAY`, which rewrites the
# live session's systemd and dbus environment to point at this compositor's
# socket. Never run a test build with the real HOME.
#
# Usage:
#   source tools/headless-harness.sh
#   mango_start /path/to/test.conf [WxH]
#   mango_run foot -e sleep 30
#   mango_shot /path/to/out.png
#   mango_stop
#
# Or as a one-shot:
#   tools/headless-harness.sh <binary> <config> <out.png> [client cmd...]

set -uo pipefail

# Deliberately short. A unix socket path is capped at 108 bytes (sun_path), and
# both wl_display_add_socket_auto and the mango IPC socket build their paths
# under XDG_RUNTIME_DIR. A scratchpad-length root overflows both and the
# compositor dies with "startup: display_add_socket_auto".
# Unique per invocation. A shared root is not safe: several gate runs can be
# in flight at once (different worktrees, or a suite beside an ad-hoc run),
# and one wiping the root deletes a live compositor's socket out from under
# another, which shows up as scenario results landing under the wrong name.
MANGO_HARNESS_ROOT="${MANGO_HARNESS_ROOT:-$(mktemp -d /tmp/mgh.XXXXXX)}"
MANGO_BIN="${MANGO_BIN:-./build-deco/mango}"

# Which wlroots backend to drive. `headless` is the default and every gate
# written before the guest existed relies on it: no DRM, no libinput, and so
# no way to reach a real session even by mistake.
#
# `wayland` nests the compositor inside a running one. It exists for the
# things headless structurally cannot show, all of which need an output whose
# scale is not fixed at 1.0, or more than one output:
#   * FR-019, a decoration redrawing when its display scale changes
#   * anything multi-monitor
# It is NOT a substitute for real DRM. It has no libinput devices either, so
# it proves nothing about input handling.
#
# Nesting needs the OUTER compositor's socket while the inner one gets a
# private XDG_RUNTIME_DIR of its own. Those two requirements collide, because
# libwayland resolves WAYLAND_DISPLAY against XDG_RUNTIME_DIR. The way out is
# that libwayland treats a WAYLAND_DISPLAY beginning with `/` as an absolute
# path and skips XDG_RUNTIME_DIR entirely, so MANGO_HARNESS_HOST_DISPLAY is
# resolved to an absolute path before the private runtime dir is imposed.
MANGO_HARNESS_BACKEND="${MANGO_HARNESS_BACKEND:-headless}"
MANGO_HARNESS_OUTPUTS="${MANGO_HARNESS_OUTPUTS:-1}"
MANGO_HARNESS_HOST_DISPLAY="${MANGO_HARNESS_HOST_DISPLAY:-}"
MANGO_HARNESS_PID=""
MANGO_HARNESS_SOCK=""
MANGO_HARNESS_LOG=""

mango_start() {
    local conf="$1"
    local size="${2:-1920x1080}"

    [ -x "$MANGO_BIN" ] || { echo "harness: no binary at $MANGO_BIN" >&2; return 1; }
    [ -r "$conf" ]      || { echo "harness: no config at $conf" >&2; return 1; }

    MANGO_HARNESS_LOG="$MANGO_HARNESS_ROOT/mango.log"
    mkdir -p "$MANGO_HARNESS_ROOT/rt" "$MANGO_HARNESS_ROOT/home/.config/mango"
    chmod 700 "$MANGO_HARNESS_ROOT/rt"

    # Deliberately no lua/ directory: absent init.lua is the isolated default.
    : > "$MANGO_HARNESS_LOG"

    # Record which X sockets already exist so mango_display can spot ours.
    MANGO_HARNESS_X_BEFORE="$(echo /tmp/.X11-unix/X*)"
    export MANGO_HARNESS_X_BEFORE

    if [ "$MANGO_HARNESS_BACKEND" = "wayland" ]; then
        local outer="$MANGO_HARNESS_HOST_DISPLAY"
        [ -n "$outer" ] || outer="${WAYLAND_DISPLAY:-wayland-0}"
        case "$outer" in
            /*) ;;
            *)  outer="${XDG_RUNTIME_DIR:-/run/user/$(id -u)}/$outer" ;;
        esac
        [ -S "$outer" ] || {
            echo "harness: no outer compositor socket at $outer" >&2; return 1; }

        env -u DISPLAY \
            WAYLAND_DISPLAY="$outer" \
            HOME="$MANGO_HARNESS_ROOT/home" \
            XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
            XDG_CONFIG_HOME="$MANGO_HARNESS_ROOT/home/.config" \
            WLR_BACKENDS=wayland \
            WLR_WL_OUTPUTS="$MANGO_HARNESS_OUTPUTS" \
            "$MANGO_BIN" -c "$conf" >>"$MANGO_HARNESS_LOG" 2>&1 &
    else
        env -u WAYLAND_DISPLAY -u DISPLAY \
            HOME="$MANGO_HARNESS_ROOT/home" \
            XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
            XDG_CONFIG_HOME="$MANGO_HARNESS_ROOT/home/.config" \
            WLR_BACKENDS=headless \
            WLR_HEADLESS_OUTPUTS="$MANGO_HARNESS_OUTPUTS" \
            WLR_HEADLESS_OUTPUT_SIZE="$size" \
            "$MANGO_BIN" -c "$conf" >>"$MANGO_HARNESS_LOG" 2>&1 &
    fi
    MANGO_HARNESS_PID=$!

    # Wait for the socket rather than sleeping a guessed interval.
    local i
    for i in $(seq 1 100); do
        MANGO_HARNESS_SOCK=$(basename "$(ls "$MANGO_HARNESS_ROOT/rt"/wayland-* 2>/dev/null \
                              | grep -v '\.lock$' | head -1)" 2>/dev/null)
        [ -n "$MANGO_HARNESS_SOCK" ] && break
        kill -0 "$MANGO_HARNESS_PID" 2>/dev/null || {
            echo "harness: compositor exited during startup" >&2
            tail -20 "$MANGO_HARNESS_LOG" >&2
            return 1
        }
        sleep 0.1
    done
    [ -n "$MANGO_HARNESS_SOCK" ] || { echo "harness: no wayland socket appeared" >&2; return 1; }

    export MANGO_HARNESS_ROOT MANGO_HARNESS_PID MANGO_HARNESS_SOCK MANGO_HARNESS_LOG
    echo "harness: up on $MANGO_HARNESS_SOCK (pid $MANGO_HARNESS_PID, $size)"
}

# Run a client against the harness compositor, backgrounded.
mango_run() {
    env -u DISPLAY \
        HOME="$MANGO_HARNESS_ROOT/home" \
        XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
        WAYLAND_DISPLAY="$MANGO_HARNESS_SOCK" \
        "$@" >>"$MANGO_HARNESS_ROOT/client.log" 2>&1 &
    echo $!
}

# Talk to the harness compositor over its IPC socket.
mango_msg() {
    # The compositor exports MANGO_INSTANCE_SIGNATURE with setenv, which a
    # child of this shell cannot see. Rebuild the path the same way
    # src/ipc/ipc.h:1042 does: $XDG_RUNTIME_DIR/mango-<pid>.sock
    local sig="$MANGO_HARNESS_ROOT/rt/mango-$MANGO_HARNESS_PID.sock"
    [ -S "$sig" ] || { echo "harness: no IPC socket at $sig" >&2; return 1; }
    env HOME="$MANGO_HARNESS_ROOT/home" \
        XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
        WAYLAND_DISPLAY="$MANGO_HARNESS_SOCK" \
        MANGO_INSTANCE_SIGNATURE="$sig" \
        "$(dirname "$MANGO_BIN")/mmsg" "$@"
}

# The X display this instance's Xwayland listens on. The compositor sets
# DISPLAY with setenv (src/mango.c:6745), so it is invisible from outside;
# identify the socket that appeared since startup instead.
mango_display() {
    local s
    for s in /tmp/.X11-unix/X*; do
        [ -S "$s" ] || continue
        case " $MANGO_HARNESS_X_BEFORE " in
            *" $s "*) continue ;;
        esac
        echo ":${s##*/X}"
        return 0
    done
    return 1
}

mango_shot() {
    local out="$1"
    mkdir -p "$(dirname "$out")"
    env HOME="$MANGO_HARNESS_ROOT/home" \
        XDG_RUNTIME_DIR="$MANGO_HARNESS_ROOT/rt" \
        WAYLAND_DISPLAY="$MANGO_HARNESS_SOCK" \
        grim "$out"
}

mango_stop() {
    [ -n "$MANGO_HARNESS_PID" ] && kill "$MANGO_HARNESS_PID" 2>/dev/null
    wait "$MANGO_HARNESS_PID" 2>/dev/null
    MANGO_HARNESS_PID=""
}

# One-shot form.
if [ "${BASH_SOURCE[0]}" = "$0" ]; then
    bin="$1"; conf="$2"; out="$3"; shift 3
    MANGO_BIN="$bin"
    mango_start "$conf" || exit 1
    if [ $# -gt 0 ]; then
        mango_run "$@" >/dev/null
        sleep 2
    fi
    mango_shot "$out"
    rc=$?
    mango_stop
    exit $rc
fi
