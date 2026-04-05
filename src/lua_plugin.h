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

/* -------------------------------------------------------------------------
 * Forward declarations for compositor globals used here.
 * These are already defined earlier in mango.c by the time this is #included.
 * We just reference them by name — no re-declaration needed.
 * ---------------------------------------------------------------------- */

/* -------------------------------------------------------------------------
 * Reentrancy guard — prevents infinite recursion when Lua hooks call
 * mango APIs that themselves fire hooks (e.g., focus() → on_focus_change).
 * ---------------------------------------------------------------------- */
static int lua_in_hook = 0;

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
    HOOK_COUNT
};

static int lua_hook_refs[HOOK_COUNT]; /* LUA_NOREF means unregistered */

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

    /* tags */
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

    /* boolean flags */
    lua_pushboolean(LL, c->isfloating);
    lua_setfield(LL, -2, "is_floating");

    lua_pushboolean(LL, c->isfullscreen || c->ismaximizescreen);
    lua_setfield(LL, -2, "is_fullscreen");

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

    /* tag_num is 1-based; pertag arrays are LENGTH(tags)+1 sized, index 0=all */
    if (tag_num < 1 || tag_num > (int)LENGTH(tags)) {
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

/* mango.set_tags(handle, tags_bitmask) */
static int lua_api_set_tags(lua_State *LL) {
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    uint32_t tags   = (uint32_t)luaL_checkinteger(LL, 2);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] set_tags: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    setmon(c, c->mon, tags, 0);
    if (c->mon)
        arrange(c->mon, false, false);
    return 0;
}

/* mango.focus(handle) */
static int lua_api_focus(lua_State *LL) {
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
    const char *cmd  = luaL_checkstring(LL, 1);
    const char *a1   = luaL_optstring(LL, 2, "");
    const char *a2   = luaL_optstring(LL, 3, "");
    const char *a3   = luaL_optstring(LL, 4, "");
    const char *a4   = luaL_optstring(LL, 5, "");
    const char *a5   = luaL_optstring(LL, 6, "");

    Arg arg = {0};
    int32_t (*func)(const Arg *) =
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
            printstatus();
            return 0;
        }
    }
    fprintf(stderr, "[lua] set_layout: layout '%s' not found\n", layout_name);
    return 0;
}

/* -------------------------------------------------------------------------
 * Hook registration: mango.on(event_name, callback_fn)
 * ---------------------------------------------------------------------- */
static int lua_api_on(lua_State *LL) {
    const char *event = luaL_checkstring(LL, 1);
    luaL_checktype(LL, 2, LUA_TFUNCTION);

    int hook_id = -1;
    if      (strcmp(event, "on_client_map")     == 0) hook_id = HOOK_CLIENT_MAP;
    else if (strcmp(event, "on_client_unmap")   == 0) hook_id = HOOK_CLIENT_UNMAP;
    else if (strcmp(event, "on_client_destroy") == 0) hook_id = HOOK_CLIENT_DESTROY;
    else if (strcmp(event, "on_focus_change")   == 0) hook_id = HOOK_FOCUS_CHANGE;
    else if (strcmp(event, "on_status_change")  == 0) hook_id = HOOK_STATUS_CHANGE;
    else if (strcmp(event, "on_rule")           == 0) hook_id = HOOK_ON_RULE;
    else if (strcmp(event, "on_config_reload")  == 0) hook_id = HOOK_CONFIG_RELOAD;
    else {
        fprintf(stderr, "[lua] on: unknown event '%s'\n", event);
        return 0;
    }

    /* Release previous ref if any */
    if (lua_hook_refs[hook_id] != LUA_NOREF)
        luaL_unref(LL, LUA_REGISTRYINDEX, lua_hook_refs[hook_id]);

    /* Store new callback in the registry */
    lua_pushvalue(LL, 2);
    lua_hook_refs[hook_id] = luaL_ref(LL, LUA_REGISTRYINDEX);
    return 0;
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

/* -------------------------------------------------------------------------
 * Runtime config read / write
 *
 * Supported keys: gappih, gappiv, gappoh, gappov, borderpx,
 *   sloppyfocus, animations, border_radius, focused_opacity,
 *   unfocused_opacity
 * ---------------------------------------------------------------------- */
static int lua_api_get_config(lua_State *LL) {
    const char *key = luaL_checkstring(LL, 1);

    if      (strcmp(key, "gappih")            == 0) lua_pushinteger(LL, (lua_Integer)config.gappih);
    else if (strcmp(key, "gappiv")            == 0) lua_pushinteger(LL, (lua_Integer)config.gappiv);
    else if (strcmp(key, "gappoh")            == 0) lua_pushinteger(LL, (lua_Integer)config.gappoh);
    else if (strcmp(key, "gappov")            == 0) lua_pushinteger(LL, (lua_Integer)config.gappov);
    else if (strcmp(key, "borderpx")          == 0) lua_pushinteger(LL, (lua_Integer)config.borderpx);
    else if (strcmp(key, "sloppyfocus")       == 0) lua_pushboolean(LL, config.sloppyfocus);
    else if (strcmp(key, "animations")        == 0) lua_pushboolean(LL, config.animations);
    else if (strcmp(key, "border_radius")     == 0) lua_pushinteger(LL, (lua_Integer)config.border_radius);
    else if (strcmp(key, "focused_opacity")   == 0) lua_pushnumber(LL,  (lua_Number)config.focused_opacity);
    else if (strcmp(key, "unfocused_opacity") == 0) lua_pushnumber(LL,  (lua_Number)config.unfocused_opacity);
    else {
        fprintf(stderr, "[lua] get_config: unknown key '%s'\n", key);
        lua_pushnil(LL);
    }
    return 1;
}

static int lua_api_set_config(lua_State *LL) {
    const char *key = luaL_checkstring(LL, 1);
    int need_arrange = 0;

    if (strcmp(key, "gappih") == 0) {
        config.gappih = (uint32_t)luaL_checkinteger(LL, 2);
        need_arrange  = 1;
    } else if (strcmp(key, "gappiv") == 0) {
        config.gappiv = (uint32_t)luaL_checkinteger(LL, 2);
        need_arrange  = 1;
    } else if (strcmp(key, "gappoh") == 0) {
        config.gappoh = (uint32_t)luaL_checkinteger(LL, 2);
        need_arrange  = 1;
    } else if (strcmp(key, "gappov") == 0) {
        config.gappov = (uint32_t)luaL_checkinteger(LL, 2);
        need_arrange  = 1;
    } else if (strcmp(key, "borderpx") == 0) {
        config.borderpx = (uint32_t)luaL_checkinteger(LL, 2);
        need_arrange    = 1;
    } else if (strcmp(key, "sloppyfocus") == 0) {
        config.sloppyfocus = lua_toboolean(LL, 2);
    } else if (strcmp(key, "animations") == 0) {
        config.animations = lua_toboolean(LL, 2);
    } else if (strcmp(key, "border_radius") == 0) {
        config.border_radius = (int32_t)luaL_checkinteger(LL, 2);
        need_arrange = 1;
    } else if (strcmp(key, "focused_opacity") == 0) {
        config.focused_opacity = (float)luaL_checknumber(LL, 2);
    } else if (strcmp(key, "unfocused_opacity") == 0) {
        config.unfocused_opacity = (float)luaL_checknumber(LL, 2);
    } else {
        fprintf(stderr, "[lua] set_config: unknown key '%s'\n", key);
        return 0;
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
 * ---------------------------------------------------------------------- */

/* Fire a hook that takes a single Client* argument (or nil).
 * Reentrancy guard: if we're already inside a hook, skip to prevent
 * infinite recursion (e.g., Lua hook calls mango.focus() → focusclient()
 * → lua_fire_focus_hook() → Lua hook calls mango.focus() → ...). */
static void lua_fire_hook(int hook_id, Client *c) {
    if (!L || lua_in_hook) return;
    if (hook_id < 0 || hook_id >= HOOK_COUNT) return;
    if (lua_hook_refs[hook_id] == LUA_NOREF) return;

    lua_in_hook = 1;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_hook_refs[hook_id]);
    if (c)
        lua_push_client(L, c);
    else
        lua_pushnil(L);

    if (lua_pcall(L, 1, 0, 0) != LUA_OK) {
        fprintf(stderr, "[lua] hook[%d] error: %s\n", hook_id,
                lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_in_hook = 0;
}

/* Fire the focus change hook: passes (new_client, old_client). */
static void lua_fire_focus_hook(Client *new_c, Client *old_c) {
    if (!L || lua_in_hook) return;
    if (lua_hook_refs[HOOK_FOCUS_CHANGE] == LUA_NOREF) return;

    lua_in_hook = 1;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_hook_refs[HOOK_FOCUS_CHANGE]);
    lua_push_client(L, new_c); /* may push nil */
    lua_push_client(L, old_c); /* may push nil */

    if (lua_pcall(L, 2, 0, 0) != LUA_OK) {
        fprintf(stderr, "[lua] on_focus_change error: %s\n",
                lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_in_hook = 0;
}

/* Fire the destroy hook: passes (app_id, title, pid) strings/int since the
 * Client* is about to be freed. Caller must capture these before free(c). */
static void lua_fire_destroy_hook(const char *appid, const char *title,
                                   pid_t pid) {
    if (!L || lua_in_hook) return;
    if (lua_hook_refs[HOOK_CLIENT_DESTROY] == LUA_NOREF) return;

    lua_in_hook = 1;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_hook_refs[HOOK_CLIENT_DESTROY]);
    lua_pushstring(L, appid ? appid : "");
    lua_pushstring(L, title ? title : "");
    lua_pushinteger(L, (lua_Integer)pid);

    if (lua_pcall(L, 3, 0, 0) != LUA_OK) {
        fprintf(stderr, "[lua] on_client_destroy error: %s\n",
                lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_in_hook = 0;
}

/* Fire the status change hook (no arguments). */
static void lua_fire_hook_status(void) {
    if (!L || lua_in_hook) return;
    if (lua_hook_refs[HOOK_STATUS_CHANGE] == LUA_NOREF) return;

    lua_in_hook = 1;
    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_hook_refs[HOOK_STATUS_CHANGE]);
    if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
        fprintf(stderr, "[lua] on_status_change error: %s\n",
                lua_tostring(L, -1));
        lua_pop(L, 1);
    }
    lua_in_hook = 0;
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
 *   monitor           string → find monitor by name, call setmon()
 *   is_fullscreen     bool   → c->isfullscreen (via setfullscreen)
 *   is_overlay        bool   → c->isoverlay
 *   is_global         bool   → c->isglobal
 *   focused_opacity   float  → c->focused_opacity
 *   unfocused_opacity float  → c->unfocused_opacity
 *   noblur            bool   → c->noblur
 *   nofocus           bool   → c->nofocus
 *
 * NOT guarded by lua_in_hook — applyrules fires once per map, not re-entrant.
 * ---------------------------------------------------------------------- */
static void lua_fire_rule_hook(Client *c) {
    if (!L) return;
    if (lua_hook_refs[HOOK_ON_RULE] == LUA_NOREF) return;

    lua_rawgeti(L, LUA_REGISTRYINDEX, lua_hook_refs[HOOK_ON_RULE]);
    lua_push_client(L, c);

    /* Call with 1 argument, expect up to 1 return value */
    if (lua_pcall(L, 1, 1, 0) != LUA_OK) {
        fprintf(stderr, "[lua] on_rule error: %s\n", lua_tostring(L, -1));
        lua_pop(L, 1);
        return;
    }

    /* If the callback returned nil or nothing, we're done */
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        return;
    }

    /* Read optional override fields from the returned table */

    lua_getfield(L, -1, "is_floating");
    if (lua_isboolean(L, -1))
        c->isfloating = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "tags");
    if (lua_type(L, -1) == LUA_TNUMBER) {
        uint32_t new_tags = (uint32_t)lua_tointeger(L, -1);
        if (new_tags)
            c->tags = new_tags;
    }
    lua_pop(L, 1);

    lua_getfield(L, -1, "monitor");
    if (lua_isstring(L, -1)) {
        const char *mon_name = lua_tostring(L, -1);
        Monitor *m = lua_find_monitor(mon_name);
        if (m)
            setmon(c, m, c->tags, false);
        else
            fprintf(stderr, "[lua] on_rule: monitor '%s' not found\n", mon_name);
    }
    lua_pop(L, 1);

    lua_getfield(L, -1, "is_fullscreen");
    if (lua_isboolean(L, -1))
        c->isfullscreen = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "is_overlay");
    if (lua_isboolean(L, -1))
        c->isoverlay = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "is_global");
    if (lua_isboolean(L, -1))
        c->isglobal = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "focused_opacity");
    if (lua_type(L, -1) == LUA_TNUMBER)
        c->focused_opacity = (float)lua_tonumber(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "unfocused_opacity");
    if (lua_type(L, -1) == LUA_TNUMBER)
        c->unfocused_opacity = (float)lua_tonumber(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "noblur");
    if (lua_isboolean(L, -1))
        c->noblur = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_getfield(L, -1, "nofocus");
    if (lua_isboolean(L, -1))
        c->nofocus = lua_toboolean(L, -1);
    lua_pop(L, 1);

    lua_pop(L, 1); /* pop the override table */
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

    for (int i = 0; i < HOOK_COUNT; i++) {
        if (lua_hook_refs[i] != LUA_NOREF) {
            luaL_unref(L, LUA_REGISTRYINDEX, lua_hook_refs[i]);
            lua_hook_refs[i] = LUA_NOREF;
        }
    }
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

/* Load (or reload) init.lua into a FRESH Lua state.
 * Returns 1 on success, 0 on failure. On failure the old state is preserved. */
static int lua_load_init_script(void) {
    const char *home = getenv("HOME");
    if (!home) return 0;

    char init_path[512];
    snprintf(init_path, sizeof(init_path),
             "%s/.config/mango/lua/init.lua", home);
    if (access(init_path, R_OK) != 0)
        return 0; /* no init.lua is not an error */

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

    /* Set up package.path */
    lua_getglobal(L_new, "package");
    lua_getfield(L_new, -1, "path");
    const char *old_path = lua_tostring(L_new, -1);
    char new_path[1024];
    snprintf(new_path, sizeof(new_path), "%s;%s/.config/mango/lua/?.lua",
             old_path ? old_path : "", home);
    lua_pop(L_new, 1);
    lua_pushstring(L_new, new_path);
    lua_setfield(L_new, -2, "path");
    lua_pop(L_new, 1);

    /* Try loading init.lua in the new state */
    if (luaL_loadfile(L_new, init_path) != LUA_OK ||
        lua_pcall(L_new, 0, 0, 0) != LUA_OK) {
        const char *err = lua_tostring(L_new, -1);
        fprintf(stderr, "[lua] ERROR loading init.lua — keeping previous config:\n"
                        "[lua]   %s\n", err ? err : "(unknown error)");
        lua_close(L_new);
        return 0; /* old L is still valid */
    }

    /* Success — swap states. Tear down old state, adopt new one. */
    if (L) {
        lua_clear_all_registrations();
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

    /* Attempt reload into fresh state.
     * lua_load_init_script() preserves the old state on failure. */
    if (!lua_load_init_script()) {
        /* Failed — L is still the old state (lua_load_init_script preserved it) */
        fprintf(stderr, "[lua] reload failed — previous Lua config still active\n");
        return;
    }

    /* Success — fire on_config_reload hook in the new state if registered */
    if (lua_hook_refs[HOOK_CONFIG_RELOAD] != LUA_NOREF) {
        lua_in_hook = 1;
        lua_rawgeti(L, LUA_REGISTRYINDEX, lua_hook_refs[HOOK_CONFIG_RELOAD]);
        if (lua_pcall(L, 0, 0, 0) != LUA_OK) {
            fprintf(stderr, "[lua] on_config_reload error: %s\n",
                    lua_tostring(L, -1));
            lua_pop(L, 1);
        }
        lua_in_hook = 0;
    }
}

/* -------------------------------------------------------------------------
 * mango.set_floating(handle, bool)
 * Find client by handle, set isfloating, call arrange().
 * ---------------------------------------------------------------------- */
static int lua_api_set_floating(lua_State *LL) {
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
    uint64_t handle = (uint64_t)luaL_checkinteger(LL, 1);
    int      val    = lua_toboolean(LL, 2);

    Client *c = lua_handle_resolve(handle);
    if (!c) {
        fprintf(stderr, "[lua] set_fullscreen: invalid or dead handle %lu\n",
                (unsigned long)handle);
        return 0;
    }
    setfullscreen(c, val);
    return 0;
}

/* -------------------------------------------------------------------------
 * mango.resize(handle, x, y, w, h)
 * For floating windows: set float_geom, call resize()/arrange().
 * Tiled windows are ignored (tiling controls geometry).
 * ---------------------------------------------------------------------- */
static int lua_api_resize(lua_State *LL) {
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
    if (tag_num < 1 || tag_num > (int)LENGTH(tags)) {
        fprintf(stderr, "[lua] set_pertag: tag_num %d out of range (1-%d)\n",
                tag_num, (int)LENGTH(tags));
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
    const char *mon_name = luaL_checkstring(LL, 1);
    int         tag_num  = (int)luaL_checkinteger(LL, 2);

    Monitor *m = lua_find_monitor(mon_name);
    if (!m) {
        fprintf(stderr, "[lua] view_tag: monitor '%s' not found\n", mon_name);
        return 0;
    }
    if (tag_num < 1 || tag_num > (int)LENGTH(tags)) {
        fprintf(stderr, "[lua] view_tag: tag_num %d out of range (1-%d)\n",
                tag_num, (int)LENGTH(tags));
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
 * Module registration
 * ---------------------------------------------------------------------- */
static const luaL_Reg lua_mango_api[] = {
    {"log",          lua_api_log},
    {"get_clients",  lua_api_get_clients},
    {"get_monitors", lua_api_get_monitors},
    {"get_pertag",   lua_api_get_pertag},
    {"get_focused",  lua_api_get_focused},
    {"spawn",        lua_api_spawn},
    {"readlink",     lua_api_readlink},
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
    {NULL,                NULL}
};

/* Register the mango.* table into a Lua state (used by init and reload). */
static void lua_register_mango_api(lua_State *LL) {
    luaL_newlib(LL, lua_mango_api);
    lua_setglobal(LL, "mango");
}

/* -------------------------------------------------------------------------
 * Init / shutdown
 * ---------------------------------------------------------------------- */
static void lua_plugin_init(void) {
    /* Zero out handle table and registration arrays */
    memset(lua_handle_table, 0, sizeof(lua_handle_table));
    for (int i = 0; i < HOOK_COUNT; i++)
        lua_hook_refs[i] = LUA_NOREF;
    for (int i = 0; i < LUA_KEYBIND_MAX; i++)
        lua_keybinds[i].lua_ref = LUA_NOREF;
    for (int i = 0; i < LUA_TIMER_MAX; i++)
        lua_timers[i].lua_ref = LUA_NOREF;

    /* Use the shared loader — creates fresh state, loads init.lua */
    lua_load_init_script();
}

static void lua_plugin_shutdown(void) {
    if (!L) return;

    lua_clear_all_registrations();
    lua_close(L);
    L = NULL;
}
