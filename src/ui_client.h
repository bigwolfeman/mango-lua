/*
 * ui_client.h — compositor-side socket client for mango-ui.
 *
 * Included from mango.c AFTER lua_plugin.h because Lua coroutine/callback
 * plumbing needs the Lua state `L` and the `mango.ui.*` bindings need to
 * hook into the `mango` table registered in lua_plugin_init().
 *
 * Single-TU pattern: static file scope for all state. Safe because mango.c
 * is the only compilation unit including this file.
 *
 * 4a scope: hello + ping, auto-reconnect.
 * 4b scope: menu / toast / hud_show / hud_hide / form widget bindings, plus
 *           async-callback variants and a 1s-tick timeout sweeper.
 */
#pragma once

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <wayland-server-core.h>

#include "common/json_mini.h"

#define UI_CLIENT_PROTOCOL_VERSION 1u
#define UI_RECV_BUF_SIZE           (1 << 20)
#define UI_PENDING_MAX             32
#define UI_RECONNECT_INTERVAL_MS   2000
#define UI_TIMEOUT_TICK_MS         1000
#define UI_DEFAULT_INTERACTIVE_MS  30000 /* menu, form */
#define UI_DEFAULT_PASSIVE_MS      5000  /* toast, hud, ping */
#define UI_REQ_BUF_SIZE            (64 * 1024)

/* Pending entry classifications. Determines what we do on response. */
typedef enum {
    UI_MODE_BLOCKING,     /* resume coroutine with result or nil,err */
    UI_MODE_ASYNC_CB,     /* call lua_ref as table {on_select, on_cancel} */
    UI_MODE_FIRE_FORGET,  /* drop response silently */
} UiMode;

typedef struct {
    uint64_t id;
    int      lua_ref;     /* registry ref to callback table or LUA_NOREF */
    int      co_ref;      /* registry ref to thread object or LUA_NOREF */
    uint64_t deadline_ms; /* absolute monotonic wall time, 0 = never */
    UiMode   mode;
    /* Kind string kept as a small copy for diagnostics / timeout messages. */
    char     kind[24];
} UiPending;

static int                    ui_socket_fd         = -1;
static uint64_t               ui_next_request_id   = 1;
static int                    ui_hello_done        = 0;
static int                    ui_version_mismatch  = 0;
static char                   ui_recv_buf[UI_RECV_BUF_SIZE];
static size_t                 ui_recv_len          = 0;
static struct wl_event_source *ui_fd_source        = NULL;
static struct wl_event_source *ui_reconnect_source = NULL;
static struct wl_event_source *ui_timeout_source   = NULL;
static UiPending              ui_pending[UI_PENDING_MAX];

static int  ui_fd_readable(int fd, uint32_t mask, void *data);
static int  ui_client_reconnect_timer_cb(void *data);
static int  ui_client_timeout_timer_cb(void *data);
static void ui_client_disconnect(void);
static void ui_client_schedule_reconnect(void);

/* ----------------------------------------------------------------------
 * Pending-table helpers.
 * ---------------------------------------------------------------------- */

static uint64_t ui_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ull + (uint64_t)ts.tv_nsec / 1000000ull;
}

static void ui_pending_reset(void) {
    for (int i = 0; i < UI_PENDING_MAX; i++) {
        ui_pending[i].id          = 0;
        ui_pending[i].lua_ref     = LUA_NOREF;
        ui_pending[i].co_ref      = LUA_NOREF;
        ui_pending[i].deadline_ms = 0;
        ui_pending[i].mode        = UI_MODE_BLOCKING;
        ui_pending[i].kind[0]     = '\0';
    }
}

static UiPending *ui_pending_find(uint64_t id, int *out_slot) {
    for (int i = 0; i < UI_PENDING_MAX; i++) {
        if (ui_pending[i].id == id && id != 0) {
            if (out_slot) *out_slot = i;
            return &ui_pending[i];
        }
    }
    return NULL;
}

static void ui_pending_release_slot(int slot) {
    if (slot < 0 || slot >= UI_PENDING_MAX) return;
    if (L) {
        if (ui_pending[slot].lua_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, ui_pending[slot].lua_ref);
        if (ui_pending[slot].co_ref != LUA_NOREF)
            luaL_unref(L, LUA_REGISTRYINDEX, ui_pending[slot].co_ref);
    }
    ui_pending[slot].id          = 0;
    ui_pending[slot].lua_ref     = LUA_NOREF;
    ui_pending[slot].co_ref      = LUA_NOREF;
    ui_pending[slot].deadline_ms = 0;
    ui_pending[slot].mode        = UI_MODE_BLOCKING;
    ui_pending[slot].kind[0]     = '\0';
}

/* Portable lua_resume across 5.1/5.2+/5.4 — see spec §G. */
static int ui_resume(lua_State *co, int nargs) {
    int nres = 0;
    (void)nres;
#if LUA_VERSION_NUM >= 504
    return lua_resume(co, L, nargs, &nres);
#elif LUA_VERSION_NUM >= 502
    return lua_resume(co, L, nargs);
#else
    return lua_resume(co, nargs);
#endif
}

static void ui_pending_resume_with_error(int slot, const char *message, int code) {
    UiPending *p = &ui_pending[slot];
    if (p->mode == UI_MODE_BLOCKING && p->co_ref != LUA_NOREF && L) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, p->co_ref);
        lua_State *co = lua_tothread(L, -1);
        lua_pop(L, 1);
        if (co) {
            lua_pushnil(co);
            lua_pushstring(co, message);
            lua_pushinteger(co, (lua_Integer)code);
            int st = ui_resume(co, 3);
            if (st != LUA_OK && st != LUA_YIELD)
                fprintf(stderr, "[ui] resume(err) failed: %s\n", lua_tostring(co, -1));
        }
    } else if (p->mode == UI_MODE_ASYNC_CB && p->lua_ref != LUA_NOREF && L) {
        /* callback table: { on_select = fn, on_cancel = fn } */
        lua_rawgeti(L, LUA_REGISTRYINDEX, p->lua_ref);
        lua_getfield(L, -1, "on_cancel");
        if (lua_isfunction(L, -1)) {
            lua_pushstring(L, message);
            lua_pushinteger(L, (lua_Integer)code);
            if (lua_pcall(L, 2, 0, 0) != LUA_OK) {
                fprintf(stderr, "[ui] on_cancel error: %s\n", lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
    ui_pending_release_slot(slot);
}

static void ui_pending_abandon_all(const char *reason, int code) {
    for (int i = 0; i < UI_PENDING_MAX; i++) {
        if (ui_pending[i].id == 0) continue;
        ui_pending_resume_with_error(i, reason ? reason : "ui disconnected", code);
    }
}

/* ----------------------------------------------------------------------
 * Convert a JsonValue tree into a Lua value on the given lua_State's stack.
 * Used to feed blocking-coroutine results back into Lua.
 * ---------------------------------------------------------------------- */
static void ui_push_json(lua_State *st, const JsonValue *v) {
    if (!v) { lua_pushnil(st); return; }
    switch (v->type) {
        case JM_NULL:   lua_pushnil(st); break;
        case JM_BOOL:   lua_pushboolean(st, v->b); break;
        case JM_NUMBER: lua_pushnumber(st, (lua_Number)v->num); break;
        case JM_STRING: lua_pushlstring(st, v->str.data, v->str.len); break;
        case JM_ARRAY:
            lua_createtable(st, (int)v->arr.count, 0);
            for (size_t i = 0; i < v->arr.count; i++) {
                ui_push_json(st, v->arr.items[i]);
                lua_rawseti(st, -2, (lua_Integer)(i + 1));
            }
            break;
        case JM_OBJECT:
            lua_createtable(st, 0, (int)v->obj.count);
            for (size_t i = 0; i < v->obj.count; i++) {
                lua_pushstring(st, v->obj.keys[i]);
                ui_push_json(st, v->obj.values[i]);
                lua_rawset(st, -3);
            }
            break;
    }
}

/* ----------------------------------------------------------------------
 * Writer — direct, no queue. TODO(4c): EAGAIN-aware outgoing queue for
 * very large menus or response floods.
 * ---------------------------------------------------------------------- */
static int ui_write_line(const char *line, size_t len) {
    if (ui_socket_fd < 0) return -1;
    /* One allocation, one write, trailing newline. */
    char stackbuf[4096];
    char *tmp = stackbuf;
    if (len + 1 > sizeof(stackbuf)) {
        tmp = (char *)malloc(len + 1);
        if (!tmp) return -1;
    }
    memcpy(tmp, line, len);
    tmp[len] = '\n';
    ssize_t n = write(ui_socket_fd, tmp, len + 1);
    if (tmp != stackbuf) free(tmp);
    return n < 0 ? -1 : 0;
}

static int ui_send_hello(void) {
    char buf[128];
    int n = json_mini_format_hello(buf, sizeof(buf), 0, UI_CLIENT_PROTOCOL_VERSION);
    if (n < 0) return -1;
    return ui_write_line(buf, (size_t)n);
}

static int ui_pending_alloc(uint64_t id, int co_ref, int lua_ref, UiMode mode,
                            const char *kind, uint64_t deadline_ms) {
    for (int i = 0; i < UI_PENDING_MAX; i++) {
        if (ui_pending[i].id == 0) {
            ui_pending[i].id          = id;
            ui_pending[i].co_ref      = co_ref;
            ui_pending[i].lua_ref     = lua_ref;
            ui_pending[i].mode        = mode;
            ui_pending[i].deadline_ms = deadline_ms;
            if (kind) {
                size_t k = strlen(kind);
                if (k >= sizeof(ui_pending[i].kind)) k = sizeof(ui_pending[i].kind) - 1;
                memcpy(ui_pending[i].kind, kind, k);
                ui_pending[i].kind[k] = '\0';
            } else {
                ui_pending[i].kind[0] = '\0';
            }
            return i;
        }
    }
    return -1;
}

/* ----------------------------------------------------------------------
 * Response dispatch — parses arbitrary JSON result via JsonValue tree,
 * resumes coroutine / invokes callback / drops.
 * ---------------------------------------------------------------------- */
static void ui_dispatch_response(const JsonFrame *f, int slot) {
    UiPending *p = &ui_pending[slot];

    if (p->mode == UI_MODE_FIRE_FORGET) {
        ui_pending_release_slot(slot);
        return;
    }

    JsonArena *arena = json_arena_new();
    JsonValue *result = NULL;
    if (f->has_result && arena)
        result = json_parse_slice(arena, f->result_start, f->result_len);

    if (p->mode == UI_MODE_BLOCKING && p->co_ref != LUA_NOREF && L) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, p->co_ref);
        lua_State *co = lua_tothread(L, -1);
        lua_pop(L, 1);
        if (co) {
            int nargs = 0;
            if (f->has_error) {
                lua_pushnil(co);
                lua_pushlstring(co,
                                f->error_message_start ? f->error_message_start : "error",
                                f->error_message_len);
                lua_pushinteger(co, (lua_Integer)f->error_code);
                nargs = 3;
            } else {
                ui_push_json(co, result);
                nargs = 1;
            }
            int st = ui_resume(co, nargs);
            if (st != LUA_OK && st != LUA_YIELD)
                fprintf(stderr, "[ui] coroutine resume error: %s\n", lua_tostring(co, -1));
        }
    } else if (p->mode == UI_MODE_ASYNC_CB && p->lua_ref != LUA_NOREF && L) {
        lua_rawgeti(L, LUA_REGISTRYINDEX, p->lua_ref);
        const char *cb_name = f->has_error ? "on_cancel" : "on_select";
        lua_getfield(L, -1, cb_name);
        if (lua_isfunction(L, -1)) {
            int nargs;
            if (f->has_error) {
                lua_pushlstring(L,
                                f->error_message_start ? f->error_message_start : "error",
                                f->error_message_len);
                lua_pushinteger(L, (lua_Integer)f->error_code);
                nargs = 2;
            } else {
                ui_push_json(L, result);
                nargs = 1;
            }
            if (lua_pcall(L, nargs, 0, 0) != LUA_OK) {
                fprintf(stderr, "[ui] callback error: %s\n", lua_tostring(L, -1));
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }

    json_arena_free(arena);
    ui_pending_release_slot(slot);
}

/* ----------------------------------------------------------------------
 * Frame dispatch: event vs response.
 * ---------------------------------------------------------------------- */
static void ui_dispatch_frame(const JsonFrame *f) {
    if (f->is_event) {
        if (json_mini_streq(f->event_name_start, f->event_name_len, "ready")) {
            ui_hello_done = 1;
            fprintf(stderr, "[ui] daemon ready\n");
            return;
        }
        if (json_mini_streq(f->event_name_start, f->event_name_len, "shutdown")) {
            fprintf(stderr, "[ui] daemon announced shutdown\n");
            ui_client_disconnect();
            ui_client_schedule_reconnect();
            return;
        }
        fprintf(stderr, "[ui] unknown event from daemon\n");
        return;
    }

    if (!f->has_id) return;

    if (f->id == 0) {
        if (f->has_error) {
            fprintf(stderr, "[ui] hello error: code=%d msg=%.*s\n",
                    f->error_code, (int)f->error_message_len,
                    f->error_message_start ? f->error_message_start : "");
            ui_version_mismatch = 1;
            ui_client_disconnect();
        }
        return;
    }

    int slot = -1;
    if (!ui_pending_find(f->id, &slot)) {
        fprintf(stderr, "[ui] response for unknown id=%llu (dropped)\n",
                (unsigned long long)f->id);
        return;
    }
    ui_dispatch_response(f, slot);
}

static void ui_drain_recv_buf(void) {
    size_t start = 0;
    for (size_t i = 0; i < ui_recv_len; i++) {
        if (ui_recv_buf[i] == '\n') {
            ui_recv_buf[i] = '\0';
            JsonFrame f;
            if (json_mini_parse_frame(ui_recv_buf + start, &f))
                ui_dispatch_frame(&f);
            start = i + 1;
        }
    }
    if (start > 0) {
        memmove(ui_recv_buf, ui_recv_buf + start, ui_recv_len - start);
        ui_recv_len -= start;
    }
    if (ui_recv_len == sizeof(ui_recv_buf)) {
        fprintf(stderr, "[ui] frame exceeds %zu bytes, dropping\n", sizeof(ui_recv_buf));
        ui_client_disconnect();
        ui_client_schedule_reconnect();
    }
}

/* ----------------------------------------------------------------------
 * wl_event_loop fd callback.
 * ---------------------------------------------------------------------- */
static int ui_fd_readable(int fd, uint32_t mask, void *data) {
    (void)data;
    if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
        fprintf(stderr, "[ui] socket hangup/error, reconnecting\n");
        ui_client_disconnect();
        ui_client_schedule_reconnect();
        return 0;
    }
    if (!(mask & WL_EVENT_READABLE)) return 0;

    for (;;) {
        ssize_t room = (ssize_t)sizeof(ui_recv_buf) - (ssize_t)ui_recv_len;
        if (room <= 0) {
            ui_drain_recv_buf();
            room = (ssize_t)sizeof(ui_recv_buf) - (ssize_t)ui_recv_len;
            if (room <= 0) break;
        }
        ssize_t n = read(fd, ui_recv_buf + ui_recv_len, (size_t)room);
        if (n > 0) { ui_recv_len += (size_t)n; continue; }
        if (n == 0) {
            fprintf(stderr, "[ui] daemon closed connection\n");
            ui_drain_recv_buf();
            ui_client_disconnect();
            ui_client_schedule_reconnect();
            return 0;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
        if (errno == EINTR) continue;
        fprintf(stderr, "[ui] read error: %s\n", strerror(errno));
        ui_client_disconnect();
        ui_client_schedule_reconnect();
        return 0;
    }

    ui_drain_recv_buf();
    return 0;
}

/* ----------------------------------------------------------------------
 * Connect / disconnect / reconnect.
 * ---------------------------------------------------------------------- */
static int ui_build_socket_path(char *out, size_t cap) {
    const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
    if (!runtime_dir || !*runtime_dir) return -1;
    int n = snprintf(out, cap, "%s/mango-ui.sock", runtime_dir);
    if (n < 0 || (size_t)n >= cap) return -1;
    return 0;
}

static int ui_client_connect(void) {
    if (ui_version_mismatch) return -1;
    if (ui_socket_fd >= 0) return 0;

    char path[256];
    if (ui_build_socket_path(path, sizeof(path)) < 0) return -1;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        fprintf(stderr, "[ui] socket(): %s\n", strerror(errno));
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    if (strlen(path) >= sizeof(addr.sun_path)) {
        close(fd);
        return -1;
    }
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        if (errno != ENOENT && errno != ECONNREFUSED && errno != EAGAIN)
            fprintf(stderr, "[ui] connect(%s): %s\n", path, strerror(errno));
        close(fd);
        return -1;
    }

    ui_socket_fd  = fd;
    ui_recv_len   = 0;
    ui_hello_done = 0;
    ui_pending_reset();

    ui_fd_source = wl_event_loop_add_fd(event_loop, fd, WL_EVENT_READABLE,
                                        ui_fd_readable, NULL);
    if (!ui_fd_source) {
        fprintf(stderr, "[ui] wl_event_loop_add_fd failed\n");
        close(fd);
        ui_socket_fd = -1;
        return -1;
    }

    if (ui_send_hello() < 0) {
        fprintf(stderr, "[ui] hello send failed: %s\n", strerror(errno));
        ui_client_disconnect();
        return -1;
    }

    fprintf(stderr, "[ui] connected to %s\n", path);
    return 0;
}

static void ui_client_disconnect(void) {
    ui_pending_abandon_all("ui disconnected", 3 /* resource unavailable */);
    if (ui_fd_source) {
        wl_event_source_remove(ui_fd_source);
        ui_fd_source = NULL;
    }
    if (ui_socket_fd >= 0) {
        close(ui_socket_fd);
        ui_socket_fd = -1;
    }
    ui_hello_done = 0;
    ui_recv_len   = 0;
}

static int ui_client_reconnect_timer_cb(void *data) {
    (void)data;
    if (ui_version_mismatch) return 0;
    if (ui_socket_fd < 0) {
        if (ui_client_connect() < 0) {
            if (ui_reconnect_source)
                wl_event_source_timer_update(ui_reconnect_source, UI_RECONNECT_INTERVAL_MS);
        }
    }
    return 0;
}

static void ui_client_schedule_reconnect(void) {
    if (ui_version_mismatch) return;
    if (!ui_reconnect_source) {
        ui_reconnect_source =
            wl_event_loop_add_timer(event_loop, ui_client_reconnect_timer_cb, NULL);
        if (!ui_reconnect_source) {
            fprintf(stderr, "[ui] reconnect timer alloc failed — UI disabled\n");
            return;
        }
    }
    wl_event_source_timer_update(ui_reconnect_source, UI_RECONNECT_INTERVAL_MS);
}

/* 1-second sweeper: expire any overdue pending entries with code-4 "timeout". */
static int ui_client_timeout_timer_cb(void *data) {
    (void)data;
    uint64_t now = ui_now_ms();
    for (int i = 0; i < UI_PENDING_MAX; i++) {
        if (ui_pending[i].id == 0) continue;
        if (ui_pending[i].deadline_ms == 0) continue;
        if (now < ui_pending[i].deadline_ms) continue;
        char msg[64];
        snprintf(msg, sizeof(msg), "timeout (%s)",
                 ui_pending[i].kind[0] ? ui_pending[i].kind : "request");
        ui_pending_resume_with_error(i, msg, 4 /* timeout */);
    }
    if (ui_timeout_source)
        wl_event_source_timer_update(ui_timeout_source, UI_TIMEOUT_TICK_MS);
    return 0;
}

static void ui_client_init(void) {
    ui_pending_reset();
    if (ui_client_connect() < 0) ui_client_schedule_reconnect();

    ui_timeout_source =
        wl_event_loop_add_timer(event_loop, ui_client_timeout_timer_cb, NULL);
    if (ui_timeout_source)
        wl_event_source_timer_update(ui_timeout_source, UI_TIMEOUT_TICK_MS);
}

static void ui_client_shutdown(void) {
    ui_pending_abandon_all("compositor shutdown", 3 /* resource unavailable */);
    if (ui_fd_source) {
        wl_event_source_remove(ui_fd_source);
        ui_fd_source = NULL;
    }
    if (ui_reconnect_source) {
        wl_event_source_remove(ui_reconnect_source);
        ui_reconnect_source = NULL;
    }
    if (ui_timeout_source) {
        wl_event_source_remove(ui_timeout_source);
        ui_timeout_source = NULL;
    }
    if (ui_socket_fd >= 0) {
        close(ui_socket_fd);
        ui_socket_fd = -1;
    }
    ui_hello_done = 0;
}

/* ----------------------------------------------------------------------
 * Send helper. Returns allocated request id on success, -1 on error.
 * `params_json` may be NULL or empty for kinds with no params.
 * ---------------------------------------------------------------------- */
static int64_t ui_client_send_request(const char *kind,
                                      const char *params_json,
                                      int lua_ref, int co_ref,
                                      UiMode mode, uint32_t timeout_ms) {
    if (ui_socket_fd < 0 || !ui_hello_done) return -1;
    uint64_t id = ui_next_request_id++;
    uint64_t deadline = timeout_ms ? (ui_now_ms() + timeout_ms) : 0;
    int slot = ui_pending_alloc(id, co_ref, lua_ref, mode, kind, deadline);
    if (slot < 0) {
        fprintf(stderr, "[ui] pending table full\n");
        return -1;
    }

    /* Build the full request line. Heap-allocated for safety on large menus. */
    size_t cap = UI_REQ_BUF_SIZE;
    char *line = (char *)malloc(cap);
    if (!line) { ui_pending_release_slot(slot); return -1; }

    int n;
    if (params_json && *params_json) {
        n = snprintf(line, cap,
                     "{\"id\":%llu,\"kind\":\"%s\",\"params\":%s}",
                     (unsigned long long)id, kind, params_json);
    } else {
        n = snprintf(line, cap,
                     "{\"id\":%llu,\"kind\":\"%s\"}",
                     (unsigned long long)id, kind);
    }
    if (n < 0 || (size_t)n >= cap) {
        free(line);
        ui_pending_release_slot(slot);
        return -1;
    }
    if (ui_write_line(line, (size_t)n) < 0) {
        fprintf(stderr, "[ui] write failed: %s\n", strerror(errno));
        free(line);
        ui_pending_release_slot(slot);
        return -1;
    }
    free(line);
    return (int64_t)id;
}

/* ----------------------------------------------------------------------
 * Lua API bindings — `mango.ui.*`.
 * ---------------------------------------------------------------------- */

static int lua_api_ui_is_ready(lua_State *LL) {
    lua_pushboolean(LL, ui_socket_fd >= 0 && ui_hello_done);
    return 1;
}

/* mango.ui.ping() — blocking, for coroutine callers. */
static int lua_api_ui_ping(lua_State *LL) {
    if (!lua_isyieldable(LL)) {
        lua_pushnil(LL);
        lua_pushstring(LL, "mango.ui.ping requires coroutine context");
        return 2;
    }
    if (ui_socket_fd < 0 || !ui_hello_done) {
        lua_pushnil(LL);
        lua_pushstring(LL, "ui not available");
        return 2;
    }
    lua_pushthread(LL);
    int co_ref = luaL_ref(LL, LUA_REGISTRYINDEX);
    int64_t id = ui_client_send_request("ping", NULL, LUA_NOREF, co_ref,
                                        UI_MODE_BLOCKING, UI_DEFAULT_PASSIVE_MS);
    if (id < 0) {
        luaL_unref(LL, LUA_REGISTRYINDEX, co_ref);
        lua_pushnil(LL);
        lua_pushstring(LL, "ui send failed");
        return 2;
    }
    return lua_yield(LL, 0);
}

/* Encode the `params` table at `table_idx` into a fresh heap buffer. On
 * success returns the buffer (caller frees). On error returns NULL and
 * leaves a message on the Lua error path via luaL_error (does not return). */
static char *ui_encode_params_or_raise(lua_State *LL, int table_idx,
                                       const char *kind_for_err) {
    luaL_checktype(LL, table_idx, LUA_TTABLE);
    size_t cap = UI_REQ_BUF_SIZE - 128; /* reserve for the envelope */
    char *buf = (char *)malloc(cap);
    if (!buf) { luaL_error(LL, "mango.ui.%s: oom", kind_for_err); return NULL; }
    int n = json_mini_encode_lua_table(LL, table_idx, buf, cap);
    if (n < 0) {
        free(buf);
        if (n == -2)
            luaL_error(LL, "mango.ui.%s: params contain unsupported value (function/userdata/cycle)",
                       kind_for_err);
        else
            luaL_error(LL, "mango.ui.%s: params exceed %zu bytes", kind_for_err, cap);
        return NULL;
    }
    return buf;
}

/* Pop `timeout_ms` integer from params table, fall back to `default_ms`. */
static uint32_t ui_timeout_from_params(lua_State *LL, int table_idx,
                                       uint32_t default_ms) {
    lua_getfield(LL, table_idx, "timeout_ms");
    uint32_t out = default_ms;
    if (lua_isnumber(LL, -1)) {
        lua_Integer n = lua_tointeger(LL, -1);
        if (n > 0 && n < UINT32_MAX) out = (uint32_t)n;
    }
    lua_pop(LL, 1);
    return out;
}

/* Common implementation for blocking+async variants of menu/form. */
static int ui_blocking_or_async(lua_State *LL, const char *kind, int async) {
    if (!async && !lua_isyieldable(LL)) {
        lua_pushnil(LL);
        lua_pushstring(LL, "mango.ui requires coroutine context; use the _async variant");
        return 2;
    }
    if (ui_socket_fd < 0 || !ui_hello_done) {
        lua_pushnil(LL);
        lua_pushstring(LL, "ui not available");
        return 2;
    }

    luaL_checktype(LL, 1, LUA_TTABLE);
    uint32_t timeout = ui_timeout_from_params(LL, 1, UI_DEFAULT_INTERACTIVE_MS);

    /* Encode BEFORE taking registry refs. ui_encode_params_or_raise may
     * longjmp on error; taking refs first would leak them. */
    char *params = ui_encode_params_or_raise(LL, 1, kind);

    int co_ref = LUA_NOREF, cb_ref = LUA_NOREF;
    UiMode mode;
    if (async) {
        /* params must contain on_select / on_cancel. Stash a callback table. */
        lua_newtable(LL);
        lua_getfield(LL, 1, "on_select");
        lua_setfield(LL, -2, "on_select");
        lua_getfield(LL, 1, "on_cancel");
        lua_setfield(LL, -2, "on_cancel");
        cb_ref = luaL_ref(LL, LUA_REGISTRYINDEX);
        mode = UI_MODE_ASYNC_CB;
    } else {
        lua_pushthread(LL);
        co_ref = luaL_ref(LL, LUA_REGISTRYINDEX);
        mode = UI_MODE_BLOCKING;
    }

    int64_t id = ui_client_send_request(kind, params, cb_ref, co_ref, mode, timeout);
    free(params);
    if (id < 0) {
        if (co_ref != LUA_NOREF) luaL_unref(LL, LUA_REGISTRYINDEX, co_ref);
        if (cb_ref != LUA_NOREF) luaL_unref(LL, LUA_REGISTRYINDEX, cb_ref);
        lua_pushnil(LL);
        lua_pushstring(LL, "ui send failed");
        return 2;
    }
    if (async) {
        lua_pushboolean(LL, 1);
        return 1;
    }
    return lua_yield(LL, 0);
}

static int lua_api_ui_menu(lua_State *LL)        { return ui_blocking_or_async(LL, "menu", 0); }
static int lua_api_ui_menu_async(lua_State *LL)  { return ui_blocking_or_async(LL, "menu", 1); }
static int lua_api_ui_form(lua_State *LL)        { return ui_blocking_or_async(LL, "form", 0); }
static int lua_api_ui_form_async(lua_State *LL)  { return ui_blocking_or_async(LL, "form", 1); }

/* Fire-and-forget wrapper: returns true immediately, response dropped silently. */
static int ui_fire_and_forget(lua_State *LL, const char *kind) {
    if (ui_socket_fd < 0 || !ui_hello_done) {
        lua_pushnil(LL);
        lua_pushstring(LL, "ui not available");
        return 2;
    }
    luaL_checktype(LL, 1, LUA_TTABLE);
    uint32_t timeout = ui_timeout_from_params(LL, 1, UI_DEFAULT_PASSIVE_MS);
    char *params = ui_encode_params_or_raise(LL, 1, kind);
    int64_t id = ui_client_send_request(kind, params, LUA_NOREF, LUA_NOREF,
                                        UI_MODE_FIRE_FORGET, timeout);
    free(params);
    if (id < 0) {
        lua_pushnil(LL);
        lua_pushstring(LL, "ui send failed");
        return 2;
    }
    lua_pushboolean(LL, 1);
    return 1;
}

static int lua_api_ui_toast(lua_State *LL)     { return ui_fire_and_forget(LL, "toast"); }
static int lua_api_ui_hud_show(lua_State *LL)  { return ui_fire_and_forget(LL, "hud_show"); }
static int lua_api_ui_hud_hide(lua_State *LL)  { return ui_fire_and_forget(LL, "hud_hide"); }

static const luaL_Reg ui_funcs[] = {
    {"ping",        lua_api_ui_ping},
    {"is_ready",    lua_api_ui_is_ready},
    {"menu",        lua_api_ui_menu},
    {"menu_async",  lua_api_ui_menu_async},
    {"toast",       lua_api_ui_toast},
    {"hud_show",    lua_api_ui_hud_show},
    {"hud_hide",    lua_api_ui_hud_hide},
    {"form",        lua_api_ui_form},
    {"form_async",  lua_api_ui_form_async},
    {NULL, NULL},
};

static void ui_register_lua_api(lua_State *LL) {
    luaL_newlib(LL, ui_funcs);
    lua_setfield(LL, -2, "ui");
}
