# Phase 4 Spec — mango-ui Daemon + IPC

**Status:** authoritative spec for Phase 4. Supersedes §9 of `spec.md`.
**Parent spec:** `spec.md` (all other phases unchanged).
**Research:** `iced_layershell` feasibility confirmed GO for all four widget archetypes. Pinning iced 0.14 + iced_layershell 0.17.x.

## 1. Goals

Ship a native-feeling Rust GUI daemon (`mango-ui`) that the Lua plugin layer can invoke for:

- **Modal picker** — dmenu-style list with fuzzy-match, keyboard-exclusive, Esc cancels.
- **Toast** — transient top-right notification, non-interactive.
- **HUD** — pinned indicator that stays up (key-mode label, recording dot), non-interactive.
- **Form** — multi-field input (text/number/bool/choice), keyboard-exclusive, Submit or Cancel.

The daemon is a separate process. Compositor ↔ daemon talk over a unix socket using NDJSON.

Hard requirements:
- Daemon must handle multiple concurrent surfaces (toast stack while a menu is open).
- Each surface targets a specific output by xdg-output name (`DP-1`, `HDMI-A-1`, etc.).
- Daemon dying must not crash the compositor. Compositor reconnects automatically.
- No shared state between sessions; daemon is fully ephemeral.

## 2. Non-Goals

- Notifications protocol (org.freedesktop.Notifications) — out of scope. This is for compositor-triggered UI, not arbitrary app notifications.
- Persistent config for the daemon itself — lua plugins pass everything per-request.
- Theming beyond a small built-in palette — matches wallpaper tone later if desired.

## 3. Split into 4a and 4b

- **Phase 4a:** protocol types, stub daemon that answers only `hello` and `ping`, compositor-side socket client, minimal Lua binding (`mango.ui.ping()`). Proves the transport.
- **Phase 4b:** implements the four widget kinds on top of 4a's transport. Adds the full `mango.ui.*` Lua surface.

Each phase leaves the compositor in a working state.

## 4. Architecture

### 4.1 Process model

```
┌──────────────────┐       unix socket        ┌──────────────────┐
│  mango-lua       │ ◄───── NDJSON ─────────► │  mango-ui        │
│  (compositor)    │    requests/responses    │  (iced daemon)   │
│                  │                          │                  │
│  Lua init.lua    │                          │  iced_layershell │
│    ↓ mango.ui.*  │                          │   ↓              │
│  C socket client │                          │  wlr-layer-shell │
│   (ui_client.h)  │                          │  surfaces        │
└──────────────────┘                          └──────────────────┘
         │                                             │
         └──────── both talk to wayland ───────────────┘
                           ↓
                    mango wayland display
```

Compositor and daemon are independent processes both connected to the same Wayland display. The compositor does NOT spawn the daemon; the user's autostart does (e.g. `mango-ui &`).

### 4.2 Repo layout

```
mango-lua/
├── src/                         # compositor (existing)
│   ├── ui_client.h              # NEW in 4a — socket client, JSON, callbacks
│   └── lua_plugin.h             # 4a adds mango.ui.ping; 4b adds full API
├── ui/                          # NEW — Rust workspace
│   ├── Cargo.toml               # workspace
│   └── mango-ui/
│       ├── Cargo.toml
│       └── src/
│           ├── main.rs          # entry: socket listener + iced daemon runtime
│           ├── ipc/
│           │   ├── mod.rs       # shared types + enum wrapper
│           │   ├── protocol.rs  # Request, Response, Event, Error
│           │   └── codec.rs     # NDJSON framing (tokio::io)
│           ├── app.rs           # iced Application + Subscription bridging
│           └── widgets/
│               ├── mod.rs
│               ├── menu.rs      # 4b
│               ├── toast.rs     # 4b
│               ├── hud.rs       # 4b
│               └── form.rs      # 4b
└── install-lua-session.sh       # 4a adds `cargo build --release` + install
```

Workspace layout (`ui/Cargo.toml`) allows future crates (e.g., `mango-ui-lib`) without restructuring.

## 5. IPC Protocol (authoritative)

### 5.1 Transport

- Unix domain socket at `${XDG_RUNTIME_DIR}/mango-ui.sock`. `XDG_RUNTIME_DIR` always set in a Wayland session; do NOT fall back to `/tmp`.
- Daemon creates the socket on startup. Removes stale socket if present and no other instance is listening (try `connect` first; if connect fails, `unlink` and bind).
- Permissions: `0700` — user-only. XDG_RUNTIME_DIR is already 0700 so this is belt-and-suspenders.

### 5.2 Framing

- **NDJSON** — one JSON object per line, UTF-8, terminated by `\n`. No length prefix.
- Max frame size: **1 MiB**. Either side drops the connection if a line exceeds this.
- Writer MUST NOT embed `\n` in the JSON (serde_json's default). Reader splits on `\n`.

### 5.3 Message types

Three top-level shapes:

**Request (compositor → daemon):**
```json
{"id": 42, "kind": "menu", "params": {...}}
```

**Response (daemon → compositor):** always correlates by `id`.
```json
{"id": 42, "result": {...}}
// OR
{"id": 42, "error": {"code": 1, "message": "cancelled"}}
```

**Event (daemon → compositor, no correlation):**
```json
{"event": "ready", "data": {"version": 1, "pid": 12345}}
```

### 5.4 Rust type definitions (authoritative)

In `ui/mango-ui/src/ipc/protocol.rs`:

```rust
use serde::{Deserialize, Serialize};

#[derive(Debug, Serialize, Deserialize)]
#[serde(untagged)]
pub enum Frame {
    Request(Request),
    Response(Response),
    Event(Event),
}

#[derive(Debug, Serialize, Deserialize)]
pub struct Request {
    pub id: u64,
    pub kind: String,
    #[serde(default)]
    pub params: serde_json::Value,
}

#[derive(Debug, Serialize, Deserialize)]
pub struct Response {
    pub id: u64,
    #[serde(flatten)]
    pub body: ResponseBody,
}

#[derive(Debug, Serialize, Deserialize)]
#[serde(untagged)]
pub enum ResponseBody {
    Ok { result: serde_json::Value },
    Err { error: ErrorInfo },
}

#[derive(Debug, Serialize, Deserialize)]
pub struct ErrorInfo {
    pub code: i32,
    pub message: String,
}

#[derive(Debug, Serialize, Deserialize)]
pub struct Event {
    pub event: String,
    #[serde(default)]
    pub data: serde_json::Value,
}
```

`params` and `result` are kept as `serde_json::Value` and destructured per-kind inside handlers, so adding new kinds does not require touching the protocol types.

### 5.5 Request kinds (authoritative enumeration)

| `kind` | params | result |
|---|---|---|
| `hello` | `{"version": int}` | `{"version": int, "supported": [string]}` |
| `ping` | `{}` | `{"pong": true}` |
| `menu` | `{title?, items: [{id, label, icon?}], filter?, cancellable?: bool, monitor?}` | `{"selected_id": str}` or error `code=1` "cancelled" |
| `toast` | `{text, level?: "info"\|"warn"\|"err", ttl_ms?: int=2000, monitor?, position?: str="top_right"}` | `{"shown": true}` |
| `hud_show` | `{id: str, text, monitor?, position?}` | `{"shown": true}` |
| `hud_hide` | `{id: str}` | `{"hidden": true}` |
| `form` | `{title?, fields: [{name, label, kind, choices?, default?}], submit_label?, monitor?}` | `{"values": {name: val}}` or error `code=1` "cancelled" |

Phase 4a implements `hello` + `ping` only. Any other `kind` returns error `code=-1` "not implemented".

### 5.6 Standard error codes

- `0` — reserved (success uses `result`, not `error`).
- `1` — user cancellation (Esc).
- `2` — invalid params (missing required field, wrong type).
- `3` — resource unavailable (monitor not found, etc.).
- `-1` — not implemented.

### 5.7 Handshake

First frame from compositor to daemon MUST be `{"id":0,"kind":"hello","version":1}`. Daemon responds `{"id":0,"result":{"version":1,"supported":["ping",...]}}`. If the compositor sees a mismatched major version, it logs and closes the connection (don't try to degrade gracefully — mis-versioned UI = disabled UI).

Daemon emits `{"event":"ready","data":{"version":1,"pid":N}}` immediately AFTER the hello-response, to signal "I'm ready for work". This is an event so it doesn't consume an id.

### 5.8 Daemon → compositor events

| `event` | data | meaning |
|---|---|---|
| `ready` | `{version, pid}` | daemon healthy after hello |
| `shutdown` | `{reason?}` | daemon is about to exit; compositor should close socket and retry later |

## 6. Compositor side — `src/ui_client.h`

### 6.1 State machine

State variables (file-static in `ui_client.h`):

```c
static int          ui_socket_fd      = -1;
static uint64_t     ui_next_request_id = 1;  /* id=0 reserved for hello */
static char         ui_recv_buf[1 << 20];    /* 1 MiB max frame */
static size_t       ui_recv_len      = 0;
static struct wl_event_source *ui_fd_source = NULL;

/* Pending request: callback + Lua coroutine to resume. */
typedef struct {
    uint64_t     id;
    int          lua_ref;        /* LUA_NOREF if fire-and-forget */
    int          co_ref;         /* LUA_NOREF if not a coroutine */
    uint64_t     deadline_ms;    /* request-level timeout, 0 = none */
} UiPending;

#define UI_PENDING_MAX 32
static UiPending ui_pending[UI_PENDING_MAX];
```

### 6.2 Lifecycle

1. **Init** (called from `lua_plugin_init`):
   - `ui_client_connect()` — try to connect. On success, send `hello`, register `wl_event_loop_add_fd`. On failure, leave `ui_socket_fd = -1`, schedule a retry via `wl_event_loop_add_timer` with 2s delay.
   - Lua API `mango.ui.is_ready()` returns `ui_socket_fd >= 0 && hello_done`.

2. **Read path**:
   - `wl_event_loop` fires `ui_fd_readable()` on POLLIN.
   - Append to `ui_recv_buf` via `read(fd, buf+len, cap-len)`.
   - Scan for `\n`; for each complete line, parse as JSON with a small parser (use `cJSON` if already linked; otherwise write minimal JSON parsing since all frames are compositor-controlled shapes).
   - Correlate by `id`. Resume coroutine / invoke callback / store for retrieval.
   - On `read == 0` (EOF) or `read < 0` (error other than EAGAIN): close fd, invalidate all pending, schedule reconnect.

3. **Write path**:
   - `ui_client_send_request(kind, params_json_str, lua_ref, co_ref)` — allocates id, formats line, writes to fd. If write returns EAGAIN, append to a small outgoing queue and mark POLLOUT. (For 4a you can skip the outgoing queue — request payloads are tiny. Flag it as TODO.)

4. **Shutdown** (called from `lua_plugin_shutdown`):
   - Close fd, remove event source, invalidate pending, free any outgoing queue.

### 6.3 JSON handling

For Phase 4a, use a minimal hand-rolled writer (`snprintf`-based) and parser that understand only the fixed shapes we need — `hello` response, `ping` response, `ready`/`shutdown` events. No need for a full JSON parser for the stub phase.

For Phase 4b, upgrade to a real JSON library:
- **Preferred:** `cJSON` (already common in C projects, single-header, BSD-style license). Add to meson as an external dep. Install it if not already on the system, or vendor a single-file copy under `src/common/cJSON.h` + `cJSON.c` — the build system already compiles `common/util.c` so adding `common/cJSON.c` to that list is the minimal change.
- **Alt:** `jansson` — heavier, already packaged everywhere. Fine too.

Decision: vendor **cJSON** under `src/common/`. Adds ~2k lines of code but no new runtime deps, BSD-compatible. Document in the commit.

### 6.4 Lua bindings

Register under `mango.ui.*`:

**4a minimum:**
```c
static int lua_api_ui_ping(lua_State *LL);     /* returns true/nil,err_string */
static int lua_api_ui_is_ready(lua_State *LL); /* returns bool */
```

**4b additions:**
```c
static int lua_api_ui_menu(lua_State *LL);        /* blocks on coroutine */
static int lua_api_ui_toast(lua_State *LL);      /* fire-and-forget */
static int lua_api_ui_hud_show(lua_State *LL);   /* fire-and-forget */
static int lua_api_ui_hud_hide(lua_State *LL);   /* fire-and-forget */
static int lua_api_ui_form(lua_State *LL);       /* blocks on coroutine */
static int lua_api_ui_menu_async(lua_State *LL); /* non-coroutine variant */
static int lua_api_ui_form_async(lua_State *LL); /* non-coroutine variant */
```

Register as a sub-table: create a table at `mango.ui`, set functions on it, set `mango.ui` as a field on the `mango` table. Follow Lua 5.4 idioms — use `luaL_newlib(LL, ui_funcs)` + `lua_setfield(LL, -2, "ui")` after the existing `mango` table build-up.

### 6.5 Coroutine blocking pattern

Synchronous `mango.ui.menu { ... }` must block the Lua coroutine (not the compositor thread). Steps:

1. Caller invokes `mango.ui.menu(t)` from within a Lua coroutine (keybind handlers run in one).
2. Send the request, store `(lua_ref=callback, co_ref=current_coroutine)` in pending.
3. Call `lua_yield(LL, 0)` — yields control back to whatever resumed the coroutine.
4. On response arrival, `lua_resume(co_ref, ..., nresults)` with the result table pushed.

If invoked outside a coroutine, return `nil, "mango.ui.menu requires coroutine context; use menu_async"`.

`*_async` variants take `on_select` / `on_cancel` callbacks; the callback is stored in `lua_ref`, `co_ref = LUA_NOREF`, and the C layer invokes the callback when the response lands.

### 6.6 Timeouts

Each pending request carries a deadline. A wl_event_loop timer ticks every second and expires overdue requests with error `code=4` "timeout". Default 30s for interactive kinds (menu/form), 5s for non-interactive (ping/toast/hud_*). Exposed as an optional `timeout_ms` param on all kinds.

## 7. Rust daemon

### 7.1 Cargo.toml dependencies

```toml
[dependencies]
iced = { version = "0.14", features = ["tokio", "advanced"] }
iced_layershell = "0.17"
serde = { version = "1.0", features = ["derive"] }
serde_json = "1.0"
tokio = { version = "1", features = ["rt-multi-thread", "macros", "net", "io-util", "sync", "time"] }
futures-util = "0.3"
thiserror = "2"
anyhow = "1"
nucleo-matcher = "0.3"   # 4b only — fuzzy match for menu
```

### 7.2 Phase 4a structure — stub daemon

`main.rs` flow:
1. Determine socket path: `XDG_RUNTIME_DIR/mango-ui.sock`.
2. If a socket is already there, try to connect. If connect succeeds → another instance is running; print error and exit with non-zero status. If connect fails with ECONNREFUSED → stale socket; `unlink` and proceed.
3. Create tokio runtime. Spawn task: accept loop on unix listener.
4. Per-connection: spawn a task that reads NDJSON lines. For each request:
   - `hello` → respond with version + supported list.
   - `ping` → respond `{"pong":true}`.
   - anything else → error `code=-1`.
5. Emit `{"event":"ready",...}` right after hello response.

No iced, no layer shell, nothing rendered in 4a. Pure socket echo.

### 7.3 Phase 4b structure — widget daemon

Bridge tokio ↔ iced via `iced::Subscription::run`. The subscription stream emits `Message`s into the iced runtime whenever a request arrives. Iced dispatches to the appropriate widget handler, which opens a new layer-shell surface.

Each widget handler:
- Allocates a `window::Id`.
- Emits `NewLayerShellSettings { id, settings: ... }` task. Settings include:
  - `anchor` (for position),
  - `size`,
  - `keyboard_interactivity` (Exclusive for menu/form, None for toast/hud),
  - `exclusive_zone: 0` (overlays don't reserve space),
  - `target_screen: StartMode::TargetScreen(name)` if `monitor` param set, else `StartMode::Active`.
- Stores the request `id` in a `HashMap<window::Id, u64>` so the response can correlate.

On user action (selection, cancel, timer expiry, Esc):
- Send a response back through the tokio side via an mpsc channel.
- Close the window via `Task::done(Message::RemoveWindow(id))`.

### 7.4 Keyboard handling

`KeyboardInteractivity::Exclusive` for menu and form surfaces grabs keyboard while visible. Compositor keybinds won't fire during the modal. The widget handles Esc locally → sends error response with `code=1`.

`KeyboardInteractivity::None` for toast and hud — they're visual-only overlays, compositor keybinds continue working.

### 7.5 Multi-surface coexistence

Daemon allows multiple concurrent surfaces: a persistent HUD plus a toast plus a menu can all be visible. The `NewLayerShellSettings` mechanism creates each as an independent layer surface. iced_layershell's `daemon` builder (not `application`) is required for this. State lives in a `BTreeMap<window::Id, WidgetState>`.

## 8. Install / lifecycle

### 8.1 install-lua-session.sh additions

After building mango:
```bash
if command -v cargo >/dev/null; then
    (cd ui && cargo build --release --bin mango-ui) && \
        install -Dm755 ui/target/release/mango-ui /usr/local/bin/mango-ui
    echo "Installed /usr/local/bin/mango-ui"
else
    echo "cargo not found; skipping mango-ui build"
fi
```

### 8.2 Daemon startup

Do NOT autostart mango-ui from the compositor. User's autostart config (shipped as `assets/autostart.sh.example`) includes:
```bash
# Start the mango-ui daemon if installed.
if command -v mango-ui >/dev/null; then
    mango-ui &
fi
```

Compositor retries socket connection every 2s until success. Daemon crashes / restarts heal automatically.

### 8.3 Reload behavior

On compositor config reload (`lua_fire_config_reload_hook`), the socket client stays connected. `mango.ui.*` calls continue to work. Plugins that registered HUDs in `setup()` re-register them on reload because the fresh Lua state loses its pending registry.

## 9. Testing plan

### 9.1 Phase 4a

- Start daemon: `cd ui && cargo run --bin mango-ui`. Verify socket at `$XDG_RUNTIME_DIR/mango-ui.sock`.
- `socat - UNIX-CONNECT:$XDG_RUNTIME_DIR/mango-ui.sock` and manually send:
  - `{"id":0,"kind":"hello","version":1}` → expect version response.
  - `{"id":1,"kind":"ping"}` → expect `{"id":1,"result":{"pong":true}}`.
  - `{"id":2,"kind":"menu","params":{}}` → expect `{"id":2,"error":{"code":-1,...}}`.
- Kill daemon mid-session. Observe compositor logs show clean close + periodic reconnect attempts.
- Restart daemon. Compositor reconnects within 2s.
- Compositor-side: keybind that calls `mango.ui.ping()` and prints result.

### 9.2 Phase 4b

For each widget kind:
- Menu: from a keybind, select an item; selected_id returns. Press Esc; `cancelled` returns. Pass `monitor = "HDMI-A-2"` and verify it opens on that output.
- Toast: shows top-right, disappears after `ttl_ms`. Multiple toasts in quick succession stack downward.
- HUD: `hud_show { id = "keymode", text = "NORMAL" }` → persists. `hud_show` with same id and different text → updates in place. `hud_hide { id = "keymode" }` → removes.
- Form: all four field kinds render, tab navigation works, Enter submits, Esc cancels.
- Multi-surface: HUD visible, fire toast, open menu → all three visible; menu's exclusive keyboard grab works; HUD and toast are unreactive.

## 10. Open questions

1. **JSON parser choice on C side.** Vendor cJSON (decision above) vs rely on system jansson. Going with cJSON for self-containment.
2. **Font rendering and scaling** — iced defaults should work on HiDPI outputs. Verify at 1.5x scale.
3. **Rust toolchain requirement** — 1.75+ for iced 0.14. Document in README.
4. **Fuzzy-match threshold in menu** — nucleo-matcher default scoring, cutoff at first non-match. Revisit if users complain.
5. **HUD persistence across reload** — currently plugins must re-register. If this is annoying, the daemon could keep HUDs on reconnect (but then state is split across processes, harder to reason about). Defer until we feel the pain.

## 11. Subagent briefs

### 11.1 Phase 4a subagent

Brief should include:
- This spec file in full as context.
- Constraint: do not compile, do not commit.
- Deliverables: §4.2 Rust skeleton (main.rs + ipc/ module) implementing only `hello` and `ping`, `src/ui_client.h` with state machine + `mango.ui.ping` + `mango.ui.is_ready`, `src/common/cJSON.{h,c}` vendored with attribution comment pointing at upstream, `install-lua-session.sh` additions, meson.build additions for `common/cJSON.c`.
- Style notes: no comments explaining WHAT; single-TU rule for C side.
- Report format: ≤250 words, files + line counts, any iced/tokio quirks, concerns for auditor.

### 11.2 Phase 4b subagent

Brief should include (after 4a lands and is audited):
- This spec file + 4a implementation.
- Same compile/commit constraints.
- Deliverables: four widget modules, iced daemon-mode wiring, full `mango.ui.*` Lua API with coroutine blocking, response-code error surface, `assets/autostart.sh.example`.
- Style notes: keep each widget file under 200 lines; no shared mutable globals between widgets (state lives in `BTreeMap<window::Id, _>` on the iced app struct).
- Report format: ≤300 words, same as 4a plus a note on whether any widget hit an unexpected iced_layershell limitation.

## 12. Size estimate

| Component | Lines |
|---|---|
| Rust daemon 4a (stub) | ~250 |
| Rust daemon 4b (widgets) | ~550 |
| ui_client.h (C) | ~350 (incl. minimal JSON for 4a, cJSON callsites for 4b) |
| Vendored cJSON | ~2,000 (untouched) |
| Lua bindings (C in lua_plugin.h) | ~120 |
| install + autostart | ~30 |
| **Total new/changed** | **~3,300** (excluding cJSON = ~1,300) |

## 13. Dependencies added

- C side: vendored cJSON (BSD-style, embedded).
- Rust side: iced, iced_layershell, tokio, serde, serde_json, futures-util, thiserror, anyhow, nucleo-matcher.
- Build side: requires `cargo` + rustc ≥ 1.75 for an install that includes mango-ui. Without cargo, install-lua-session.sh skips the daemon and the compositor still runs (mango.ui.* returns "ui not available").

---
*End of Phase 4 spec. Primary residual risk: iced_layershell 0.18 beta API drift — pinning to 0.17.x mitigates.*
