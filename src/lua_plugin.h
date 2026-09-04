/*
 * lua_plugin.h — Lua scripting layer for MangoWC
 *
 * Included directly into mango.c (single-TU pattern). All functions are
 * static so they don't pollute the TU namespace beyond what's needed.
 *
 * Lifecycle:
 *   lua_plugin_init()     — called in setup(), before event loop
 *   lua_plugin_shutdown() — called in cleanup()
 *
 * Hook call sites in mango.c:
 *   lua_fire_hook(HOOK_CLIENT_MAP,    c)
 *   lua_fire_hook(HOOK_CLIENT_UNMAP,  c)
 *   lua_fire_hook(HOOK_CLIENT_DESTROY, app_id_str, title_str, pid_int)  <- special
 *   lua_fire_hook(HOOK_FOCUS_CHANGE,  c)         (c may be NULL)
 *   lua_fire_hook_status()
 *   lua_check_keybinding(mods, sym)  -> returns 1 if consumed
 */

#pragma once

#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>  /* strcasecmp */
#include <unistd.h>   /* access(), readlink() */
#include <limits.h>   /* PATH_MAX */
#include <dirent.h>   /* opendir/readdir — mango.list_dir */
#include <sys/stat.h> /* stat(2) — mango.stat */

/* -------------------------------------------------------------------------
 * Forward declarations for compositor globals used here.
 * These are already defined earlier in mango.c by the time this is #included.
 * We just reference them by name — no re-declaration needed.
 * ---------------------------------------------------------------------- */

/* spawn_with_pid — defined in dispatch/bind_define.h (included before us).
 * Mirrors spawn() but returns the forked child pid. Used by mango.spawn_pid. */
pid_t spawn_with_pid(const char *cmd);

/* -------------------------------------------------------------------------
 * Reentrancy guard — prevents infinite recursion when Lua hooks call
 * mango APIs that themselves fire hooks (e.g., focus() → on_focus_change).
 * ---------------------------------------------------------------------- */
static int lua_in_hook = 0;

/* -------------------------------------------------------------------------
 * Paint guard (T068) — distinct from lua_in_hook, and it RAISES.
 *
 * A decoration's paint callback runs from client_draw_frame(), which mango.c
 * reaches through `wl_list_for_each(c, &clients, link)` — not the _safe
 * variant. A script that closes or re-tags a window from inside paint frees
 * the node that loop is standing on. Dropping the call silently would be the
 * other half of the same bug: the script would carry on believing it had
 * moved the window.
 *
 * Pure queries stay allowed. The list of refusals is contracts/lua-api.md §4.
 * mango.deco.attach and .detach are guarded in lua_canvas.h for the same
 * reason applied to a different list.
 * ---------------------------------------------------------------------- */
static int lua_in_paint = 0;

#define LUA_REJECT_IN_PAINT(LL, name)                                        \
    do {                                                                     \
        if (lua_in_paint)                                                    \
            return luaL_error((LL), "mango." name ": not allowed inside a "  \
                                    "paint callback");                       \
    } while (0)

/* Defined in src/lua_canvas.h, included after this file because it needs L.
 * Registration attaches the mango.deco subtable; destroy_all runs with the
 * OLD state still open, immediately before lua_close(), because every live
 * decoration holds a registry ref in it. */
static void lua_canvas_register_api(lua_State *LL);
static void lua_canvas_destroy_for_state(lua_State *state);

/* -------------------------------------------------------------------------
 * Handle table — maps uint64_t handle -> Client*
 * Fixed size: 512 slots. Uses handle as direct index with generation
 * counter for O(1) lookup and ABA safety.
 * ---------------------------------------------------------------------- */
#define LUA_HANDLE_SLOTS 512

typedef struct {
    uint32_t generation; /* incremented on each reuse; 0 = empty slot */
    Client  *client;
} LuaClientSlot;

static LuaClientSlot lua_handle_table[LUA_HANDLE_SLOTS];

/* Handle encoding: low 16 bits = slot index, upper bits = generation.
 * This gives O(1) alloc/free/resolve and ABA safety. */
#define HANDLE_ENCODE(slot, gen) (((uint64_t)(gen) << 16) | (uint64_t)(slot))
#define HANDLE_SLOT(h)           ((uint32_t)((h) & 0xFFFF))
#define HANDLE_GEN(h)            ((uint32_t)((h) >> 16))

/* Allocate a handle for a new client. Returns 0 on table full. */
static uint64_t lua_handle_alloc(Client *c) {
    for (uint32_t i = 0; i < LUA_HANDLE_SLOTS; i++) {
        if (lua_handle_table[i].client == NULL) {
            lua_handle_table[i].generation++;
            lua_handle_table[i].client = c;
            return HANDLE_ENCODE(i, lua_handle_table[i].generation);
        }
    }
    fprintf(stderr, "[lua] handle table full (%d slots) — cannot track client\n",
            LUA_HANDLE_SLOTS);
    return 0;
}

/* Free the handle for a client being destroyed. */
static void lua_handle_free(Client *c) {
    for (uint32_t i = 0; i < LUA_HANDLE_SLOTS; i++) {
        if (lua_handle_table[i].client == c) {
            lua_handle_table[i].client = NULL;
            /* generation stays — next alloc increments it for ABA safety */
            return;
        }
    }
}

/* Resolve a handle back to a Client*. O(1). Returns NULL if stale/dead. */
static Client *lua_handle_resolve(uint64_t handle) {
    if (handle == 0) return NULL;
    uint32_t slot = HANDLE_SLOT(handle);
    uint32_t gen  = HANDLE_GEN(handle);
    if (slot >= LUA_HANDLE_SLOTS) return NULL;
    LuaClientSlot *s = &lua_handle_table[slot];
    if (s->client && s->generation == gen)
        return s->client;
    return NULL;
}

/* Find the handle assigned to a client (for push). O(n) but only called
 * when building Lua tables — not in hot paths. */
static uint64_t lua_handle_of(Client *c) {
    for (uint32_t i = 0; i < LUA_HANDLE_SLOTS; i++) {
        if (lua_handle_table[i].client == c)
            return HANDLE_ENCODE(i, lua_handle_table[i].generation);
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * Hook IDs
 * ---------------------------------------------------------------------- */
enum {
    HOOK_CLIENT_MAP    = 0,
    HOOK_CLIENT_UNMAP  = 1,
    HOOK_CLIENT_DESTROY = 2,
    HOOK_FOCUS_CHANGE  = 3,
    HOOK_STATUS_CHANGE = 4,
    HOOK_ON_RULE       = 5,
    HOOK_CONFIG_RELOAD = 6,
    HOOK_BEFORE_RELOAD = 7, /* fires in OLD state before reload begins */
    HOOK_TAG_VIEW      = 8, /* fn(monitor, new_tags, old_tags) */
    HOOK_CLIENT_RESIZE = 9, /* fn(client), throttled; client/resize_notify.h */
    HOOK_COUNT
};

/* Handler slots per event. mango.on() appends rather than replacing, so
 * several plugins can observe the same event; before this, whichever script
 * loaded last silently unregistered the others, and plugin load order is raw
 * readdir order.
 *
 * The live handlers of an event are packed into the front of its row, in
 * registration order, and mango.off() compacts the row by shifting the tail
 * down. Contract: handlers fire in registration order, and that has to survive
 * a removal — a free-list would let a later registration take a hole and fire
 * ahead of handlers registered before it.
 *
 * Compaction moves slots, so the handle cannot carry a slot index: after one
 * removal the index names a different handler. `generation` is instead a
 * counter unique within the event and never reused, and mango.off() finds its
 * handler by scanning for it. That is the same protection E-06 asks for
 * against a stale mango.off() removing an unrelated handler, minus the index
 * that compaction invalidates. Sixteen slots make the scan free.
 *
 * Generation 0 is never handed out, so 0 is not a valid handle. The generation
 * occupies bits 8 and up; LuaJIT carries a handle through a double, so it
 * stays exact to 2^45 registrations on one event. */
#define LUA_HOOK_SLOTS 16

typedef struct {
    int      lua_ref;    /* LUA_NOREF means the slot is free */
    uint32_t generation; /* unique within the event; 0 when free */
} LuaHookSlot;

static LuaHookSlot lua_hook_refs[HOOK_COUNT][16];
_Static_assert(sizeof(lua_hook_refs[0]) / sizeof(lua_hook_refs[0][0]) ==
                   LUA_HOOK_SLOTS,
               "LUA_HOOK_SLOTS must match the declared second dimension");

static int      lua_hook_used[HOOK_COUNT]; /* live handlers, packed at the front */
static uint32_t lua_hook_seq[HOOK_COUNT];  /* last generation handed out */

#define HOOK_HANDLE_ENCODE(hid, gen)                                           \
    (((uint64_t)(gen) << 8) | (uint64_t)(hid))
#define HOOK_HANDLE_ID(h)  ((uint32_t)((h) & 0xFF))
#define HOOK_HANDLE_GEN(h) ((uint32_t)((h) >> 8))

/* Drop every handler of every event. Generation counters are NOT reset: a
 * handle minted before the clear must stay unmatchable afterwards, which is
 * what makes a handle held across a config reload merely stale rather than a
 * way to remove somebody else's handler. Callers that own the refs must unref
 * them first — this only clears the table. */
static void lua_hook_slots_clear(void) {
    memset(lua_hook_used, 0, sizeof(lua_hook_used));
    for (int h = 0; h < HOOK_COUNT; h++) {
        for (int i = 0; i < LUA_HOOK_SLOTS; i++) {
            lua_hook_refs[h][i].lua_ref    = LUA_NOREF;
            lua_hook_refs[h][i].generation = 0;
        }
    }
}

/* -------------------------------------------------------------------------
 * Lua keybindings
 * ---------------------------------------------------------------------- */
#define LUA_KEYBIND_MAX 64

typedef struct {
    uint32_t      mod;
    xkb_keysym_t  sym;
    int           lua_ref; /* LUA_NOREF = unused */
} LuaKeybind;

static LuaKeybind lua_keybinds[LUA_KEYBIND_MAX];
static int        lua_keybind_count = 0;

/* -------------------------------------------------------------------------
 * Global Lua state
 * ---------------------------------------------------------------------- */
static lua_State *L = NULL;

/* -------------------------------------------------------------------------
 * Helpers: push a client or monitor table onto the Lua stack
 * ---------------------------------------------------------------------- */

/* Compute stack_index of client c by walking the clients wl_list. */
static int lua_client_stack_index(Client *c) {
    Client *iter;
    int idx = 0;
    wl_list_for_each(iter, &clients, link) {
        if (iter == c)
            return idx;
        idx++;
    }
    return -1;
}

static void lua_push_client(lua_State *LL, Client *c) {
    if (!c) {
        lua_pushnil(LL);
        return;
    }

    lua_createtable(LL, 0, 16);

    /* app_id */
    const char *appid = client_get_appid(c);
    lua_pushstring(LL, appid ? appid : "");
    lua_setfield(LL, -2, "app_id");

    /* title */
    const char *title = client_get_title(c);
    lua_pushstring(LL, title ? title : "");
    lua_setfield(LL, -2, "title");

    /* pid */
    lua_pushinteger(LL, (lua_Integer)c->pid);
    lua_setfield(LL, -2, "pid");

    /* tags (bitmask int; tag positions 0..config.tag_num-1) */
    lua_pushinteger(LL, (lua_Integer)c->tags);
    lua_setfield(LL, -2, "tags");

    /* monitor name */
    if (c->mon && c->mon->wlr_output)
        lua_pushstring(LL, c->mon->wlr_output->name);
    else
        lua_pushstring(LL, "");
    lua_setfield(LL, -2, "monitor");

    /* geom {x, y, w, h} */
    lua_createtable(LL, 0, 4);
    lua_pushinteger(LL, c->geom.x);      lua_setfield(LL, -2, "x");
    lua_pushinteger(LL, c->geom.y);      lua_setfield(LL, -2, "y");
    lua_pushinteger(LL, c->geom.width);  lua_setfield(LL, -2, "w");
    lua_pushinteger(LL, c->geom.height); lua_setfield(LL, -2, "h");
    lua_setfield(LL, -2, "geom");

    /* float_geom {x, y, w, h} */
    lua_createtable(LL, 0, 4);
    lua_pushinteger(LL, c->float_geom.x);      lua_setfield(LL, -2, "x");
    lua_pushinteger(LL, c->float_geom.y);      lua_setfield(LL, -2, "y");
    lua_pushinteger(LL, c->float_geom.width);  lua_setfield(LL, -2, "w");
    lua_pushinteger(LL, c->float_geom.height); lua_setfield(LL, -2, "h");
    lua_setfield(LL, -2, "float_geom");

    /* boolean flags — fullscreen and maximized are separate states in the
     * new base; expose both truthfully (plan §11.4). */
    lua_pushboolean(LL, c->isfloating);
    lua_setfield(LL, -2, "is_floating");

    lua_pushboolean(LL, c->isfullscreen);
    lua_setfield(LL, -2, "is_fullscreen");

    lua_pushboolean(LL, c->ismaximizescreen);
    lua_setfield(LL, -2, "is_maximized");

    lua_pushboolean(LL, c->isminimized);
    lua_setfield(LL, -2, "is_minimized");

    lua_pushboolean(LL, c->isoverlay);
    lua_setfield(LL, -2, "is_overlay");

    lua_pushboolean(LL, c->isglobal);
    lua_setfield(LL, -2, "is_global");

    /* stack_index */
    lua_pushinteger(LL, lua_client_stack_index(c));
    lua_setfield(LL, -2, "stack_index");

    /* handle (uint64 as Lua integer; Lua 5.4 integers are 64-bit) */
    uint64_t h = lua_handle_of(c);
    if (h == 0)
        h = lua_handle_alloc(c); /* auto-assign if not yet tracked */
    lua_pushinteger(LL, (lua_Integer)h);
    lua_setfield(LL, -2, "handle");

    /* id — read-only compositor-side client id (uint32, assigned at map).
     * Lets scripts correlate with `mmsg get client <id>` / IPC JSON.
     * `handle` stays the primary key for all mutators. */
    lua_pushinteger(LL, (lua_Integer)c->id);
    lua_setfield(LL, -2, "id");
}

static void lua_push_monitor(lua_State *LL, Monitor *m) {
    if (!m) {
        lua_pushnil(LL);
        return;
    }

    lua_createtable(LL, 0, 6);

    /* name */
    if (m->wlr_output)
        lua_pushstring(LL, m->wlr_output->name);
    else
        lua_pushstring(LL, "");
    lua_setfield(LL, -2, "name");

    /* geom (monitor area) */
    lua_createtable(LL, 0, 4);
    lua_pushinteger(LL, m->m.x);      lua_setfield(LL, -2, "x");
    lua_pushinteger(LL, m->m.y);      lua_setfield(LL, -2, "y");
    lua_pushinteger(LL, m->m.width);  lua_setfield(LL, -2, "w");
    lua_pushinteger(LL, m->m.height); lua_setfield(LL, -2, "h");
    lua_setfield(LL, -2, "geom");

    /* active_tags */
    lua_pushinteger(LL, (lua_Integer)m->tagset[m->seltags]);
    lua_setfield(LL, -2, "active_tags");

    /* client_count */
    lua_pushinteger(LL, (lua_Integer)m->visible_clients);
    lua_setfield(LL, -2, "client_count");

    /* tag_count — dynamic in the new base (config.tag_num, 1..31). Plugins
     * must use this instead of hardcoding 9. */
    lua_pushinteger(LL, (lua_Integer)config.tag_num);
    lua_setfield(LL, -2, "tag_count");

    /* current_mode — refresh is in mHz per wlroots convention.
     * Subtable is omitted entirely when the backend has no current mode. */
    if (m->wlr_output && m->wlr_output->current_mode) {
        struct wlr_output_mode *cm = m->wlr_output->current_mode;
        lua_createtable(LL, 0, 3);
        lua_pushinteger(LL, (lua_Integer)cm->width);   lua_setfield(LL, -2, "w");
        lua_pushinteger(LL, (lua_Integer)cm->height);  lua_setfield(LL, -2, "h");
        lua_pushinteger(LL, (lua_Integer)cm->refresh); lua_setfield(LL, -2, "refresh_mhz");
        lua_setfield(LL, -2, "current_mode");
    }
}

/* -------------------------------------------------------------------------
 * mango.* API implementation
 * ---------------------------------------------------------------------- */

/* mango.log(msg) */
static int lua_api_log(lua_State *LL) {
    const char *msg = luaL_checkstring(LL, 1);
    fprintf(stderr, "[lua] %s\n", msg);
    return 0;
}

/* mango.tag_count() -> int
 * Tag count is dynamic in the new base (config.tag_num, 1..31). Plugins
 * must query this instead of hardcoding 9. */
static int lua_api_tag_count(lua_State *LL) {
    lua_pushinteger(LL, (lua_Integer)config.tag_num);
    return 1;
}

/* mango.get_clients([filter_table])
 * filter_table optional fields:
 *   monitor = "DP-1"   -- match by output name
 *   tag     = number   -- match if (client.tags & tag) != 0
 */
static int lua_api_get_clients(lua_State *LL) {
    const char *filter_mon = NULL;
    uint32_t    filter_tag = 0;

    if (lua_gettop(LL) >= 1 && lua_istable(LL, 1)) {
        lua_getfield(LL, 1, "monitor");
        if (lua_isstring(LL, -1))
            filter_mon = lua_tostring(LL, -1);
        lua_pop(LL, 1);

        lua_getfield(LL, 1, "tag");
        if (lua_type(LL, -1) == LUA_TNUMBER)
            filter_tag = (uint32_t)lua_tointeger(LL, -1);
        lua_pop(LL, 1);
    }

    lua_newtable(LL); /* result array */
    int arr_idx = 1;
    Client *c;
    wl_list_for_each(c, &clients, link) {
        /* apply monitor filter */
        if (filter_mon) {
            if (!c->mon || !c->mon->wlr_output ||
                strcmp(c->mon->wlr_output->name, filter_mon) != 0)
                continue;
        }
        /* apply tag filter */
        if (filter_tag) {
            if (!(c->tags & filter_tag))
                continue;
        }
        lua_push_client(LL, c);
        lua_rawseti(LL, -2, arr_idx++);
    }
    return 1;
}

/* mango.get_monitors() */
static int lua_api_get_monitors(lua_State *LL) {
    lua_newtable(LL);
    int arr_idx = 1;
    Monitor *m;
    wl_list_for_each(m, &mons, link) {
        lua_push_monitor(LL, m);
        lua_rawseti(LL, -2, arr_idx++);
    }
    return 1;
}

/* mango.get_pertag(mon_name, tag_num)
 * Returns {layout=str, nmaster=int, mfact=float} or nil.
 * tag_num is 1-based (matching the config convention).
 */
static int lua_api_get_pertag(lua_State *LL) {
    const char *mon_name = luaL_checkstring(LL, 1);
    int         tag_num  = (int)luaL_checkinteger(LL, 2);

    Monitor *m = NULL, *iter;
    wl_list_for_each(iter, &mons, link) {
        if (iter->wlr_output &&
            strcmp(iter->wlr_output->name, mon_name) == 0) {
            m = iter;
            break;
        }
    }
    if (!m || !m->pertag) {
        lua_pushnil(LL);
        return 1;
    }

    /* tag_num is 1-based; valid range is config.tag_num (dynamic, 1..31).
     * pertag arrays are LENGTH(tags)+1 sized, index 0=all */
    if (tag_num < 1 || tag_num > (int)config.tag_num) {
        lua_pushnil(LL);
        return 1;
    }

    Pertag *pt = m->pertag;
    lua_createtable(LL, 0, 3);

    const Layout *lt = pt->ltidxs[tag_num];
    lua_pushstring(LL, lt ? lt->name : "");
    lua_setfield(LL, -2, "layout");

    lua_pushinteger(LL, (lua_Integer)pt->nmasters[tag_num]);
    lua_setfield(LL, -2, "nmaster");

    lua_pushnumber(LL, (lua_Number)pt->mfacts[tag_num]);
    lua_setfield(LL, -2, "mfact");

    return 1;
}

/* mango.get_focused([mon_name])
 * Returns client table for the focused client on the given monitor,
 * or selmon if mon_name is not provided.
 */
static int lua_api_get_focused(lua_State *LL) {
    Monitor *m = selmon;

    if (lua_gettop(LL) >= 1 && lua_isstring(LL, 1)) {
        const char *mon_name = lua_tostring(LL, 1);
        Monitor *iter;
        wl_list_for_each(iter, &mons, link) {
            if (iter->wlr_output &&
                strcmp(iter->wlr_output->name, mon_name) == 0) {
                m = iter;
                break;
            }
        }
    }

    if (!m || !m->sel) {
        lua_pushnil(LL);
        return 1;
    }
    lua_push_client(LL, m->sel);
    return 1;
}

/* mango.spawn(cmd) — strdup required because spawn() uses strtok() on arg->v,
 * which mutates the string in place. Lua strings are immutable/interned. */
static int lua_api_spawn(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "spawn");
    const char *cmd = luaL_checkstring(LL, 1);
    char *cmd_copy = strdup(cmd);
    if (!cmd_copy) return 0;
    spawn(&(Arg){.v = cmd_copy});
    free(cmd_copy);
    return 0;
}

/* mango.readlink(path) — read a symlink without forking. Returns string or nil. */
static int lua_api_readlink(lua_State *LL) {
    const char *path = luaL_checkstring(LL, 1);
    char buf[PATH_MAX];
    ssize_t len = readlink(path, buf, sizeof(buf) - 1);
    if (len < 0) {
        lua_pushnil(LL);
        return 1;
    }
    buf[len] = '\0';
    lua_pushstring(LL, buf);
    return 1;
}

/* mango.list_dir(path) — opendir/readdir wrapper.
 * Returns an array table of entry names (skipping "." and ".."), or nil on error.
 * Lua side decides what to do with each entry (dir vs file via mango.stat).
 */
static int lua_api_list_dir(lua_State *LL) {
    const char *path = luaL_checkstring(LL, 1);
    DIR *d = opendir(path);
    if (!d) {
        lua_pushnil(LL);
        return 1;
    }
    lua_newtable(LL);
    int i = 1;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
            continue;
        lua_pushstring(LL, e->d_name);
        lua_rawseti(LL, -2, i++);
    }
    closedir(d);
    return 1;
}

/* mango.stat(path) — minimal stat(2) wrapper.
 * Returns { is_dir = bool, is_file = bool, size = int } or nil on error. */
static int lua_api_stat(lua_State *LL) {
    const char *path = luaL_checkstring(LL, 1);
    struct stat st;
    if (stat(path, &st) != 0) {
        lua_pushnil(LL);
        return 1;
    }
    lua_createtable(LL, 0, 3);
    lua_pushboolean(LL, S_ISDIR(st.st_mode));
    lua_setfield(LL, -2, "is_dir");
    lua_pushboolean(LL, S_ISREG(st.st_mode));
    lua_setfield(LL, -2, "is_file");
    lua_pushinteger(LL, (lua_Integer)st.st_size);
    lua_setfield(LL, -2, "size");
    return 1;
}

/* mango.spawn_pid(cmd) — fork+exec like mango.spawn, but return the child's
 * pid so Lua can correlate subsequently-mapped windows back to the launch.
 * Returns the pid (int) on success, or nil on failure. Required because the
 * ordinary spawn() discards the pid and Steam/Proton games set their appid
 * after map, so appid-based rules can't catch them. */
static int lua_api_spawn_pid(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "spawn_pid");
    const char *cmd = luaL_checkstring(LL, 1);
    char *cmd_copy = strdup(cmd);
    if (!cmd_copy) {
        lua_pushnil(LL);
        return 1;
    }
    pid_t pid = spawn_with_pid(cmd_copy);
    free(cmd_copy);
    if (pid <= 0) {
        fprintf(stderr, "[lua] spawn_pid: fork failed for '%s'\n", cmd);
        lua_pushnil(LL);
        return 1;
    }
    lua_pushinteger(LL, (lua_Integer)pid);
    return 1;
}

/* mango.proc_ancestors(pid) — walk /proc/<pid>/status PPid entries upward.
 * Returns an array table [parent, grandparent, ..., init] or nil if the
 * starting pid's status file is missing (process already reaped, bad pid).
 * Stops at PID 1 or a safety cap to guarantee termination even if /proc
 * lies (mis-mounted chroot, PPid loops from namespacing oddness). */
#define LUA_PROC_ANCESTOR_MAX 64
static int lua_api_proc_ancestors(lua_State *LL) {
    pid_t start = (pid_t)luaL_checkinteger(LL, 1);
    if (start <= 0) {
        lua_pushnil(LL);
        return 1;
    }

    /* Read the starting pid's status first to confirm it exists. If the
     * starting process is gone (typical race: spawn returned, child already
     * exec'd and exited fast), return nil per spec so callers can skip. */
    char path[64];
    snprintf(path, sizeof(path), "/proc/%d/status", (int)start);
    FILE *fp = fopen(path, "r");
    if (!fp) {
        lua_pushnil(LL);
        return 1;
    }
    fclose(fp);

    lua_newtable(LL);
    int out_idx = 1;
    pid_t cur = start;
    for (int hops = 0; hops < LUA_PROC_ANCESTOR_MAX; hops++) {
        snprintf(path, sizeof(path), "/proc/%d/status", (int)cur);
        fp = fopen(path, "r");
        if (!fp) break;

        pid_t ppid = 0;
        char line[256];
        while (fgets(line, sizeof(line), fp)) {
            if (strncmp(line, "PPid:", 5) == 0) {
                /* line like "PPid:\t1234\n" — skip "PPid:" then whitespace */
                const char *p = line + 5;
                while (*p == ' ' || *p == '\t') p++;
                ppid = (pid_t)atoi(p);
                break;
            }
        }
        fclose(fp);

        if (ppid <= 0) break;          /* malformed or detached */
        lua_pushinteger(LL, (lua_Integer)ppid);
        lua_rawseti(LL, -2, out_idx++);
        if (ppid == 1) break;          /* reached init — stop */
        cur = ppid;
    }
    return 1;
}

/* mango.set_tags(handle, tags_bitmask) */
static int lua_api_set_tags(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "set_tags");
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    uint32_t tags   = (uint32_t)luaL_checkinteger(LL, 2);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] set_tags: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    /* setmon(c, c->mon, tags, 0) would no-op when the client is already on
     * the correct monitor because setmon early-returns on oldmon == m.
     * Set tags directly and re-arrange. */
    c->tags = tags;
    if (c->mon)
        arrange(c->mon, false, false);
    printstatus(IPC_WATCH_ARRANGGE);
    return 0;
}

/* mango.focus(handle) */
static int lua_api_focus(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "focus");
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] focus: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    focusclient(c, 1);
    return 0;
}

/* mango.dispatch(cmd_name, [arg1, arg2, arg3, arg4, arg5])
 * Calls the same dispatcher used by dwl-ipc / mmsg.
 */
static int lua_api_dispatch(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "dispatch");
    const char *cmd  = luaL_checkstring(LL, 1);
    const char *a1   = luaL_optstring(LL, 2, "");
    const char *a2   = luaL_optstring(LL, 3, "");
    const char *a3   = luaL_optstring(LL, 4, "");
    const char *a4   = luaL_optstring(LL, 5, "");
    const char *a5   = luaL_optstring(LL, 6, "");

    Arg arg = {0};
    FuncType func =
        parse_func_name((char *)cmd, &arg,
                        (char *)a1, (char *)a2,
                        (char *)a3, (char *)a4,
                        (char *)a5);
    if (func)
        func(&arg);
    else
        fprintf(stderr, "[lua] dispatch: unknown command '%s'\n", cmd);

    if (arg.v)  free(arg.v);
    if (arg.v2) free(arg.v2);
    if (arg.v3) free(arg.v3);
    return 0;
}

/* mango.set_layout(mon_name, layout_name) */
static int lua_api_set_layout(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "set_layout");
    const char *mon_name    = luaL_checkstring(LL, 1);
    const char *layout_name = luaL_checkstring(LL, 2);

    Monitor *m = NULL, *iter;
    wl_list_for_each(iter, &mons, link) {
        if (iter->wlr_output &&
            strcmp(iter->wlr_output->name, mon_name) == 0) {
            m = iter;
            break;
        }
    }
    if (!m || !m->pertag) {
        fprintf(stderr, "[lua] set_layout: monitor '%s' not found\n", mon_name);
        return 0;
    }

    for (size_t i = 0; i < LENGTH(layouts); i++) {
        if (strcmp(layouts[i].name, layout_name) == 0) {
            uint32_t tag = m->pertag->curtag;
            m->pertag->ltidxs[tag] = &layouts[i];
            arrange(m, false, false);
            printstatus(IPC_WATCH_ARRANGGE);
            return 0;
        }
    }
    fprintf(stderr, "[lua] set_layout: layout '%s' not found\n", layout_name);
    return 0;
}

/* -------------------------------------------------------------------------
 * Hook registration: mango.on(event_name, callback_fn) -> handle
 *                    mango.off(handle) -> boolean
 * ---------------------------------------------------------------------- */

/* Map an event name to its hook id, or -1 if the name is unknown. */
static int lua_hook_id_of(const char *event) {
    if      (strcmp(event, "on_client_map")     == 0) return HOOK_CLIENT_MAP;
    else if (strcmp(event, "on_client_unmap")   == 0) return HOOK_CLIENT_UNMAP;
    else if (strcmp(event, "on_client_destroy") == 0) return HOOK_CLIENT_DESTROY;
    else if (strcmp(event, "on_focus_change")   == 0) return HOOK_FOCUS_CHANGE;
    else if (strcmp(event, "on_status_change")  == 0) return HOOK_STATUS_CHANGE;
    else if (strcmp(event, "on_rule")           == 0) return HOOK_ON_RULE;
    else if (strcmp(event, "on_config_reload")  == 0) return HOOK_CONFIG_RELOAD;
    else if (strcmp(event, "on_before_reload")  == 0) return HOOK_BEFORE_RELOAD;
    else if (strcmp(event, "on_tag_view")       == 0) return HOOK_TAG_VIEW;
    else if (strcmp(event, "on_client_resize")  == 0) return HOOK_CLIENT_RESIZE;
    return -1;
}

/* mango.on(event, fn) -> handle
 *
 * Appends. Handlers fire in registration order and each runs under its own
 * lua_pcall, so one raising handler does not suppress the rest. Returns an
 * opaque handle for mango.off; the handle is meaningless after a reload.
 * Returns nil and registers nothing when the event name is unknown or every
 * slot is in use. */
static int lua_api_on(lua_State *LL) {
    const char *event = luaL_checkstring(LL, 1);
    luaL_checktype(LL, 2, LUA_TFUNCTION);

    int hook_id = lua_hook_id_of(event);
    if (hook_id < 0) {
        fprintf(stderr, "[lua] on: unknown event '%s'\n", event);
        lua_pushnil(LL);
        return 1;
    }

    int slot = lua_hook_used[hook_id];
    if (slot >= LUA_HOOK_SLOTS) {
        fprintf(stderr, "[lua] on: all %d handler slots for '%s' in use\n",
                LUA_HOOK_SLOTS, event);
        lua_pushnil(LL);
        return 1;
    }

    uint32_t gen = ++lua_hook_seq[hook_id];
    lua_pushvalue(LL, 2);
    lua_hook_refs[hook_id][slot].lua_ref    = luaL_ref(LL, LUA_REGISTRYINDEX);
    lua_hook_refs[hook_id][slot].generation = gen;
    lua_hook_used[hook_id] = slot + 1;

    lua_pushinteger(LL, (lua_Integer)HOOK_HANDLE_ENCODE(hook_id, gen));
    return 1;
}

/* mango.off(handle) -> boolean
 *
 * Removes exactly the handler the handle names, then compacts the row so the
 * survivors keep firing in registration order. A stale, already-removed or
 * malformed handle returns false and touches nothing: generations are unique
 * within an event and never reused, so a handle can only ever match the one
 * handler it was minted for.
 *
 * Removing a handler while its event is being dispatched takes effect from
 * the next dispatch. The dispatch loop snapshots the handler functions before
 * it starts, so the current round is unaffected either way. */
static int lua_api_off(lua_State *LL) {
    uint64_t handle  = (uint64_t)luaL_checkinteger(LL, 1);
    uint32_t hook_id = HOOK_HANDLE_ID(handle);
    uint32_t gen     = HOOK_HANDLE_GEN(handle);

    if (handle == 0 || hook_id >= (uint32_t)HOOK_COUNT || gen == 0) {
        lua_pushboolean(LL, 0);
        return 1;
    }

    int used = lua_hook_used[hook_id];
    for (int i = 0; i < used; i++) {
        if (lua_hook_refs[hook_id][i].generation != gen) continue;

        luaL_unref(LL, LUA_REGISTRYINDEX, lua_hook_refs[hook_id][i].lua_ref);
        memmove(&lua_hook_refs[hook_id][i], &lua_hook_refs[hook_id][i + 1],
                (size_t)(used - i - 1) * sizeof(lua_hook_refs[hook_id][0]));
        lua_hook_refs[hook_id][used - 1].lua_ref    = LUA_NOREF;
        lua_hook_refs[hook_id][used - 1].generation = 0;
        lua_hook_used[hook_id] = used - 1;

        lua_pushboolean(LL, 1);
        return 1;
    }

    lua_pushboolean(LL, 0);
    return 1;
}

/* -------------------------------------------------------------------------
 * Keybind registration: mango.bind(mod_key_string, callback_fn)
 *
 * Modifier string examples: "SUPER+S", "SUPER+SHIFT+Return", "ALT+F4"
 * Supported modifier names: SUPER, ALT, CTRL, SHIFT
 * Key name: any xkb_keysym name (passed to xkb_keysym_from_name)
 * ---------------------------------------------------------------------- */
static int lua_api_bind(lua_State *LL) {
    const char *binding = luaL_checkstring(LL, 1);
    luaL_checktype(LL, 2, LUA_TFUNCTION);

    if (lua_keybind_count >= LUA_KEYBIND_MAX) {
        fprintf(stderr, "[lua] bind: keybind table full\n");
        return 0;
    }

    /* Parse the modifier+key string */
    uint32_t mod = 0;
    char buf[128];
    strncpy(buf, binding, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    xkb_keysym_t sym = XKB_KEY_NoSymbol;
    char *saveptr = NULL;
    char *tok = strtok_r(buf, "+", &saveptr);
    while (tok) {
        if      (strcasecmp(tok, "SUPER") == 0)  mod |= WLR_MODIFIER_LOGO;
        else if (strcasecmp(tok, "ALT")   == 0)  mod |= WLR_MODIFIER_ALT;
        else if (strcasecmp(tok, "CTRL")  == 0)  mod |= WLR_MODIFIER_CTRL;
        else if (strcasecmp(tok, "SHIFT") == 0)  mod |= WLR_MODIFIER_SHIFT;
        else {
            /* Must be the key name */
            sym = xkb_keysym_from_name(tok, XKB_KEYSYM_CASE_INSENSITIVE);
            if (sym == XKB_KEY_NoSymbol) {
                fprintf(stderr, "[lua] bind: unknown key '%s' in '%s'\n",
                        tok, binding);
                return 0;
            }
        }
        tok = strtok_r(NULL, "+", &saveptr);
    }

    if (sym == XKB_KEY_NoSymbol) {
        fprintf(stderr, "[lua] bind: no key found in binding '%s'\n", binding);
        return 0;
    }

    /* Free existing binding for this combo if any */
    for (int i = 0; i < lua_keybind_count; i++) {
        if (lua_keybinds[i].mod == mod && lua_keybinds[i].sym == sym) {
            if (lua_keybinds[i].lua_ref != LUA_NOREF)
                luaL_unref(LL, LUA_REGISTRYINDEX, lua_keybinds[i].lua_ref);
            lua_pushvalue(LL, 2);
            lua_keybinds[i].lua_ref = luaL_ref(LL, LUA_REGISTRYINDEX);
            return 0;
        }
    }

    /* New binding */
    lua_pushvalue(LL, 2);
    lua_keybinds[lua_keybind_count].mod     = mod;
    lua_keybinds[lua_keybind_count].sym     = sym;
    lua_keybinds[lua_keybind_count].lua_ref = luaL_ref(LL, LUA_REGISTRYINDEX);
    lua_keybind_count++;
    return 0;
}


/* =========================================================================
 * Tier 2 API — Timer, config R/W, client-by-PID
 * Tier 3 API — Opacity, setenv, get_clients_by_appid
 * ======================================================================== */

/* -------------------------------------------------------------------------
 * Timer API
 *
 * LuaTimer: fixed array of LUA_TIMER_MAX slots.  timer_id is 1-based index.
 * repeat_ms = 0 means one-shot; > 0 means auto-rearm every repeat_ms ms.
 * ---------------------------------------------------------------------- */
#define LUA_TIMER_MAX 16

typedef struct {
    struct wl_event_source *source;
    int      lua_ref;   /* LUA_NOREF = free slot */
    int      repeat_ms; /* 0 = one-shot */
    int      id;        /* 1-based slot index */
} LuaTimer;

static LuaTimer lua_timers[LUA_TIMER_MAX];

static int lua_timer_callback(void *data) {
    LuaTimer *t = (LuaTimer *)data;
    if (!L || t->lua_ref == LUA_NOREF) return 0;

    lua_rawgeti(L, LUA_REGISTRYINDEX, t->lua_ref);
    if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        fprintf(stderr, "[lua] timer[%d] error: %s\n", t->id,
                lua_tostring(L, -1));
        lua_pop(L, 1);
    }

    if (t->repeat_ms > 0) {
        /* re-arm */
        wl_event_source_timer_update(t->source, t->repeat_ms);
    } else {
        /* one-shot: release ref and mark slot free */
        luaL_unref(L, LUA_REGISTRYINDEX, t->lua_ref);
        t->lua_ref = LUA_NOREF;
        t->source  = NULL;
    }
    return 0;
}

/* mango.timer(seconds, callback [, repeat])
 * seconds  — delay before first fire (float, converted to ms)
 * callback — Lua function
 * repeat   — (optional) true -> repeat at same interval; a number -> repeat
 *             interval in seconds; false/nil -> one-shot
 * Returns timer_id (integer) on success, nil on failure.
 */
static int lua_api_timer(lua_State *LL) {
    double seconds = luaL_checknumber(LL, 1);
    luaL_checktype(LL, 2, LUA_TFUNCTION);

    int repeat_ms = 0;
    if (lua_gettop(LL) >= 3) {
        if (lua_isboolean(LL, 3)) {
            if (lua_toboolean(LL, 3))
                repeat_ms = (int)(seconds * 1000.0);
        } else if (lua_type(LL, 3) == LUA_TNUMBER) {
            repeat_ms = (int)(lua_tonumber(LL, 3) * 1000.0);
            if (repeat_ms < 1) repeat_ms = 1;
        }
    }

    /* find a free slot */
    int slot = -1;
    for (int i = 0; i < LUA_TIMER_MAX; i++) {
        if (lua_timers[i].lua_ref == LUA_NOREF) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        fprintf(stderr, "[lua] timer: all %d timer slots in use\n",
                LUA_TIMER_MAX);
        lua_pushnil(LL);
        return 1;
    }

    int delay_ms = (int)(seconds * 1000.0);
    if (delay_ms < 1) delay_ms = 1;

    /* event_loop is the static wl_event_loop* global from mango.c */
    struct wl_event_source *src =
        wl_event_loop_add_timer(event_loop, lua_timer_callback,
                                &lua_timers[slot]);
    if (!src) {
        fprintf(stderr, "[lua] timer: wl_event_loop_add_timer failed\n");
        lua_pushnil(LL);
        return 1;
    }
    wl_event_source_timer_update(src, delay_ms);

    lua_pushvalue(LL, 2); /* push callback */
    lua_timers[slot].lua_ref   = luaL_ref(LL, LUA_REGISTRYINDEX);
    lua_timers[slot].source    = src;
    lua_timers[slot].repeat_ms = repeat_ms;
    lua_timers[slot].id        = slot + 1;

    lua_pushinteger(LL, (lua_Integer)(slot + 1));
    return 1;
}

/* mango.timer_cancel(timer_id) */
static int lua_api_timer_cancel(lua_State *LL) {
    int id = (int)luaL_checkinteger(LL, 1);
    if (id < 1 || id > LUA_TIMER_MAX) {
        fprintf(stderr, "[lua] timer_cancel: bad id %d\n", id);
        return 0;
    }
    int slot = id - 1;
    LuaTimer *t = &lua_timers[slot];
    if (t->lua_ref == LUA_NOREF) return 0; /* already freed */

    if (t->source) {
        wl_event_source_remove(t->source);
        t->source = NULL;
    }
    luaL_unref(LL, LUA_REGISTRYINDEX, t->lua_ref);
    t->lua_ref   = LUA_NOREF;
    t->repeat_ms = 0;
    return 0;
}

/* Read an integer argument and clamp it into [lo,hi].
 *
 * lua_Integer is 64 bits wide, so narrowing to int32_t before comparing would
 * wrap a large value into range instead of saturating: set_config("borderpx",
 * 4294967296) has to clamp to 200, not to 0. Comparing at lua_Integer width and
 * narrowing afterwards is what makes that true. It also keeps the argument out
 * of CLAMP_INT, which evaluates its first operand three times.
 * ---------------------------------------------------------------------- */
static int32_t lua_config_clamped_int(lua_State *LL, int idx, int32_t lo,
                                      int32_t hi) {
    lua_Integer v = luaL_checkinteger(LL, idx);
    if (v < (lua_Integer)lo) return lo;
    if (v > (lua_Integer)hi) return hi;
    return (int32_t)v;
}

/* -------------------------------------------------------------------------
 * Runtime config read / write
 *
 * Supported keys: gappih, gappiv, gappoh, gappov, borderpx,
 *   sloppyfocus, animations, border_radius, focused_opacity,
 *   unfocused_opacity, and the twelve per-edge border widths
 *   {borderpx,focusborderpx,urgentborderpx}_{top,right,bottom,left}.
 *
 * Every key is a scalar, so the flat strcmp chain and get_config's return
 * type stay as they were. Reading "borderpx" returns the top edge, which is
 * the first value of the CSS order; read the per-edge keys when the four may
 * differ.
 *
 * Writes go through the same clamp as the config file. set_config writes the
 * raw spec and calls resolve_border_widths(), so a change to borderpx still
 * reaches the focus and urgent widths that inherit from it, then
 * reapply_property() pushes the result onto live windows.
 * ---------------------------------------------------------------------- */
static int lua_api_get_config(lua_State *LL) {
    const char *key = luaL_checkstring(LL, 1);

    if      (strcmp(key, "gappih")                == 0) lua_pushinteger(LL, (lua_Integer)config.gappih);
    else if (strcmp(key, "gappiv")                == 0) lua_pushinteger(LL, (lua_Integer)config.gappiv);
    else if (strcmp(key, "gappoh")                == 0) lua_pushinteger(LL, (lua_Integer)config.gappoh);
    else if (strcmp(key, "gappov")                == 0) lua_pushinteger(LL, (lua_Integer)config.gappov);
    else if (strcmp(key, "borderpx")              == 0) lua_pushinteger(LL, (lua_Integer)config.borderpx.top);
    else if (strcmp(key, "borderpx_top")          == 0) lua_pushinteger(LL, (lua_Integer)config.borderpx.top);
    else if (strcmp(key, "borderpx_right")        == 0) lua_pushinteger(LL, (lua_Integer)config.borderpx.right);
    else if (strcmp(key, "borderpx_bottom")       == 0) lua_pushinteger(LL, (lua_Integer)config.borderpx.bottom);
    else if (strcmp(key, "borderpx_left")         == 0) lua_pushinteger(LL, (lua_Integer)config.borderpx.left);
    else if (strcmp(key, "focusborderpx_top")     == 0) lua_pushinteger(LL, (lua_Integer)config.focusborderpx.top);
    else if (strcmp(key, "focusborderpx_right")   == 0) lua_pushinteger(LL, (lua_Integer)config.focusborderpx.right);
    else if (strcmp(key, "focusborderpx_bottom")  == 0) lua_pushinteger(LL, (lua_Integer)config.focusborderpx.bottom);
    else if (strcmp(key, "focusborderpx_left")    == 0) lua_pushinteger(LL, (lua_Integer)config.focusborderpx.left);
    else if (strcmp(key, "urgentborderpx_top")    == 0) lua_pushinteger(LL, (lua_Integer)config.urgentborderpx.top);
    else if (strcmp(key, "urgentborderpx_right")  == 0) lua_pushinteger(LL, (lua_Integer)config.urgentborderpx.right);
    else if (strcmp(key, "urgentborderpx_bottom") == 0) lua_pushinteger(LL, (lua_Integer)config.urgentborderpx.bottom);
    else if (strcmp(key, "urgentborderpx_left")   == 0) lua_pushinteger(LL, (lua_Integer)config.urgentborderpx.left);
    else if (strcmp(key, "sloppyfocus")           == 0) lua_pushboolean(LL, config.sloppyfocus);
    else if (strcmp(key, "animations")            == 0) lua_pushboolean(LL, config.animations);
    else if (strcmp(key, "border_radius")         == 0) lua_pushinteger(LL, (lua_Integer)config.border_radius);
    else if (strcmp(key, "focused_opacity")       == 0) lua_pushnumber(LL,  (lua_Number)config.focused_opacity);
    else if (strcmp(key, "unfocused_opacity")     == 0) lua_pushnumber(LL,  (lua_Number)config.unfocused_opacity);
    else {
        fprintf(stderr, "[lua] get_config: unknown key '%s'\n", key);
        lua_pushnil(LL);
    }
    return 1;
}

static int lua_api_set_config(lua_State *LL) {
    const char *key = luaL_checkstring(LL, 1);
    int need_arrange = 0;
    int need_border  = 0;

    if (strcmp(key, "gappih") == 0) {
        config.gappih = (uint32_t)lua_config_clamped_int(LL, 2, 0, 1000);
        need_arrange  = 1;
    } else if (strcmp(key, "gappiv") == 0) {
        config.gappiv = (uint32_t)lua_config_clamped_int(LL, 2, 0, 1000);
        need_arrange  = 1;
    } else if (strcmp(key, "gappoh") == 0) {
        config.gappoh = (uint32_t)lua_config_clamped_int(LL, 2, 0, 1000);
        need_arrange  = 1;
    } else if (strcmp(key, "gappov") == 0) {
        config.gappov = (uint32_t)lua_config_clamped_int(LL, 2, 0, 1000);
        need_arrange  = 1;
    } else if (strcmp(key, "borderpx") == 0) {
        config.borderpx_spec.group =
            client_bw_uniform(lua_config_clamped_int(LL, 2, 0, 200));
        config.borderpx_spec.group_set = true;
        need_border = 1;
    } else if (strcmp(key, "borderpx_top") == 0) {
        config.borderpx_spec.edge.top = lua_config_clamped_int(LL, 2, 0, 200);
        config.borderpx_spec.edge_mask |= BW_EDGE_TOP;
        need_border = 1;
    } else if (strcmp(key, "borderpx_right") == 0) {
        config.borderpx_spec.edge.right = lua_config_clamped_int(LL, 2, 0, 200);
        config.borderpx_spec.edge_mask |= BW_EDGE_RIGHT;
        need_border = 1;
    } else if (strcmp(key, "borderpx_bottom") == 0) {
        config.borderpx_spec.edge.bottom = lua_config_clamped_int(LL, 2, 0, 200);
        config.borderpx_spec.edge_mask |= BW_EDGE_BOTTOM;
        need_border = 1;
    } else if (strcmp(key, "borderpx_left") == 0) {
        config.borderpx_spec.edge.left = lua_config_clamped_int(LL, 2, 0, 200);
        config.borderpx_spec.edge_mask |= BW_EDGE_LEFT;
        need_border = 1;
    } else if (strcmp(key, "focusborderpx_top") == 0) {
        config.focusborderpx_spec.edge.top = lua_config_clamped_int(LL, 2, 0, 200);
        config.focusborderpx_spec.edge_mask |= BW_EDGE_TOP;
        need_border = 1;
    } else if (strcmp(key, "focusborderpx_right") == 0) {
        config.focusborderpx_spec.edge.right = lua_config_clamped_int(LL, 2, 0, 200);
        config.focusborderpx_spec.edge_mask |= BW_EDGE_RIGHT;
        need_border = 1;
    } else if (strcmp(key, "focusborderpx_bottom") == 0) {
        config.focusborderpx_spec.edge.bottom = lua_config_clamped_int(LL, 2, 0, 200);
        config.focusborderpx_spec.edge_mask |= BW_EDGE_BOTTOM;
        need_border = 1;
    } else if (strcmp(key, "focusborderpx_left") == 0) {
        config.focusborderpx_spec.edge.left = lua_config_clamped_int(LL, 2, 0, 200);
        config.focusborderpx_spec.edge_mask |= BW_EDGE_LEFT;
        need_border = 1;
    } else if (strcmp(key, "urgentborderpx_top") == 0) {
        config.urgentborderpx_spec.edge.top = lua_config_clamped_int(LL, 2, 0, 200);
        config.urgentborderpx_spec.edge_mask |= BW_EDGE_TOP;
        need_border = 1;
    } else if (strcmp(key, "urgentborderpx_right") == 0) {
        config.urgentborderpx_spec.edge.right = lua_config_clamped_int(LL, 2, 0, 200);
        config.urgentborderpx_spec.edge_mask |= BW_EDGE_RIGHT;
        need_border = 1;
    } else if (strcmp(key, "urgentborderpx_bottom") == 0) {
        config.urgentborderpx_spec.edge.bottom = lua_config_clamped_int(LL, 2, 0, 200);
        config.urgentborderpx_spec.edge_mask |= BW_EDGE_BOTTOM;
        need_border = 1;
    } else if (strcmp(key, "urgentborderpx_left") == 0) {
        config.urgentborderpx_spec.edge.left = lua_config_clamped_int(LL, 2, 0, 200);
        config.urgentborderpx_spec.edge_mask |= BW_EDGE_LEFT;
        need_border = 1;
    } else if (strcmp(key, "sloppyfocus") == 0) {
        config.sloppyfocus = lua_toboolean(LL, 2);
    } else if (strcmp(key, "animations") == 0) {
        config.animations = lua_toboolean(LL, 2);
    } else if (strcmp(key, "border_radius") == 0) {
        config.border_radius = lua_config_clamped_int(LL, 2, 0, 100);
        need_arrange = 1;
    } else if (strcmp(key, "focused_opacity") == 0) {
        config.focused_opacity = (float)luaL_checknumber(LL, 2);
    } else if (strcmp(key, "unfocused_opacity") == 0) {
        config.unfocused_opacity = (float)luaL_checknumber(LL, 2);
    } else {
        fprintf(stderr, "[lua] set_config: unknown key '%s'\n", key);
        return 0;
    }

    if (need_border) {
        /* Clamp to [0,200] the same way the config file path does, then push
         * the result onto every live window. Writing config.borderpx directly
         * left existing clients drawing a border around an unchanged content
         * box, which is visible corruption, not a no-op. */
        resolve_border_widths();
        reapply_property();
        need_arrange = 1;
    }

    if (need_arrange) {
        Monitor *m;
        wl_list_for_each(m, &mons, link)
            arrange(m, false, false);
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * Client PID lookup: mango.get_client_by_pid(pid)
 * Returns the first client whose pid matches, or nil.
 * ---------------------------------------------------------------------- */
static int lua_api_get_client_by_pid(lua_State *LL) {
    pid_t target = (pid_t)luaL_checkinteger(LL, 1);
    Client *c;
    wl_list_for_each(c, &clients, link) {
        if (c->pid == target) {
            lua_push_client(LL, c);
            return 1;
        }
    }
    lua_pushnil(LL);
    return 1;
}

/* =========================================================================
 * Tier 3 — Window opacity, setenv, get_clients_by_appid
 * ======================================================================== */

/* mango.set_opacity(handle, focused_opacity, unfocused_opacity)
 * Sets per-window opacity values.  Pass -1.0 to leave a value unchanged.
 */
static int lua_api_set_opacity(lua_State *LL) {
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    double   fo     = luaL_checknumber(LL, 2);
    double   uo     = luaL_checknumber(LL, 3);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] set_opacity: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }

    if (fo >= 0.0) c->focused_opacity   = (float)fo;
    if (uo >= 0.0) c->unfocused_opacity = (float)uo;

    /* Apply immediately based on current focus state */
    int is_focused = (selmon && selmon->sel == c);
    client_set_opacity(c, is_focused ? (double)c->focused_opacity
                                     : (double)c->unfocused_opacity);
    return 0;
}

/* mango.setenv(key, value)
 * Sets an environment variable inherited by spawned children.
 */
static int lua_api_setenv(lua_State *LL) {
    const char *key   = luaL_checkstring(LL, 1);
    const char *value = luaL_checkstring(LL, 2);
    if (setenv(key, value, 1) != 0)
        fprintf(stderr, "[lua] setenv('%s'): %s\n", key, strerror(errno));
    return 0;
}

/* mango.get_clients_by_appid(app_id)
 * Returns an array of all clients whose app_id matches the given string.
 */
static int lua_api_get_clients_by_appid(lua_State *LL) {
    const char *target = luaL_checkstring(LL, 1);
    lua_newtable(LL);
    int arr_idx = 1;
    Client *c;
    wl_list_for_each(c, &clients, link) {
        const char *appid = client_get_appid(c);
        if (appid && strcmp(appid, target) == 0) {
            lua_push_client(LL, c);
            lua_rawseti(LL, -2, arr_idx++);
        }
    }
    return 1;
}

/* =========================================================================
 * Stack reordering — needed for session restore to control master/stack
 * ======================================================================== */

/* mango.set_master(handle) — promote a window to master (front of tiling list).
 * Equivalent to the `zoom` dispatch but targeted at a specific window. */
static int lua_api_set_master(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "set_master");
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] set_master: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    if (c->isfloating) return 0; /* floating windows aren't in the tiling stack */

    wl_list_remove(&c->link);
    wl_list_insert(&clients, &c->link);
    if (c->mon)
        arrange(c->mon, false, false);
    return 0;
}

/* mango.swap_clients(handle_a, handle_b) — swap two windows' positions in
 * the tiling stack. Works for any two tiled windows on the same monitor. */
static int lua_api_swap_clients(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "swap_clients");
    uint64_t ha = (uint64_t)luaL_checkinteger(LL, 1);
    uint64_t hb = (uint64_t)luaL_checkinteger(LL, 2);
    Client *a = lua_handle_resolve(ha);
    Client *b = lua_handle_resolve(hb);
    if (!a || !b) {
        fprintf(stderr, "[lua] swap_clients: invalid handle(s)\n");
        return 0;
    }
    if (a == b) return 0;

    /* Swap positions in the wl_list by relinking */
    struct wl_list tmp;
    wl_list_insert(&a->link, &tmp);
    wl_list_remove(&a->link);
    wl_list_insert(&b->link, &a->link);
    wl_list_remove(&b->link);
    wl_list_insert(&tmp, &b->link);
    wl_list_remove(&tmp);

    if (a->mon) arrange(a->mon, false, false);
    if (b->mon && b->mon != a->mon) arrange(b->mon, false, false);
    return 0;
}

/* mango.insert_after(handle, after_handle) — insert window in the tiling
 * stack immediately after another window. Use with set_master() to build
 * exact stack ordering for session restore.
 * If after_handle is 0 or nil, inserts at front (same as set_master). */
static int lua_api_insert_after(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "insert_after");
    uint64_t h       = (uint64_t)luaL_checkinteger(LL, 1);
    uint64_t h_after = 0;
    if (lua_gettop(LL) >= 2 && !lua_isnil(LL, 2))
        h_after = (uint64_t)luaL_checkinteger(LL, 2);

    Client *c = lua_handle_resolve(h);
    if (!c) {
        fprintf(stderr, "[lua] insert_after: invalid handle\n");
        return 0;
    }

    wl_list_remove(&c->link);

    if (h_after == 0) {
        /* Insert at front = master */
        wl_list_insert(&clients, &c->link);
    } else {
        Client *after = lua_handle_resolve(h_after);
        if (!after) {
            /* Fallback: just put it at front */
            wl_list_insert(&clients, &c->link);
        } else {
            /* Insert c right after 'after' in the list */
            wl_list_insert(&after->link, &c->link);
        }
    }

    if (c->mon)
        arrange(c->mon, false, false);
    return 0;
}

/* -------------------------------------------------------------------------
 * Check Lua keybindings — called from keybinding() before the C dispatch loop
 * Returns 1 if the key was consumed by a Lua handler.
 * ---------------------------------------------------------------------- */
static int lua_check_keybinding(uint32_t mods, xkb_keysym_t sym) {
    if (!L) return 0;

    for (int i = 0; i < lua_keybind_count; i++) {
        if (lua_keybinds[i].lua_ref == LUA_NOREF)
            continue;
        if (CLEANMASK(lua_keybinds[i].mod) == CLEANMASK(mods) &&
            xkb_keysym_to_lower(lua_keybinds[i].sym) ==
                xkb_keysym_to_lower(sym)) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, lua_keybinds[i].lua_ref);
            if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
                fprintf(stderr, "[lua] keybind error: %s\n",
                        lua_tostring(L, -1));
                lua_pop(L, 1);
            }
            return 1; /* consumed */
        }
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * Hook firing helpers
 *
 * An event can carry up to LUA_HOOK_SLOTS handlers, so firing is a loop. Two
 * properties the single-handler code did not have to provide:
 *
 *   - Each handler runs under its own lua_pcall and the loop continues past a
 *     failure. One broken plugin must not silence the others.
 *   - The loop iterates a snapshot of the handler *functions*, pushed onto the
 *     stack before the first call, not the registry refs. A handler is allowed
 *     to call mango.on or mango.off; that churns the registry free list, and
 *     re-reading a ref mid-loop could then fetch a value that has been freed
 *     and reissued. Copying the functions up front removes the hazard, at the
 *     price of a removal taking effect only from the next dispatch.
 *
 * The lua_in_hook reentrancy guard is set around the whole loop, not per
 * handler, so a handler cannot re-enter the same event through a compositor
 * call halfway through the list.
 * ---------------------------------------------------------------------- */

typedef struct {
    lua_State  *L;
    const char *name;  /* event name, for error messages */
    int         base;  /* stack top before the snapshot */
    int         count; /* handlers snapshotted */
    int         index; /* 1-based cursor into the snapshot */
} LuaHookRun;

/* Snapshot the live handlers for hook_id onto LL's stack. Returns 0 (nothing
 * pushed, nothing to do) when the event has no handlers or the stack cannot be
 * grown. On success the caller must finish with lua_hook_end(). */
static int lua_hook_begin(LuaHookRun *r, lua_State *LL, int hook_id,
                          const char *name) {
    r->L     = LL;
    r->name  = name;
    r->base  = LL ? lua_gettop(LL) : 0;
    r->count = 0;
    r->index = 0;

    if (!LL || hook_id < 0 || hook_id >= HOOK_COUNT) return 0;
    /* Room for the snapshot, plus a handler copy, its arguments, a return
     * value, and the four extra slots lua_next needs while lua_fire_rule_hook
     * merges an override table. Peak measured at 22 above base with all 16
     * slots live; 16 spare keeps the margin honest if an event gains an
     * argument. */
    if (!lua_checkstack(LL, LUA_HOOK_SLOTS + 16)) {
        fprintf(stderr, "[lua] %s: cannot grow Lua stack, event dropped\n",
                name);
        return 0;
    }
    /* The row is packed and ordered, so this is registration order. */
    for (int i = 0; i < lua_hook_used[hook_id]; i++) {
        lua_rawgeti(LL, LUA_REGISTRYINDEX, lua_hook_refs[hook_id][i].lua_ref);
        r->count++;
    }
    if (r->count == 0) return 0;
    return 1;
}

/* Push the next handler, ready for its arguments. Returns 0 when the snapshot
 * is exhausted. */
static int lua_hook_next(LuaHookRun *r) {
    if (r->index >= r->count) return 0;
    r->index++;
    lua_pushvalue(r->L, r->base + r->index);
    return 1;
}

/* Call the handler pushed by lua_hook_next. Returns 1 on success with
 * nresults values on the stack, 0 on error with the message already reported
 * and popped. Never propagates a Lua error into the compositor. */
static int lua_hook_call(LuaHookRun *r, int nargs, int nresults) {
    if (lua_pcall(r->L, nargs, nresults, 0) == LUA_OK) return 1;
    /* error(t) with a non-string t leaves a value lua_tostring cannot convert,
     * and it returns NULL rather than raising. Name the type instead of
     * handing NULL to printf. */
    const char *msg = lua_tostring(r->L, -1);
    fprintf(stderr, "[lua] %s handler %d/%d error: %s\n", r->name, r->index,
            r->count, msg ? msg : luaL_typename(r->L, -1));
    lua_pop(r->L, 1);
    return 0;
}

/* Drop the snapshot and anything a handler left behind. */
static void lua_hook_end(LuaHookRun *r) { lua_settop(r->L, r->base); }

/* Event names, indexed by hook id. Used for error reporting. */
static const char *const lua_hook_names[HOOK_COUNT] = {
    [HOOK_CLIENT_MAP]     = "on_client_map",
    [HOOK_CLIENT_UNMAP]   = "on_client_unmap",
    [HOOK_CLIENT_DESTROY] = "on_client_destroy",
    [HOOK_FOCUS_CHANGE]   = "on_focus_change",
    [HOOK_STATUS_CHANGE]  = "on_status_change",
    [HOOK_ON_RULE]        = "on_rule",
    [HOOK_CONFIG_RELOAD]  = "on_config_reload",
    [HOOK_BEFORE_RELOAD]  = "on_before_reload",
    [HOOK_TAG_VIEW]       = "on_tag_view",
    [HOOK_CLIENT_RESIZE]  = "on_client_resize",
};

/* Fire a hook that takes a single Client* argument (or nil).
 * Reentrancy guard: if we're already inside a hook, skip to prevent
 * infinite recursion (e.g., Lua hook calls mango.focus() -> focusclient()
 * -> lua_fire_focus_hook() -> Lua hook calls mango.focus() -> ...). */
static void lua_fire_hook(int hook_id, Client *c) {
    LuaHookRun r;
    if (!L || lua_in_hook) return;
    if (hook_id < 0 || hook_id >= HOOK_COUNT) return;
    if (!lua_hook_begin(&r, L, hook_id, lua_hook_names[hook_id])) return;

    lua_in_hook = 1;
    while (lua_hook_next(&r)) {
        if (c)
            lua_push_client(L, c);
        else
            lua_pushnil(L);
        lua_hook_call(&r, 1, 0);
    }
    lua_in_hook = 0;
    lua_hook_end(&r);
}

/* -------------------------------------------------------------------------
 * on_client_resize queue (T092)
 *
 * client_resize_notify_tick() decides WHEN the event is owed; this decides
 * WHERE it is delivered. It cannot be delivered where it is decided, because
 * that is inside mango.c's `wl_list_for_each(c, &clients, link)` over
 * client_draw_frame() - the unsafe walk lua_in_paint exists for (T068).
 *
 * So the tick queues a handle and rendermon() calls the flush once the walk is
 * over. Handles, not pointers: a handler that destroys another queued client
 * leaves a handle that lua_handle_resolve() reports as dead, and the entry is
 * skipped. The queue is drained before the first handler runs, so a handler
 * that moves a window cannot append to the batch it is being called from and
 * spin here; that resize is a later frame's event.
 *
 * Overflow defers rather than drops: the tick keeps the event owed and tries
 * again on a later frame. It says so once. Dropping would be the FR-027
 * failure in reverse - the throttle is meant to delay work, not lose events.
 * ---------------------------------------------------------------------- */
#define LUA_RESIZE_QUEUE_MAX 64
static uint64_t lua_resize_queue[LUA_RESIZE_QUEUE_MAX];
static int      lua_resize_queue_len;
static bool     lua_resize_queue_warned;

/* Whether the event has any handler at all. client_resize_notify_tick() asks
 * before it does any bookkeeping, so an unwatched event costs one array read
 * per client per frame and nothing else. */
static bool lua_wants_client_resize(void) {
    return L != NULL && lua_hook_used[HOOK_CLIENT_RESIZE] > 0;
}

/* True when the event is now this frame's batch, false when the caller should
 * keep owing it. See client_resize_notify_tick(). */
static bool lua_queue_client_resize(Client *c) {
    if (!c || !lua_wants_client_resize()) return false;

    /* Handles are assigned lazily, by lua_push_client(), so a window that no
     * script has looked at yet has none. Allocate one the same way rather
     * than dropping the event: this was measured as a silent no-delivery,
     * with the tick queueing nothing at all. */
    uint64_t h = lua_handle_of(c);
    if (h == 0) h = lua_handle_alloc(c);
    if (h == 0) return false; /* table full; lua_handle_alloc already said so */

    for (int i = 0; i < lua_resize_queue_len; i++)
        if (lua_resize_queue[i] == h) return true; /* already in this batch */

    if (lua_resize_queue_len >= LUA_RESIZE_QUEUE_MAX) {
        if (!lua_resize_queue_warned) {
            fprintf(stderr,
                    "[lua] on_client_resize: more than %d clients settled in "
                    "one frame; the rest are deferred to a later frame\n",
                    LUA_RESIZE_QUEUE_MAX);
            lua_resize_queue_warned = true;
        }
        return false;
    }
    lua_resize_queue[lua_resize_queue_len++] = h;
    return true;
}

static void lua_flush_client_resize(void) {
    if (lua_resize_queue_len == 0) return;

    uint64_t batch[LUA_RESIZE_QUEUE_MAX];
    int n = lua_resize_queue_len;
    memcpy(batch, lua_resize_queue, (size_t)n * sizeof(batch[0]));
    lua_resize_queue_len = 0;

    for (int i = 0; i < n; i++) {
        Client *c = lua_handle_resolve(batch[i]);
        if (!c) continue; /* destroyed by an earlier handler in this batch */
        lua_fire_hook(HOOK_CLIENT_RESIZE, c);
    }
}

/* Fire the focus change hook: passes (new_client, old_client). */
static void lua_fire_focus_hook(Client *new_c, Client *old_c) {
    LuaHookRun r;
    if (!L || lua_in_hook) return;
    if (!lua_hook_begin(&r, L, HOOK_FOCUS_CHANGE, "on_focus_change")) return;

    lua_in_hook = 1;
    while (lua_hook_next(&r)) {
        lua_push_client(L, new_c); /* may push nil */
        lua_push_client(L, old_c); /* may push nil */
        lua_hook_call(&r, 2, 0);
    }
    lua_in_hook = 0;
    lua_hook_end(&r);
}

/* Fire the destroy hook: passes (app_id, title, pid) strings/int since the
 * Client* is about to be freed. Caller must capture these before free(c). */
static void lua_fire_destroy_hook(const char *appid, const char *title,
                                   pid_t pid) {
    LuaHookRun r;
    if (!L || lua_in_hook) return;
    if (!lua_hook_begin(&r, L, HOOK_CLIENT_DESTROY, "on_client_destroy"))
        return;

    lua_in_hook = 1;
    while (lua_hook_next(&r)) {
        lua_pushstring(L, appid ? appid : "");
        lua_pushstring(L, title ? title : "");
        lua_pushinteger(L, (lua_Integer)pid);
        lua_hook_call(&r, 3, 0);
    }
    lua_in_hook = 0;
    lua_hook_end(&r);
}

/* Fire the status change hook (no arguments). */
static void lua_fire_hook_status(void) {
    LuaHookRun r;
    if (!L || lua_in_hook) return;
    if (!lua_hook_begin(&r, L, HOOK_STATUS_CHANGE, "on_status_change")) return;

    lua_in_hook = 1;
    while (lua_hook_next(&r))
        lua_hook_call(&r, 0, 0);
    lua_in_hook = 0;
    lua_hook_end(&r);
}

/* Fire the tag view hook: passes (monitor_table, new_tags, old_tags).
 * Called from view_in_mon() in mango.c after the tag bitmask on the monitor
 * actually changes. Guarded by lua_in_hook to prevent a Lua handler that
 * calls view_tag/set_tags from recursing back into itself. */
static void lua_fire_tag_view_hook(Monitor *m, uint32_t new_tags,
                                    uint32_t old_tags) {
    LuaHookRun r;
    if (!L || lua_in_hook) return;
    if (!m) return;
    if (!lua_hook_begin(&r, L, HOOK_TAG_VIEW, "on_tag_view")) return;

    lua_in_hook = 1;
    while (lua_hook_next(&r)) {
        lua_push_monitor(L, m);
        lua_pushinteger(L, (lua_Integer)new_tags);
        lua_pushinteger(L, (lua_Integer)old_tags);
        lua_hook_call(&r, 3, 0);
    }
    lua_in_hook = 0;
    lua_hook_end(&r);
}

/* -------------------------------------------------------------------------
 * IPC -> Lua bridge: "mmsg dispatch lua,<func_name>[,arg2...]"
 * Called from handle_command() in ipc/ipc.h (same TU). tokens[0] == "lua",
 * tokens[1] is a global Lua function name, tokens[2..] are string args.
 * Wrapped in the lua_in_hook reentrancy guard (the old dwl-ipc bridge was
 * not — IPC-entered Lua can call compositor APIs that fire hooks).
 * All errors are reported as JSON and never propagate into the compositor.
 * ---------------------------------------------------------------------- */
static void lua_ipc_dispatch(int client_fd, char **tokens, int token_count) {
    if (!L) {
        send_static_json(client_fd,
                         "{\"success\":false,\"error\":\"lua not available\"}\n");
        return;
    }
    if (token_count < 2 || !tokens[1] || !*tokens[1]) {
        send_static_json(client_fd,
                         "{\"success\":false,\"error\":\"missing function name\"}\n");
        return;
    }

    lua_getglobal(L, tokens[1]);
    if (!lua_isfunction(L, -1)) {
        lua_pop(L, 1);
        send_static_json(client_fd,
                         "{\"success\":false,\"error\":\"not a global function\"}\n");
        return;
    }

    int nargs = 0;
    for (int i = 2; i < token_count; i++) {
        if (tokens[i] && *tokens[i]) {
            lua_pushstring(L, tokens[i]);
            nargs++;
        }
    }

    lua_in_hook = 1;
    int rc = lua_pcall(L, nargs, 0, 0);
    lua_in_hook = 0;
    if (rc != LUA_OK) {
        fprintf(stderr, "[lua] ipc call '%s' error: %s\n",
                tokens[1], lua_tostring(L, -1));
        lua_pop(L, 1);
        send_static_json(client_fd,
                         "{\"success\":false,\"error\":\"lua error, see compositor stderr\"}\n");
        return;
    }
    send_static_json(client_fd, "{\"success\":true}\n");
}

/* -------------------------------------------------------------------------
 * Helper: find monitor by name. Returns NULL if not found.
 * Defined here (before lua_fire_rule_hook) so it's visible to all callers.
 * ---------------------------------------------------------------------- */
static Monitor *lua_find_monitor(const char *name) {
    Monitor *m;
    wl_list_for_each(m, &mons, link) {
        if (m->wlr_output && strcmp(m->wlr_output->name, name) == 0)
            return m;
    }
    return NULL;
}

/* -------------------------------------------------------------------------
 * lua_fire_rule_hook(Client *c)
 *
 * Fire the on_rule hook AFTER C rules have been applied.  The Lua callback
 * receives a client table and may return a table of overrides.
 *
 * Supported return-table fields:
 *   is_floating       bool   → c->isfloating
 *   tags              uint32 → c->tags
 *   monitor           string → find monitor by name, call setmon();
 *                              also persisted on c->rule_target_monitor so
 *                              fullscreennotify() can relocate on request.
 *   geom              {x,y,w,h} → c->geom (initial tiled-geometry request)
 *   float_geom        {x,y,w,h} → c->float_geom (only if c->isfloating)
 *   is_fullscreen     bool   → c->isfullscreen (via setfullscreen)
 *   is_overlay        bool   → c->isoverlay
 *   is_global         bool   → c->isglobal
 *   focused_opacity   float  → c->focused_opacity
 *   unfocused_opacity float  → c->unfocused_opacity
 *   noblur            bool   → c->noblur
 *   nofocus           bool   → c->nofocus
 *
 * With several handlers registered, every handler runs and may return an
 * override table or nil. The tables are merged field by field into one result,
 * a later handler's field winning, and the merged result is applied once — so
 * there is still exactly one setmon() and one arrange() no matter how many
 * handlers there are. `geom` and `float_geom` are replaced whole rather than
 * deep-merged: a shallow key copy gives that for free, and a partial geometry
 * from a later handler is meant to stand alone, not to inherit half of an
 * earlier one.
 *
 * NOT guarded by lua_in_hook — applyrules fires once per map, not re-entrant.
 * Re-fire from updatetitle/updateappid is expected; idempotency is the
 * Lua rule DSL's responsibility (see assets/util/rules.lua).
 * ---------------------------------------------------------------------- */

/* Shallow-copy every key of the table at `src` over the table at `dst`, both
 * absolute stack indices. Later calls overwrite earlier keys, which is the
 * "later handler wins" rule; copying values by reference is what replaces
 * geom / float_geom whole instead of deep-merging them. */
static void lua_table_merge_into(lua_State *LL, int dst, int src) {
    lua_pushnil(LL);
    while (lua_next(LL, src)) {
        /* stack: key, value */
        lua_pushvalue(LL, -2); /* key */
        lua_pushvalue(LL, -2); /* value */
        lua_rawset(LL, dst);
        lua_pop(LL, 1); /* drop value, leave key for lua_next */
    }
}

/* Read {x,y,w,h} from the table at the top of the stack into a wlr_box,
 * defaulting each missing field to the box's current value. */
static void lua_read_box(lua_State *LL, struct wlr_box *box) {
    lua_getfield(LL, -1, "x");
    int bx = (int)luaL_optinteger(LL, -1, box->x);
    lua_pop(LL, 1);
    lua_getfield(LL, -1, "y");
    int by = (int)luaL_optinteger(LL, -1, box->y);
    lua_pop(LL, 1);
    lua_getfield(LL, -1, "w");
    int bw = (int)luaL_optinteger(LL, -1, box->width);
    lua_pop(LL, 1);
    lua_getfield(LL, -1, "h");
    int bh = (int)luaL_optinteger(LL, -1, box->height);
    lua_pop(LL, 1);
    box->x      = bx;
    box->y      = by;
    box->width  = bw;
    box->height = bh;
}

static void lua_fire_rule_hook(Client *c) {
    LuaHookRun r;
    if (!L) return;
    if (!lua_hook_begin(&r, L, HOOK_ON_RULE, "on_rule")) return;

    /* Accumulator for the merged overrides. It sits above the snapshot, so
     * lua_hook_next's base+index arithmetic is unaffected, and lua_hook_end
     * discards it with everything else. */
    lua_newtable(L);
    int merged = lua_gettop(L);
    int any    = 0;

    while (lua_hook_next(&r)) {
        lua_push_client(L, c);
        if (!lua_hook_call(&r, 1, 1)) continue; /* error already reported */
        if (lua_istable(L, -1)) {
            lua_table_merge_into(L, merged, lua_gettop(L));
            any = 1;
        }
        lua_pop(L, 1); /* the handler's return value */
    }

    if (!any) {
        lua_hook_end(&r);
        return;
    }

    /* Apply the merged table once. Field order matters in one place:
     * is_floating is read before float_geom, because float_geom is only
     * honoured for a floating client. */

    lua_getfield(L, merged, "is_floating");
    if (lua_isboolean(L, -1))
        c->isfloating = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, merged, "tags");
    if (lua_type(L, -1) == LUA_TNUMBER) {
        uint32_t new_tags = (uint32_t)lua_tointeger(L, -1);
        if (new_tags)
            c->tags = new_tags;
    }
    lua_pop(L, 1);

    lua_getfield(L, merged, "monitor");
    if (lua_isstring(L, -1)) {
        const char *mon_name = lua_tostring(L, -1);
        /* Persist so fullscreennotify() can honor a later request_fullscreen. */
        free(c->rule_target_monitor);
        c->rule_target_monitor = strdup(mon_name);
        Monitor *m = lua_find_monitor(mon_name);
        if (m && m != c->mon)
            setmon(c, m, c->tags, false);
        else if (!m)
            fprintf(stderr, "[lua] on_rule: monitor '%s' not found\n", mon_name);
    }
    lua_pop(L, 1);

    lua_getfield(L, merged, "geom");
    if (lua_istable(L, -1))
        lua_read_box(L, &c->geom);
    lua_pop(L, 1);

    lua_getfield(L, merged, "float_geom");
    if (lua_istable(L, -1) && c->isfloating)
        lua_read_box(L, &c->float_geom);
    lua_pop(L, 1);

    lua_getfield(L, merged, "is_fullscreen");
    if (lua_isboolean(L, -1))
        c->isfullscreen = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, merged, "is_overlay");
    if (lua_isboolean(L, -1))
        c->isoverlay = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, merged, "is_global");
    if (lua_isboolean(L, -1))
        c->isglobal = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, merged, "focused_opacity");
    if (lua_type(L, -1) == LUA_TNUMBER)
        c->focused_opacity = (float)lua_tonumber(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, merged, "unfocused_opacity");
    if (lua_type(L, -1) == LUA_TNUMBER)
        c->unfocused_opacity = (float)lua_tonumber(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, merged, "noblur");
    if (lua_isboolean(L, -1))
        c->noblur = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, merged, "nofocus");
    if (lua_isboolean(L, -1))
        c->nofocus = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_hook_end(&r); /* drops the merged table and the snapshot */

    /* Single arrange() after all mutations. setmon() above may have arranged
     * already — an extra arrange on the same monitor is cheap and simplifies
     * reasoning about the geom / float_geom / flag paths. */
    if (c->mon)
        arrange(c->mon, false, false);
}

/* -------------------------------------------------------------------------
 * lua_fire_config_reload_hook()
 *
 * Fire the on_config_reload hook and re-run init.lua so the Lua config
 * picks up any changes.  Clears all Lua keybinds and hooks first to
 * prevent stale bindings from accumulating on repeated reloads.
 * ---------------------------------------------------------------------- */
/* Clear all Lua hooks, keybinds, and timers — used before reload and on shutdown. */
static void lua_clear_all_registrations(void) {
    if (!L) return;

    for (int h = 0; h < HOOK_COUNT; h++)
        for (int i = 0; i < lua_hook_used[h]; i++)
            luaL_unref(L, LUA_REGISTRYINDEX, lua_hook_refs[h][i].lua_ref);
    lua_hook_slots_clear();
    for (int i = 0; i < lua_keybind_count; i++) {
        if (lua_keybinds[i].lua_ref != LUA_NOREF) {
            luaL_unref(L, LUA_REGISTRYINDEX, lua_keybinds[i].lua_ref);
            lua_keybinds[i].lua_ref = LUA_NOREF;
        }
        lua_keybinds[i].mod = 0;
        lua_keybinds[i].sym = 0;
    }
    lua_keybind_count = 0;
    for (int i = 0; i < LUA_TIMER_MAX; i++) {
        if (lua_timers[i].lua_ref != LUA_NOREF) {
            if (lua_timers[i].source) {
                wl_event_source_remove(lua_timers[i].source);
                lua_timers[i].source = NULL;
            }
            luaL_unref(L, LUA_REGISTRYINDEX, lua_timers[i].lua_ref);
            lua_timers[i].lua_ref = LUA_NOREF;
        }
    }
}

/* Register the mango.* API table into a Lua state.
 * Defined after lua_mango_api[] — forward-declared here. */
static void lua_register_mango_api(lua_State *LL);

/* Default init.lua ships here; provides the plugin auto-loader when the user
 * has no init.lua of their own. MANGODATADIR is set by meson to $prefix/share/mango. */
#ifndef MANGODATADIR
#define MANGODATADIR "/usr/share/mango"
#endif

/* Load (or reload) init.lua into a FRESH Lua state.
 * Search order:
 *   1. $HOME/.config/mango/lua/init.lua (user)
 *   2. MANGODATADIR/lua/init.lua.default (system fallback, ships plugin loader)
 * If neither exists, returns 0 (not an error, just no Lua config loaded).
 * Returns 1 on success, 0 on failure. On failure the old state is preserved. */
static int lua_load_init_script(void) {
    const char *home = getenv("HOME");
    if (!home) return 0;

    char user_init[512];
    char default_init[512];
    snprintf(user_init, sizeof(user_init),
             "%s/.config/mango/lua/init.lua", home);
    snprintf(default_init, sizeof(default_init),
             "%s/lua/init.lua.default", MANGODATADIR);

    const char *init_path = NULL;
    if (access(user_init, R_OK) == 0)
        init_path = user_init;
    else if (access(default_init, R_OK) == 0)
        init_path = default_init;
    else
        return 0; /* no init.lua at all — not an error */

    /* Create a NEW Lua state and try loading init.lua in it.
     * If it fails, we keep the old state intact. */
    lua_State *L_new = luaL_newstate();
    if (!L_new) {
        fprintf(stderr, "[lua] reload: failed to create new Lua state\n");
        return 0;
    }

    luaL_openlibs(L_new);

    /* Register mango API table in the new state */
    lua_register_mango_api(L_new);

    /* Set up package.path — include plain files and directory-style modules
     * (foo/init.lua) so require "plugins.foo" resolves either way. Also add
     * the system MANGODATADIR/lua tree so shipped helpers (util/spawn_target,
     * util/rules, ...) are require'able without the user copying them. */
    lua_getglobal(L_new, "package");
    lua_getfield(L_new, -1, "path");
    const char *old_path = lua_tostring(L_new, -1);
    char new_path[2048];
    snprintf(new_path, sizeof(new_path),
             "%s"
             ";%s/.config/mango/lua/?.lua"
             ";%s/.config/mango/lua/?/init.lua"
             ";" MANGODATADIR "/lua/?.lua"
             ";" MANGODATADIR "/lua/?/init.lua",
             old_path ? old_path : "", home, home);
    lua_pop(L_new, 1);
    lua_pushstring(L_new, new_path);
    lua_setfield(L_new, -2, "path");
    lua_pop(L_new, 1);

    /* Snapshot the current hook/keybind/timer registrations and reset the
     * global tables to pristine, so the new init.lua registers into clean
     * slots. mango.on()/bind()/timer() write into these SAME global arrays
     * (with refs against L_new) — the old code ran
     * lua_clear_all_registrations() AFTER the pcall below, which wiped the
     * fresh registrations: every reload silently killed all hooks/keybinds/
     * timers. On failure we restore the snapshot (old state keeps working);
     * on success we tear the snapshot down against the OLD state before
     * closing it (timer event sources must be removed explicitly — they
     * live in the wl_event_loop, not the Lua state). */
    LuaHookSlot saved_hook_refs[HOOK_COUNT][LUA_HOOK_SLOTS];
    int         saved_hook_used[HOOK_COUNT];
    LuaKeybind saved_keybinds[LUA_KEYBIND_MAX];
    int        saved_keybind_count = lua_keybind_count;
    LuaTimer   saved_timers[LUA_TIMER_MAX];
    memcpy(saved_hook_refs, lua_hook_refs, sizeof(saved_hook_refs));
    memcpy(saved_hook_used, lua_hook_used, sizeof(saved_hook_used));
    memcpy(saved_keybinds, lua_keybinds, sizeof(saved_keybinds));
    memcpy(saved_timers, lua_timers, sizeof(saved_timers));
    /* Empties every row but leaves lua_hook_seq climbing, so a handle the old
     * init.lua handed out cannot match anything the new one registers. */
    lua_hook_slots_clear();
    memset(lua_keybinds, 0, sizeof(lua_keybinds));
    lua_keybind_count = 0;
    memset(lua_timers, 0, sizeof(lua_timers));
    for (int i = 0; i < LUA_TIMER_MAX; i++)
        lua_timers[i].lua_ref = LUA_NOREF;

    /* Try loading init.lua in the new state */
    if (luaL_loadfile(L_new, init_path) != LUA_OK ||
        lua_pcall(L_new, 0, 0, 0) != LUA_OK) {
        const char *err = lua_tostring(L_new, -1);
        fprintf(stderr, "[lua] ERROR loading init.lua — keeping previous config:\n"
                        "[lua]   %s\n", err ? err : "(unknown error)");
        /* Discard anything the partial init.lua registered (its refs are
         * against L_new), remove timer sources it created, then restore
         * the old registrations. */
        for (int h = 0; h < HOOK_COUNT; h++)
            for (int i = 0; i < lua_hook_used[h]; i++)
                luaL_unref(L_new, LUA_REGISTRYINDEX,
                           lua_hook_refs[h][i].lua_ref);
        for (int i = 0; i < lua_keybind_count; i++)
            if (lua_keybinds[i].lua_ref != LUA_NOREF)
                luaL_unref(L_new, LUA_REGISTRYINDEX, lua_keybinds[i].lua_ref);
        for (int i = 0; i < LUA_TIMER_MAX; i++) {
            if (lua_timers[i].lua_ref != LUA_NOREF) {
                if (lua_timers[i].source)
                    wl_event_source_remove(lua_timers[i].source);
                luaL_unref(L_new, LUA_REGISTRYINDEX, lua_timers[i].lua_ref);
            }
        }
        /* A partial init.lua may already have attached decorations before
         * it raised. Their paint_refs live in L_new, which is closed on the
         * next line, so they go with it. The old state's decorations are
         * untouched: they are owned by L, not L_new. */
        lua_canvas_destroy_for_state(L_new);
        lua_close(L_new);
        memcpy(lua_hook_refs, saved_hook_refs, sizeof(lua_hook_refs));
        memcpy(lua_hook_used, saved_hook_used, sizeof(lua_hook_used));
        memcpy(lua_keybinds, saved_keybinds, sizeof(lua_keybinds));
        lua_keybind_count = saved_keybind_count;
        memcpy(lua_timers, saved_timers, sizeof(lua_timers));
        return 0; /* old L is still valid, registrations intact */
    }

    /* Success — tear down the OLD registrations against the old state,
     * close it, and adopt the new one. */
    if (L) {
        /* Decorations owned by the OLD state, and only those. Each holds a
         * luaL_ref into the state about to be closed, and its paint callback
         * would reach a freed lua_State on the very next frame.
         * contracts/lua-api.md §3: a reload destroys every decoration and
         * the new script re-creates what it wants. Keying on the state is
         * what lets the new init.lua attach at load time - it has already
         * run, into L_new, by the time this line is reached. */
        lua_canvas_destroy_for_state(L);
        for (int h = 0; h < HOOK_COUNT; h++)
            for (int i = 0; i < saved_hook_used[h]; i++)
                luaL_unref(L, LUA_REGISTRYINDEX,
                           saved_hook_refs[h][i].lua_ref);
        for (int i = 0; i < saved_keybind_count; i++)
            if (saved_keybinds[i].lua_ref != LUA_NOREF)
                luaL_unref(L, LUA_REGISTRYINDEX, saved_keybinds[i].lua_ref);
        for (int i = 0; i < LUA_TIMER_MAX; i++) {
            if (saved_timers[i].lua_ref != LUA_NOREF) {
                if (saved_timers[i].source)
                    wl_event_source_remove(saved_timers[i].source);
                luaL_unref(L, LUA_REGISTRYINDEX, saved_timers[i].lua_ref);
            }
        }
        lua_close(L);
    }
    L = L_new;

    /* The new init.lua has already registered its hooks/keybinds/timers
     * into L_new (now L) during pcall above. No need to re-register. */
    fprintf(stderr, "[lua] loaded %s\n", init_path);
    return 1;
}

void lua_fire_config_reload_hook(void) {
    if (!L) {
        /* Lua wasn't loaded before — try loading now (hot-add) */
        lua_load_init_script();
        return;
    }

    /* Fire on_before_reload hook in the OLD state — gives plugins a chance
     * to clean up external resources (spawned processes, sockets, temp files)
     * before the state is torn down. Plugin handlers MUST be idempotent: if
     * the subsequent lua_load_init_script() fails and the old state is kept,
     * the before-reload handler has still already run. That's fine — on the
     * next successful reload it fires again. Synchronous cleanup only;
     * timers scheduled here will be discarded when the state closes. */
    LuaHookRun before;
    if (lua_hook_begin(&before, L, HOOK_BEFORE_RELOAD, "on_before_reload")) {
        lua_in_hook = 1;
        while (lua_hook_next(&before))
            lua_hook_call(&before, 0, 0);
        lua_in_hook = 0;
        lua_hook_end(&before);
    }

    /* Attempt reload into fresh state.
     * lua_load_init_script() preserves the old state on failure. */
    if (!lua_load_init_script()) {
        /* Failed — L is still the old state (lua_load_init_script preserved it) */
        fprintf(stderr, "[lua] reload failed — previous Lua config still active\n");
        return;
    }

    /* Success — fire on_config_reload hook in the new state if registered */
    LuaHookRun after;
    if (lua_hook_begin(&after, L, HOOK_CONFIG_RELOAD, "on_config_reload")) {
        lua_in_hook = 1;
        while (lua_hook_next(&after))
            lua_hook_call(&after, 0, 0);
        lua_in_hook = 0;
        lua_hook_end(&after);
    }
}

/* -------------------------------------------------------------------------
 * mango.set_floating(handle, bool)
 * Find client by handle, set isfloating, call arrange().
 * ---------------------------------------------------------------------- */
static int lua_api_set_floating(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "set_floating");
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    int      val    = lua_toboolean(LL, 2);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] set_floating: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    setfloating(c, val);
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.set_fullscreen(handle, bool)
 * ---------------------------------------------------------------------- */
static int lua_api_set_fullscreen(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "set_fullscreen");
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    int      val    = lua_toboolean(LL, 2);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] set_fullscreen: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    setfullscreen(c, val, true);
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.resize(handle, x, y, w, h)
 * For floating windows: set float_geom, call resize()/arrange().
 * Tiled windows are ignored (tiling controls geometry).
 * ---------------------------------------------------------------------- */
static int lua_api_resize(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "resize");
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    int      x      = (int)luaL_checkinteger(LL, 2);
    int      y      = (int)luaL_checkinteger(LL, 3);
    int      w      = (int)luaL_checkinteger(LL, 4);
    int      h      = (int)luaL_checkinteger(LL, 5);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] resize: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    if (!c->isfloating) {
        /* Tiled windows: silently ignore */
        return 0;
    }
    c->float_geom.x      = x;
    c->float_geom.y      = y;
    c->float_geom.width  = w;
    c->float_geom.height = h;
    c->geom = c->float_geom;
    if (c->mon)
        arrange(c->mon, false, false);
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.close(handle)
 * Send close request to the client.
 * ---------------------------------------------------------------------- */
static int lua_api_close(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "close");
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] close: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    client_send_close(c);
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.move_to_monitor(handle, mon_name)
 * Move client to named monitor, keeping current tags.
 * ---------------------------------------------------------------------- */
static int lua_api_move_to_monitor(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "move_to_monitor");
    uint64_t    handle   = (uint64_t)luaL_checkinteger(LL, 1);
    const char *mon_name = luaL_checkstring(LL, 2);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] move_to_monitor: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    Monitor *m = lua_find_monitor(mon_name);
    if (!m) {
        fprintf(stderr, "[lua] move_to_monitor: monitor '%s' not found\n",
                mon_name);
        return 0;
    }
    setmon(c, m, c->tags, false);
    arrange(m, false, false);
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.set_pertag(mon_name, tag_num, {nmaster=N, mfact=F})
 * Set per-tag nmaster and/or mfact for the given monitor+tag.
 * ---------------------------------------------------------------------- */
static int lua_api_set_pertag(lua_State *LL) {
    const char *mon_name = luaL_checkstring(LL, 1);
    int         tag_num  = (int)luaL_checkinteger(LL, 2);

    luaL_checktype(LL, 3, LUA_TTABLE);

    Monitor *m = lua_find_monitor(mon_name);
    if (!m || !m->pertag) {
        fprintf(stderr, "[lua] set_pertag: monitor '%s' not found\n", mon_name);
        return 0;
    }
    if (tag_num < 1 || tag_num > (int)config.tag_num) {
        fprintf(stderr, "[lua] set_pertag: tag_num %d out of range (1-%d)\n",
                tag_num, (int)config.tag_num);
        return 0;
    }

    lua_getfield(LL, 3, "nmaster");
    if (lua_type(LL, -1) == LUA_TNUMBER) {
        int nm = (int)lua_tointeger(LL, -1);
        if (nm >= 0)
            m->pertag->nmasters[tag_num] = nm;
    }
    lua_pop(LL, 1);

    lua_getfield(LL, 3, "mfact");
    if (lua_type(LL, -1) == LUA_TNUMBER) {
        float mf = (float)lua_tonumber(LL, -1);
        if (mf > 0.0f && mf < 1.0f)
            m->pertag->mfacts[tag_num] = mf;
    }
    lua_pop(LL, 1);

    arrange(m, false, false);
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.view_tag(mon_name, tag_num)
 * View the given tag on the given monitor (1-based tag_num).
 * ---------------------------------------------------------------------- */
static int lua_api_view_tag(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "view_tag");
    const char *mon_name = luaL_checkstring(LL, 1);
    int         tag_num  = (int)luaL_checkinteger(LL, 2);

    Monitor *m = lua_find_monitor(mon_name);
    if (!m) {
        fprintf(stderr, "[lua] view_tag: monitor '%s' not found\n", mon_name);
        return 0;
    }
    if (tag_num < 1 || tag_num > (int)config.tag_num) {
        fprintf(stderr, "[lua] view_tag: tag_num %d out of range (1-%d)\n",
                tag_num, (int)config.tag_num);
        return 0;
    }

    uint32_t mask = (uint32_t)(1u << (tag_num - 1));
    /* Save the selected monitor, switch to m temporarily if needed */
    Monitor *prev_selmon = selmon;
    selmon = m;
    view(&(Arg){.ui = mask}, true);
    selmon = prev_selmon;
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.get_active_monitor()
 * Returns the monitor table for selmon.
 * ---------------------------------------------------------------------- */
static int lua_api_get_active_monitor(lua_State *LL) {
    lua_push_monitor(LL, selmon);
    return 1;
}

/* -------------------------------------------------------------------------
 * mango.get_output_modes(mon_name)
 * Returns an array of {w, h, refresh_mhz, preferred, current} tables, or nil
 * if the monitor is unknown.
 * ---------------------------------------------------------------------- */
static int lua_api_get_output_modes(lua_State *LL) {
    const char *mon_name = luaL_checkstring(LL, 1);

    Monitor *m = lua_find_monitor(mon_name);
    if (!m || !m->wlr_output) {
        lua_pushnil(LL);
        return 1;
    }

    lua_newtable(LL);
    int arr_idx = 1;
    struct wlr_output_mode *mode;
    wl_list_for_each(mode, &m->wlr_output->modes, link) {
        lua_createtable(LL, 0, 5);
        lua_pushinteger(LL, (lua_Integer)mode->width);
        lua_setfield(LL, -2, "w");
        lua_pushinteger(LL, (lua_Integer)mode->height);
        lua_setfield(LL, -2, "h");
        /* refresh is already in mHz per wlroots convention */
        lua_pushinteger(LL, (lua_Integer)mode->refresh);
        lua_setfield(LL, -2, "refresh_mhz");
        lua_pushboolean(LL, mode->preferred);
        lua_setfield(LL, -2, "preferred");
        lua_pushboolean(LL, mode == m->wlr_output->current_mode);
        lua_setfield(LL, -2, "current");
        lua_rawseti(LL, -2, arr_idx++);
    }
    return 1;
}

/* -------------------------------------------------------------------------
 * mango.set_output_mode(mon_name, w, h, refresh_mhz)
 * Returns (true, nil) on success, (false, err_msg) on failure.
 * ---------------------------------------------------------------------- */
static int lua_api_set_output_mode(lua_State *LL) {
    const char *mon_name    = luaL_checkstring(LL, 1);
    int         w           = (int)luaL_checkinteger(LL, 2);
    int         h           = (int)luaL_checkinteger(LL, 3);
    int         refresh_mhz = (int)luaL_checkinteger(LL, 4);

    Monitor *m = lua_find_monitor(mon_name);
    if (!m || !m->wlr_output) {
        lua_pushboolean(LL, 0);
        lua_pushstring(LL, "monitor not found");
        return 2;
    }

    struct wlr_output_mode *match = NULL;
    struct wlr_output_mode *mode;
    wl_list_for_each(mode, &m->wlr_output->modes, link) {
        if (mode->width == w && mode->height == h &&
            mode->refresh == refresh_mhz) {
            match = mode;
            break;
        }
    }
    if (!match) {
        lua_pushboolean(LL, 0);
        lua_pushstring(LL, "mode not supported");
        return 2;
    }

    struct wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_mode(&state, match);
    if (!wlr_output_commit_state(m->wlr_output, &state)) {
        wlr_output_state_finish(&state);
        lua_pushboolean(LL, 0);
        lua_pushstring(LL, "commit failed");
        return 2;
    }
    wlr_output_state_finish(&state);

    arrange(m, false, false);

    lua_pushboolean(LL, 1);
    lua_pushnil(LL);
    return 2;
}

/* -------------------------------------------------------------------------
 * Module registration
 * ---------------------------------------------------------------------- */
static const luaL_Reg lua_mango_api[] = {
    {"log",          lua_api_log},
    {"tag_count",    lua_api_tag_count},
    {"get_clients",  lua_api_get_clients},
    {"get_monitors", lua_api_get_monitors},
    {"get_pertag",   lua_api_get_pertag},
    {"get_focused",  lua_api_get_focused},
    {"spawn",        lua_api_spawn},
    {"spawn_pid",    lua_api_spawn_pid},
    {"proc_ancestors", lua_api_proc_ancestors},
    {"readlink",     lua_api_readlink},
    {"list_dir",     lua_api_list_dir},
    {"stat",         lua_api_stat},
    {"set_tags",     lua_api_set_tags},
    {"focus",        lua_api_focus},
    {"dispatch",     lua_api_dispatch},
    {"set_layout",        lua_api_set_layout},
    {"set_floating",      lua_api_set_floating},
    {"set_fullscreen",    lua_api_set_fullscreen},
    {"resize",            lua_api_resize},
    {"close",             lua_api_close},
    {"move_to_monitor",   lua_api_move_to_monitor},
    {"set_pertag",        lua_api_set_pertag},
    {"view_tag",          lua_api_view_tag},
    {"get_active_monitor",lua_api_get_active_monitor},
    {"on",                lua_api_on},
    {"off",               lua_api_off},
    {"bind",              lua_api_bind},
    {"timer",               lua_api_timer},
    {"timer_cancel",         lua_api_timer_cancel},
    {"get_config",           lua_api_get_config},
    {"set_config",           lua_api_set_config},
    {"get_client_by_pid",    lua_api_get_client_by_pid},
    {"set_opacity",          lua_api_set_opacity},
    {"setenv",               lua_api_setenv},
    {"get_clients_by_appid", lua_api_get_clients_by_appid},
    {"set_master",           lua_api_set_master},
    {"swap_clients",         lua_api_swap_clients},
    {"insert_after",         lua_api_insert_after},
    {"get_output_modes",     lua_api_get_output_modes},
    {"set_output_mode",      lua_api_set_output_mode},
    {NULL,                NULL}
};

/* Forward decls — defined in ui_client.h (same TU). Attaches `mango.ui.*`
 * as a subtable; init/shutdown drive the socket client lifecycle. */
static void ui_register_lua_api(lua_State *LL);
static void ui_client_init(void);
static void ui_client_shutdown(void);

/* Register the mango.* table into a Lua state (used by init and reload). */
static void lua_register_mango_api(lua_State *LL) {
    luaL_newlib(LL, lua_mango_api);
    ui_register_lua_api(LL);     /* mutates top-of-stack table in place */
    lua_canvas_register_api(LL); /* same idiom: attaches mango.deco */
    lua_setglobal(LL, "mango");
}

/* -------------------------------------------------------------------------
 * Init / shutdown
 * ---------------------------------------------------------------------- */
static void lua_plugin_init(void) {
    /* Zero out handle table and registration arrays */
    memset(lua_handle_table, 0, sizeof(lua_handle_table));
    memset(lua_hook_seq, 0, sizeof(lua_hook_seq));
    lua_hook_slots_clear();
    for (int i = 0; i < LUA_KEYBIND_MAX; i++)
        lua_keybinds[i].lua_ref = LUA_NOREF;
    for (int i = 0; i < LUA_TIMER_MAX; i++)
        lua_timers[i].lua_ref = LUA_NOREF;

    /* Use the shared loader — creates fresh state, loads init.lua */
    lua_load_init_script();

    /* Bring up the mango-ui socket client. Safe if the daemon isn't running —
     * ui_client_init schedules a reconnect timer and degrades gracefully. */
    ui_client_init();
}

static void lua_plugin_shutdown(void) {
    /* Tear down UI client first so in-flight coroutines get an error response
     * while Lua state is still valid. */
    ui_client_shutdown();

    if (!L) return;

    /* Same reason as the reload path: a decoration outliving the state it
     * refs into is a use-after-free waiting for the next frame. */
    lua_canvas_destroy_for_state(L);
    lua_clear_all_registrations();
    lua_close(L);
    L = NULL;
}
