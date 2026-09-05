/*
 * lua_canvas.h — the `mango.deco.*` Lua surface (T062-T069, T078-T079)
 *
 * Included directly into mango.c AFTER lua_plugin.h, because everything here
 * needs `L`, `lua_in_paint` and the client handle table that file owns. It
 * sits on top of two layers that know nothing about Lua:
 *
 *   src/draw/canvas.c   — the pixels. A separate translation unit with no
 *                         compositor state and no Lua at all.
 *   src/deco/decoration.h — placement, per-frame geometry, lifetime.
 *
 * `Decoration.paint_ref` and `Decoration.generation` are declared in
 * decoration.h and belong to this file; nothing else reads them.
 *
 * Style note: this file follows lua_plugin.h's four-space layout rather than
 * the tab layout clang-format applies to the headers one directory down.
 * format.sh globs src/<dir>/<file>.h, which is one level deep, so neither
 * lua_plugin.h, ui_client.h nor this file is machine-formatted. Keeping the
 * three consistent matters more than matching a formatter that never runs
 * here.
 *
 * THE FOUR THINGS THIS FILE EXISTS TO GET RIGHT
 *
 * 1. A mutating API called from inside a paint callback RAISES (T068).
 *    client_draw_frame() is reached from a `wl_list_for_each(c, &clients,
 *    link)` in mango.c that is NOT the _safe variant, so a script-triggered
 *    destroy from inside paint frees the iterator's cursor. Dropping the call
 *    silently would be the other half of the same bug: the script would
 *    believe it had moved a window.
 *
 * 2. An unbalanced `cr:restore()` raises before it reaches Cairo (T066). One
 *    stray restore latches CAIRO_STATUS_INVALID_RESTORE, after which the
 *    context ignores every operation, cannot be reset, and produces a blank
 *    decoration with no diagnostic anywhere.
 *
 * 3. A `cairo_t` a script stashed and used later raises (T067). Two axes,
 *    because one is not enough: the canvas handle's generation answers "does
 *    this decoration still exist", the paint epoch answers "is this cairo_t
 *    still alive". A fresh userdata is built for every paint precisely so
 *    that a stashed one cannot be silently revalidated - see
 *    lua_canvas_paint_thunk().
 *
 * 4. A paint that raises leaves the previous pixels on screen (T069). The
 *    canvas layer already declines to commit a failed paint; this file's job
 *    is to tell it the paint failed, log once with a traceback, rate-limit
 *    the repeat, and let the ten-failure cutoff in canvas.c disable the
 *    callback.
 */

#pragma once

#include <cairo.h>
#include <stdint.h>

/* -------------------------------------------------------------------------
 * Handle table (data-model E-06)
 *
 * handle = (slot << 32) | generation
 *
 * `generation` is Decoration.generation, taken from a counter that only ever
 * increments, so a handle can never name a decoration that merely landed in
 * the same slot later. The generation is COPIED into the slot rather than
 * read back through the pointer: a decoration destroyed with its client is
 * freed by decoration_destroy(), and validating a stale handle must not
 * dereference that memory to discover it is stale.
 *
 * Alloc is O(1) through a free list. Free is a 256-slot scan, because
 * decoration_destroy() is handed a Decoration and this file has nowhere on
 * that struct to cache the slot index. Both run once per attach and once per
 * destroy - a window opening or closing - and neither is on the draw path:
 * the paint callback is handed its Decoration directly by canvas.c and
 * resolves nothing. (data-model D-16 assumed canvases would be resolved per
 * draw call, which the layer below settled differently.)
 * ---------------------------------------------------------------------- */
#define LUA_CANVAS_SLOTS 256

typedef struct {
    Decoration *deco;    /* NULL = free */
    uint32_t generation; /* copy of deco->generation, valid after deco dies */
    lua_State *owner;    /* the state paint_ref lives in; see below */
    int32_t next_free;   /* free-list link; -1 terminates */
} LuaCanvasSlot;

static LuaCanvasSlot lua_canvas_table[LUA_CANVAS_SLOTS];
static int32_t lua_canvas_free_head = -1;
static bool lua_canvas_table_ready = false;

/* The decoration whose paint callback is running right now, or NULL. Used to
 * reject a redraw of the canvas being painted, which the canvas layer would
 * otherwise clear on the way out of the same call. */
static Decoration *lua_canvas_painting = NULL;

#define LUA_CANVAS_HANDLE(slot, gen)                                          \
    (((uint64_t)(uint32_t)(slot) << 32) | (uint64_t)(uint32_t)(gen))
#define LUA_CANVAS_HANDLE_SLOT(h) ((uint32_t)((h) >> 32))
#define LUA_CANVAS_HANDLE_GEN(h)  ((uint32_t)((h) & 0xFFFFFFFFu))

static void lua_canvas_table_init(void) {
    for (int32_t i = LUA_CANVAS_SLOTS - 1; i >= 0; i--) {
        lua_canvas_table[i].deco = NULL;
        lua_canvas_table[i].generation = 0;
        lua_canvas_table[i].owner = NULL;
        lua_canvas_table[i].next_free = lua_canvas_free_head;
        lua_canvas_free_head = i;
    }
    lua_canvas_table_ready = true;
}

/* Which slot holds this decoration, or -1. A 256-entry scan, run once per
 * attach, once per destroy and once per repaint - never per frame, and never
 * per client in the draw loop. */
static int32_t lua_canvas_slot_of(const Decoration *d) {
    if (!d || !lua_canvas_table_ready)
        return -1;
    for (int32_t i = 0; i < LUA_CANVAS_SLOTS; i++) {
        if (lua_canvas_table[i].deco == d)
            return i;
    }
    return -1;
}

/*
 * Returns 0 when the table is full, which is a refusal to attach, not a
 * silent drop: mango.deco.attach turns it into `nil, "..."`.
 *
 * `owner` is the state the caller is running in, which is NOT always the
 * global `L`. During a config reload the new init.lua runs inside the fresh
 * state while `L` still names the old one, so a script that attaches a
 * decoration at load time would otherwise have its paint_ref recorded
 * against the wrong state, and would be torn down by the very reload that
 * created it.
 */
static uint64_t lua_canvas_handle_alloc(Decoration *d, lua_State *owner) {
    if (!lua_canvas_table_ready)
        lua_canvas_table_init();
    if (lua_canvas_free_head < 0)
        return 0;

    int32_t slot = lua_canvas_free_head;
    lua_canvas_free_head = lua_canvas_table[slot].next_free;
    lua_canvas_table[slot].deco = d;
    lua_canvas_table[slot].generation = d->generation;
    lua_canvas_table[slot].owner = owner;
    lua_canvas_table[slot].next_free = -1;
    return LUA_CANVAS_HANDLE(slot, d->generation);
}

static Decoration *lua_canvas_resolve(uint64_t handle) {
    if (handle == 0 || !lua_canvas_table_ready)
        return NULL;
    uint32_t slot = LUA_CANVAS_HANDLE_SLOT(handle);
    if (slot >= LUA_CANVAS_SLOTS)
        return NULL;
    LuaCanvasSlot *s = &lua_canvas_table[slot];
    if (s->deco && s->generation == LUA_CANVAS_HANDLE_GEN(handle))
        return s->deco;
    return NULL;
}

/*
 * Called from decoration_destroy(), which runs for every decoration however
 * it dies: mango.deco.detach, the client unmapping, the client being
 * destroyed, or a config reload.
 *
 * Without this the two halves both break. The slot would keep a pointer to
 * freed memory, so a handle held across a window close would resolve to it.
 * And paint_ref would never be released, so every window that ever carried a
 * decoration would leak a registry entry for the life of the Lua state.
 */
static void lua_canvas_forget(Decoration *d) {
    int32_t slot = lua_canvas_slot_of(d);
    if (slot < 0)
        return; /* not a script-created decoration */

    /* Unref against the state the ref was taken in, not against the global
     * `L`, which is a different state for the duration of a reload. */
    if (d->paint_ref != DECO_PAINT_REF_NONE) {
        if (lua_canvas_table[slot].owner)
            luaL_unref(lua_canvas_table[slot].owner, LUA_REGISTRYINDEX,
                       d->paint_ref);
        d->paint_ref = DECO_PAINT_REF_NONE;
    }

    lua_canvas_table[slot].deco = NULL;
    lua_canvas_table[slot].owner = NULL;
    /* generation is deliberately left behind. It is what a stale handle is
     * compared against, and the next allocation overwrites it. */
    lua_canvas_table[slot].next_free = lua_canvas_free_head;
    lua_canvas_free_head = slot;
}

/*
 * Destroy every decoration whose paint callback lives in `state`. Called from
 * lua_plugin.h immediately before each lua_close(), with that state still
 * open: the paint_ref of every live decoration is an entry in its registry,
 * and a decoration outliving it would call lua_rawgeti on a freed lua_State
 * on the next frame.
 *
 * Keyed on the state rather than "destroy everything", because a reload has
 * two states alive at once. The new init.lua runs inside the fresh state
 * before the old one is closed, so a plugin that attaches its decorations at
 * load time would have them destroyed a moment later by the same reload if
 * this took the blunt form. Decorations created from C, if any ever exist,
 * have no slot here and are left alone.
 */
static void lua_canvas_destroy_for_state(lua_State *state) {
    if (!lua_canvas_table_ready || !state)
        return;
    for (int32_t i = 0; i < LUA_CANVAS_SLOTS; i++) {
        Decoration *d = lua_canvas_table[i].deco;
        if (d && lua_canvas_table[i].owner == state)
            decoration_destroy(d); /* calls lua_canvas_forget(), frees slot i */
    }
}

/* -------------------------------------------------------------------------
 * Drawing context userdata (data-model E-07)
 * ---------------------------------------------------------------------- */
#define LUA_DECO_CTX_MT     "mango.deco.context"
#define LUA_DECO_PATTERN_MT "mango.deco.pattern"

typedef struct {
    cairo_t *cr;           /* borrowed from canvas.c; never owned here */
    uint64_t epoch;        /* must equal the canvas's paint_epoch */
    uint64_t canvas_handle;/* answers "does the decoration still exist" */
    int32_t save_depth;    /* balanced-restore guard (T066) */
} LuaPaintCtx;

typedef struct {
    cairo_pattern_t *pattern; /* owned; released by __gc */
} LuaPattern;

/*
 * Resolve argument 1 to a live context, or raise.
 *
 * Both axes are checked and they answer different questions. The handle
 * catches a context whose decoration has been detached or whose window has
 * closed; the epoch catches a context from an earlier paint of a decoration
 * that is still very much alive. A script that stashes `cr` in an upvalue and
 * draws from a timer hits the second one.
 */
static LuaPaintCtx *lua_deco_ctx_check(lua_State *LL) {
    LuaPaintCtx *ctx = (LuaPaintCtx *)luaL_checkudata(LL, 1, LUA_DECO_CTX_MT);
    Decoration *d = lua_canvas_resolve(ctx->canvas_handle);

    /* The order is the diagnosis. Checked handle first, epoch second, so the
     * message says which axis rejected the context rather than collapsing
     * two different mistakes into one sentence. The contract's exact wording
     * is the prefix; the parenthesis is the part that tells a script author
     * whether they outlived the decoration or only the paint. */
    const char *why = NULL;
    if (!d)
        why = " (its decoration no longer exists)";
    else if (mango_canvas_epoch(&d->canvas) != ctx->epoch)
        why = " (that paint has already finished)";
    else if (!ctx->cr)
        why = " (the context has been released)";

    if (why)
        luaL_error(LL, "cairo context used outside its paint callback%s", why);
    return ctx;
}

/* Every context method returns the context so calls chain (contract §5). */
static int lua_deco_ctx_self(lua_State *LL) {
    lua_pushvalue(LL, 1);
    return 1;
}

/* ---------- enum string maps ---------- */

typedef struct {
    const char *name;
    int value;
} LuaEnumEntry;

static const LuaEnumEntry lua_deco_line_caps[] = {
    {"butt", CAIRO_LINE_CAP_BUTT},
    {"round", CAIRO_LINE_CAP_ROUND},
    {"square", CAIRO_LINE_CAP_SQUARE},
    {NULL, 0}};

static const LuaEnumEntry lua_deco_line_joins[] = {
    {"miter", CAIRO_LINE_JOIN_MITER},
    {"round", CAIRO_LINE_JOIN_ROUND},
    {"bevel", CAIRO_LINE_JOIN_BEVEL},
    {NULL, 0}};

static const LuaEnumEntry lua_deco_operators[] = {
    {"over", CAIRO_OPERATOR_OVER},         {"source", CAIRO_OPERATOR_SOURCE},
    {"in", CAIRO_OPERATOR_IN},             {"out", CAIRO_OPERATOR_OUT},
    {"atop", CAIRO_OPERATOR_ATOP},         {"clear", CAIRO_OPERATOR_CLEAR},
    {"add", CAIRO_OPERATOR_ADD},           {"multiply", CAIRO_OPERATOR_MULTIPLY},
    {"screen", CAIRO_OPERATOR_SCREEN},     {NULL, 0}};

static const LuaEnumEntry lua_deco_antialias[] = {
    {"default", CAIRO_ANTIALIAS_DEFAULT}, {"none", CAIRO_ANTIALIAS_NONE},
    {"gray", CAIRO_ANTIALIAS_GRAY},       {"subpixel", CAIRO_ANTIALIAS_SUBPIXEL},
    {"best", CAIRO_ANTIALIAS_BEST},       {NULL, 0}};

static const LuaEnumEntry lua_deco_extends[] = {
    {"none", CAIRO_EXTEND_NONE},       {"repeat", CAIRO_EXTEND_REPEAT},
    {"reflect", CAIRO_EXTEND_REFLECT}, {"pad", CAIRO_EXTEND_PAD},
    {NULL, 0}};

/* Raises on an unrecognised string, naming what was allowed. Silently
 * falling back to a default is how a typo becomes a rendering bug nobody can
 * find. */
static int lua_deco_enum(lua_State *LL, int idx, const LuaEnumEntry *table,
                         const char *what) {
    const char *s = luaL_checkstring(LL, idx);
    for (const LuaEnumEntry *e = table; e->name; e++) {
        if (strcmp(e->name, s) == 0)
            return e->value;
    }

    char allowed[192];
    size_t used = 0;
    allowed[0] = '\0';
    for (const LuaEnumEntry *e = table; e->name; e++) {
        int n = snprintf(allowed + used, sizeof(allowed) - used, "%s%s",
                         used ? ", " : "", e->name);
        if (n < 0 || (size_t)n >= sizeof(allowed) - used)
            break;
        used += (size_t)n;
    }
    return luaL_error(LL, "%s: unknown value '%s' (expected one of %s)", what,
                      s, allowed);
}

/* ---------- path ---------- */

static int lua_deco_move_to(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_move_to(ctx->cr, luaL_checknumber(LL, 2), luaL_checknumber(LL, 3));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_line_to(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_line_to(ctx->cr, luaL_checknumber(LL, 2), luaL_checknumber(LL, 3));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_rel_line_to(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_rel_line_to(ctx->cr, luaL_checknumber(LL, 2),
                      luaL_checknumber(LL, 3));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_arc(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_arc(ctx->cr, luaL_checknumber(LL, 2), luaL_checknumber(LL, 3),
              luaL_checknumber(LL, 4), luaL_checknumber(LL, 5),
              luaL_checknumber(LL, 6));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_arc_negative(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_arc_negative(ctx->cr, luaL_checknumber(LL, 2),
                       luaL_checknumber(LL, 3), luaL_checknumber(LL, 4),
                       luaL_checknumber(LL, 5), luaL_checknumber(LL, 6));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_rectangle(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_rectangle(ctx->cr, luaL_checknumber(LL, 2), luaL_checknumber(LL, 3),
                    luaL_checknumber(LL, 4), luaL_checknumber(LL, 5));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_close_path(lua_State *LL) {
    cairo_close_path(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_new_sub_path(lua_State *LL) {
    cairo_new_sub_path(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_new_path(lua_State *LL) {
    cairo_new_path(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

/* ---------- paint ---------- */

static int lua_deco_fill(lua_State *LL) {
    cairo_fill(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_fill_preserve(lua_State *LL) {
    cairo_fill_preserve(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_stroke(lua_State *LL) {
    cairo_stroke(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_stroke_preserve(lua_State *LL) {
    cairo_stroke_preserve(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_clip(lua_State *LL) {
    cairo_clip(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_clip_preserve(lua_State *LL) {
    cairo_clip_preserve(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_reset_clip(lua_State *LL) {
    cairo_reset_clip(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_paint(lua_State *LL) {
    cairo_paint(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_paint_with_alpha(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_paint_with_alpha(ctx->cr, luaL_checknumber(LL, 2));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_mask(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    LuaPattern *p =
        (LuaPattern *)luaL_checkudata(LL, 2, LUA_DECO_PATTERN_MT);
    if (!p->pattern)
        return luaL_error(LL, "mask: the pattern has been collected");
    cairo_mask(ctx->cr, p->pattern);
    return lua_deco_ctx_self(LL);
}

/* ---------- source ---------- */

static int lua_deco_set_source_rgba(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_set_source_rgba(ctx->cr, luaL_checknumber(LL, 2),
                          luaL_checknumber(LL, 3), luaL_checknumber(LL, 4),
                          luaL_checknumber(LL, 5));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_set_source(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    LuaPattern *p =
        (LuaPattern *)luaL_checkudata(LL, 2, LUA_DECO_PATTERN_MT);
    if (!p->pattern)
        return luaL_error(LL, "set_source: the pattern has been collected");
    /* cairo_set_source() takes its own reference, so the context keeps the
     * pattern alive even if Lua collects the userdata on the next step
     * (contract §6). Nothing extra is needed here, and adding a reference
     * would leak one. */
    cairo_set_source(ctx->cr, p->pattern);
    return lua_deco_ctx_self(LL);
}

/* ---------- state ---------- */

static int lua_deco_save(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_save(ctx->cr);
    ctx->save_depth++;
    return lua_deco_ctx_self(LL);
}

/*
 * T066. The check happens BEFORE cairo sees the call, which is the whole
 * point: cairo_restore() with an empty stack sets CAIRO_STATUS_INVALID_RESTORE
 * on the context permanently, and every later operation is then discarded in
 * silence. Once it has happened there is nothing to detect and nothing to
 * repair.
 */
static int lua_deco_restore(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    if (ctx->save_depth <= 0)
        return luaL_error(LL, "restore without matching save");
    cairo_restore(ctx->cr);
    ctx->save_depth--;
    return lua_deco_ctx_self(LL);
}

static int lua_deco_set_line_width(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_set_line_width(ctx->cr, luaL_checknumber(LL, 2));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_set_line_cap(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_set_line_cap(ctx->cr, (cairo_line_cap_t)lua_deco_enum(
                                    LL, 2, lua_deco_line_caps, "set_line_cap"));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_set_line_join(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_set_line_join(ctx->cr,
                        (cairo_line_join_t)lua_deco_enum(
                            LL, 2, lua_deco_line_joins, "set_line_join"));
    return lua_deco_ctx_self(LL);
}

/* Cairo copies the dash array, so a stack buffer is enough. The cap is not a
 * cairo limit; it is a refusal to memcpy an unbounded script table onto the
 * compositor's stack. */
#define LUA_DECO_MAX_DASHES 64

static int lua_deco_set_dash(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    luaL_checktype(LL, 2, LUA_TTABLE);
    double offset = luaL_optnumber(LL, 3, 0.0);

    double dashes[LUA_DECO_MAX_DASHES];
    int n = 0;
    for (;;) {
        lua_rawgeti(LL, 2, n + 1);
        if (lua_isnil(LL, -1)) {
            lua_pop(LL, 1);
            break;
        }
        if (!lua_isnumber(LL, -1)) {
            lua_pop(LL, 1);
            return luaL_error(LL, "set_dash: entry %d is not a number", n + 1);
        }
        if (n >= LUA_DECO_MAX_DASHES) {
            lua_pop(LL, 1);
            return luaL_error(LL, "set_dash: at most %d dash lengths",
                              LUA_DECO_MAX_DASHES);
        }
        dashes[n++] = lua_tonumber(LL, -1);
        lua_pop(LL, 1);
    }

    cairo_set_dash(ctx->cr, dashes, n, offset);
    /* A negative dash length is the one input cairo rejects outright, and it
     * rejects it by putting the CONTEXT into an error state, not the call. */
    cairo_status_t st = cairo_status(ctx->cr);
    if (st != CAIRO_STATUS_SUCCESS)
        return luaL_error(LL, "set_dash: %s", cairo_status_to_string(st));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_set_operator(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_set_operator(ctx->cr, (cairo_operator_t)lua_deco_enum(
                                    LL, 2, lua_deco_operators, "set_operator"));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_set_antialias(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_set_antialias(ctx->cr,
                        (cairo_antialias_t)lua_deco_enum(
                            LL, 2, lua_deco_antialias, "set_antialias"));
    return lua_deco_ctx_self(LL);
}

/* ---------- transform ---------- */

static int lua_deco_translate(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_translate(ctx->cr, luaL_checknumber(LL, 2), luaL_checknumber(LL, 3));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_scale(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_scale(ctx->cr, luaL_checknumber(LL, 2), luaL_checknumber(LL, 3));
    return lua_deco_ctx_self(LL);
}

static int lua_deco_rotate(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_rotate(ctx->cr, luaL_checknumber(LL, 2));
    return lua_deco_ctx_self(LL);
}

/* Read one named component of a matrix table, raising with the field name
 * rather than "bad argument #2". */
static double lua_deco_matrix_field(lua_State *LL, int idx, const char *key) {
    lua_getfield(LL, idx, key);
    if (!lua_isnumber(LL, -1))
        luaL_error(LL, "transform: matrix field '%s' is not a number", key);
    double v = lua_tonumber(LL, -1);
    lua_pop(LL, 1);
    return v;
}

/*
 * T079. Two call forms, and the first one is not what contracts/lua-api.md §5
 * originally described.
 *
 * The vendored matrix.lua lost its Cairo constructor during vendoring, so
 * `matrix:to_cairo_matrix()` returns a PLAIN LUA TABLE with the six named
 * components, and shape.lua:945 calls `cr:transform(m:to_cairo_matrix())`
 * with it. There is no matrix userdata to check. The contract was corrected
 * on 2026-09-04 to say "a keyed table or six numbers"; this is that.
 */
static int lua_deco_transform(lua_State *LL) {
    LuaPaintCtx *ctx = lua_deco_ctx_check(LL);
    cairo_matrix_t m;

    if (lua_istable(LL, 2)) {
        m.xx = lua_deco_matrix_field(LL, 2, "xx");
        m.yx = lua_deco_matrix_field(LL, 2, "yx");
        m.xy = lua_deco_matrix_field(LL, 2, "xy");
        m.yy = lua_deco_matrix_field(LL, 2, "yy");
        m.x0 = lua_deco_matrix_field(LL, 2, "x0");
        m.y0 = lua_deco_matrix_field(LL, 2, "y0");
    } else if (lua_isnumber(LL, 2)) {
        m.xx = luaL_checknumber(LL, 2);
        m.yx = luaL_checknumber(LL, 3);
        m.xy = luaL_checknumber(LL, 4);
        m.yy = luaL_checknumber(LL, 5);
        m.x0 = luaL_checknumber(LL, 6);
        m.y0 = luaL_checknumber(LL, 7);
    } else {
        return luaL_error(LL, "transform: expected a matrix table "
                              "{xx,yx,xy,yy,x0,y0} or six numbers");
    }

    cairo_transform(ctx->cr, &m);
    return lua_deco_ctx_self(LL);
}

static int lua_deco_identity_matrix(lua_State *LL) {
    cairo_identity_matrix(lua_deco_ctx_check(LL)->cr);
    return lua_deco_ctx_self(LL);
}

/*
 * A dead context must say so through every entry point, including tostring
 * and equality in a debugger. Nothing here dereferences cr.
 */
static int lua_deco_ctx_tostring(lua_State *LL) {
    LuaPaintCtx *ctx = (LuaPaintCtx *)luaL_checkudata(LL, 1, LUA_DECO_CTX_MT);
    Decoration *d = lua_canvas_resolve(ctx->canvas_handle);
    bool live = ctx->cr && d && mango_canvas_epoch(&d->canvas) == ctx->epoch;
    lua_pushfstring(LL, "mango.deco.context(%s)", live ? "live" : "expired");
    return 1;
}

static const luaL_Reg lua_deco_ctx_methods[] = {
    /* path */
    {"move_to", lua_deco_move_to},
    {"line_to", lua_deco_line_to},
    {"rel_line_to", lua_deco_rel_line_to},
    {"arc", lua_deco_arc},
    {"arc_negative", lua_deco_arc_negative},
    {"rectangle", lua_deco_rectangle},
    {"close_path", lua_deco_close_path},
    {"new_sub_path", lua_deco_new_sub_path},
    {"new_path", lua_deco_new_path},
    /* paint */
    {"fill", lua_deco_fill},
    {"fill_preserve", lua_deco_fill_preserve},
    {"stroke", lua_deco_stroke},
    {"stroke_preserve", lua_deco_stroke_preserve},
    {"clip", lua_deco_clip},
    {"clip_preserve", lua_deco_clip_preserve},
    {"reset_clip", lua_deco_reset_clip},
    {"paint", lua_deco_paint},
    {"paint_with_alpha", lua_deco_paint_with_alpha},
    {"mask", lua_deco_mask},
    /* source */
    {"set_source_rgba", lua_deco_set_source_rgba},
    {"set_source", lua_deco_set_source},
    /* state */
    {"save", lua_deco_save},
    {"restore", lua_deco_restore},
    {"set_line_width", lua_deco_set_line_width},
    {"set_line_cap", lua_deco_set_line_cap},
    {"set_line_join", lua_deco_set_line_join},
    {"set_dash", lua_deco_set_dash},
    {"set_operator", lua_deco_set_operator},
    {"set_antialias", lua_deco_set_antialias},
    /* transform */
    {"translate", lua_deco_translate},
    {"scale", lua_deco_scale},
    {"rotate", lua_deco_rotate},
    {"transform", lua_deco_transform},
    {"identity_matrix", lua_deco_identity_matrix},
    {NULL, NULL}};

/* -------------------------------------------------------------------------
 * Patterns (contract §6, T078)
 * ---------------------------------------------------------------------- */

static LuaPattern *lua_deco_pattern_new(lua_State *LL,
                                        cairo_pattern_t *pattern) {
    if (!pattern) {
        luaL_error(LL, "pattern: allocation failed");
        return NULL;
    }
    cairo_status_t st = cairo_pattern_status(pattern);
    if (st != CAIRO_STATUS_SUCCESS) {
        cairo_pattern_destroy(pattern);
        luaL_error(LL, "pattern: %s", cairo_status_to_string(st));
        return NULL;
    }

    LuaPattern *p = (LuaPattern *)lua_newuserdata(LL, sizeof(*p));
    p->pattern = pattern;
    luaL_setmetatable(LL, LUA_DECO_PATTERN_MT);
    return p;
}

static int lua_deco_pattern_solid(lua_State *LL) {
    lua_deco_pattern_new(
        LL, cairo_pattern_create_rgba(
                luaL_checknumber(LL, 1), luaL_checknumber(LL, 2),
                luaL_checknumber(LL, 3), luaL_checknumber(LL, 4)));
    return 1;
}

static int lua_deco_pattern_linear(lua_State *LL) {
    lua_deco_pattern_new(
        LL, cairo_pattern_create_linear(
                luaL_checknumber(LL, 1), luaL_checknumber(LL, 2),
                luaL_checknumber(LL, 3), luaL_checknumber(LL, 4)));
    return 1;
}

static int lua_deco_pattern_radial(lua_State *LL) {
    lua_deco_pattern_new(
        LL, cairo_pattern_create_radial(
                luaL_checknumber(LL, 1), luaL_checknumber(LL, 2),
                luaL_checknumber(LL, 3), luaL_checknumber(LL, 4),
                luaL_checknumber(LL, 5), luaL_checknumber(LL, 6)));
    return 1;
}

static LuaPattern *lua_deco_pattern_check(lua_State *LL) {
    LuaPattern *p =
        (LuaPattern *)luaL_checkudata(LL, 1, LUA_DECO_PATTERN_MT);
    if (!p->pattern)
        luaL_error(LL, "pattern: this pattern has been collected");
    return p;
}

/*
 * Cairo answers "you added a colour stop to a solid pattern" by latching an
 * error status on the pattern instead of failing the call, which then paints
 * nothing and says nothing. Refuse it here, where the caller can still see
 * which line did it.
 */
static int lua_deco_pattern_add_color_stop(lua_State *LL) {
    LuaPattern *p = lua_deco_pattern_check(LL);
    cairo_pattern_type_t type = cairo_pattern_get_type(p->pattern);
    if (type != CAIRO_PATTERN_TYPE_LINEAR &&
        type != CAIRO_PATTERN_TYPE_RADIAL)
        return luaL_error(
            LL, "add_color_stop: only linear and radial patterns take stops");

    cairo_pattern_add_color_stop_rgba(
        p->pattern, luaL_checknumber(LL, 2), luaL_checknumber(LL, 3),
        luaL_checknumber(LL, 4), luaL_checknumber(LL, 5),
        luaL_checknumber(LL, 6));

    cairo_status_t st = cairo_pattern_status(p->pattern);
    if (st != CAIRO_STATUS_SUCCESS)
        return luaL_error(LL, "add_color_stop: %s",
                          cairo_status_to_string(st));
    lua_pushvalue(LL, 1);
    return 1;
}

static int lua_deco_pattern_set_extend(lua_State *LL) {
    LuaPattern *p = lua_deco_pattern_check(LL);
    cairo_pattern_set_extend(
        p->pattern,
        (cairo_extend_t)lua_deco_enum(LL, 2, lua_deco_extends, "set_extend"));
    lua_pushvalue(LL, 1);
    return 1;
}

static int lua_deco_pattern_gc(lua_State *LL) {
    LuaPattern *p =
        (LuaPattern *)luaL_checkudata(LL, 1, LUA_DECO_PATTERN_MT);
    if (p->pattern) {
        cairo_pattern_destroy(p->pattern);
        p->pattern = NULL;
    }
    return 0;
}

static int lua_deco_pattern_tostring(lua_State *LL) {
    LuaPattern *p =
        (LuaPattern *)luaL_checkudata(LL, 1, LUA_DECO_PATTERN_MT);
    lua_pushfstring(LL, "mango.deco.pattern(%s)",
                    p->pattern ? "live" : "collected");
    return 1;
}

static const luaL_Reg lua_deco_pattern_methods[] = {
    {"add_color_stop", lua_deco_pattern_add_color_stop},
    {"set_extend", lua_deco_pattern_set_extend},
    {NULL, NULL}};

static const luaL_Reg lua_deco_pattern_ctors[] = {
    {"solid", lua_deco_pattern_solid},
    {"linear", lua_deco_pattern_linear},
    {"radial", lua_deco_pattern_radial},
    {NULL, NULL}};

/* -------------------------------------------------------------------------
 * The paint thunk (T067, T069)
 * ---------------------------------------------------------------------- */

/* Rate limit for the paint-error message. A callback that raises every frame
 * would otherwise print at frame rate for as long as it takes to reach the
 * ten-failure cutoff, and on a decoration that is only repainted
 * occasionally that cutoff can be a long way off.
 *
 * The window is global rather than per decoration, because Decoration has no
 * field to hang it on. The consequence is worth stating: one decoration
 * failing at frame rate can swallow the first message from a second one that
 * starts failing in the same second. The count is never lost, only the text.
 */
#define LUA_CANVAS_ERROR_INTERVAL_MS 1000
static uint64_t lua_canvas_last_error_ms = 0;
static uint32_t lua_canvas_errors_suppressed = 0;

static uint64_t lua_canvas_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000);
}

/* Say how many messages the window ate. Called before printing the next one
 * and again when a canvas is switched off, because the cutoff can arrive
 * inside the same second as the first failure - the suppressed count would
 * then never be printed at all, and the log would claim one failure where
 * there were ten. */
static void lua_canvas_flush_suppressed(void) {
    if (!lua_canvas_errors_suppressed)
        return;
    fprintf(stderr, "[lua] deco paint: %u further error%s suppressed\n",
            lua_canvas_errors_suppressed,
            lua_canvas_errors_suppressed == 1 ? "" : "s");
    lua_canvas_errors_suppressed = 0;
}

/* Message handler for lua_pcall: turns the error value into an error plus a
 * traceback, while the failing frames are still on the stack. */
static int lua_canvas_traceback(lua_State *LL) {
    const char *msg = lua_tostring(LL, 1);
    if (msg)
        luaL_traceback(LL, LL, msg, 1);
    else
        lua_pushliteral(LL, "(error object is not a string)");
    return 1;
}

static void lua_canvas_push_state(lua_State *LL, Client *c) {
    lua_createtable(LL, 0, 5);
    lua_pushboolean(LL, selmon && c == selmon->sel);
    lua_setfield(LL, -2, "focused");
    lua_pushboolean(LL, c->isurgent);
    lua_setfield(LL, -2, "urgent");
    lua_pushboolean(LL, c->isfullscreen);
    lua_setfield(LL, -2, "fullscreen");
    lua_pushboolean(LL, c->isfloating);
    lua_setfield(LL, -2, "floating");
    lua_pushboolean(LL, c->ismaximizescreen);
    lua_setfield(LL, -2, "maximized");
}

/*
 * Installed as the canvas's MangoCanvasPaintFn. `user` is the Decoration,
 * which decoration_attach() passes rather than spec->user precisely so this
 * thunk can reach paint_ref and generation.
 *
 * The context userdata is built fresh on every paint and never cached. A
 * cached one would be the same Lua object across paints, so stamping the new
 * epoch onto it would quietly re-validate the very reference T067 exists to
 * reject. One 32-byte userdata per repaint - not per frame, since a canvas
 * repaints only when dirtied or resized - is the price of that guarantee.
 */
static void lua_canvas_paint_thunk(cairo_t *cr, int width, int height,
                                   void *user) {
    Decoration *d = (Decoration *)user;
    if (!d || !d->client)
        return;

    /* One scan answers three questions: is this decoration still in the
     * table, which state owns its callback, and what handle the context
     * validates against. The owner is used rather than the global `L`
     * because the two differ while a reload is in flight. */
    int32_t slot = lua_canvas_slot_of(d);
    lua_State *LS = slot < 0 ? NULL : lua_canvas_table[slot].owner;

    if (!LS || d->paint_ref == DECO_PAINT_REF_NONE) {
        /* The Lua state went away without this decoration going with it.
         * Report the paint as failed so the last good pixels stay up and the
         * ten-failure cutoff eventually stops the retries. */
        mango_canvas_note_paint_failure(&d->canvas);
        return;
    }

    int base = lua_gettop(LS);
    lua_pushcfunction(LS, lua_canvas_traceback);

    lua_rawgeti(LS, LUA_REGISTRYINDEX, d->paint_ref);
    if (!lua_isfunction(LS, -1)) {
        lua_settop(LS, base);
        mango_canvas_note_paint_failure(&d->canvas);
        return;
    }

    LuaPaintCtx *ctx = (LuaPaintCtx *)lua_newuserdata(LS, sizeof(*ctx));
    ctx->cr = cr;
    ctx->epoch = mango_canvas_epoch(&d->canvas);
    ctx->canvas_handle = LUA_CANVAS_HANDLE(slot, d->generation);
    ctx->save_depth = 0;
    luaL_setmetatable(LS, LUA_DECO_CTX_MT);

    lua_pushnumber(LS, (lua_Number)width);
    lua_pushnumber(LS, (lua_Number)height);
    lua_canvas_push_state(LS, d->client);

    Decoration *prev_painting = lua_canvas_painting;
    int prev_in_paint = lua_in_paint;
    lua_canvas_painting = d;
    lua_in_paint = 1;
    int rc = lua_pcall(LS, 4, 0, base + 1);
    lua_in_paint = prev_in_paint;
    lua_canvas_painting = prev_painting;

    /* Unwind whatever the callback left saved, balanced or not. Doing this
     * with cairo_restore() rather than by trusting the script is what keeps
     * the scale canvas.c applied from leaking into the next paint. */
    while (ctx->save_depth > 0) {
        cairo_restore(cr);
        ctx->save_depth--;
    }

    /* The context dies here, not when Lua collects the userdata. The epoch
     * bump in canvas.c would catch a stashed one anyway; clearing cr means a
     * stashed one cannot even reach a dangling pointer in between. */
    ctx->cr = NULL;

    if (rc != LUA_OK) {
        const char *msg = lua_tostring(LS, -1);
        uint64_t now = lua_canvas_now_ms();
        if (lua_canvas_last_error_ms == 0 ||
            now - lua_canvas_last_error_ms >= LUA_CANVAS_ERROR_INTERVAL_MS) {
            lua_canvas_flush_suppressed();
            fprintf(stderr, "[lua] deco paint error: %s\n",
                    msg ? msg : "(unknown error)");
            lua_canvas_last_error_ms = now;
        } else {
            lua_canvas_errors_suppressed++;
        }
        /* No set_buffer: canvas.c declines to commit a failed paint, so the
         * previously drawn pixels stay on screen. A cleared decoration is
         * indistinguishable from one the author removed (T069). */
        mango_canvas_note_paint_failure(&d->canvas);
        /* canvas.c switches the callback off once this paint takes the
         * failure count to MANGO_CANVAS_MAX_FAILURES, and a disabled canvas
         * never calls back again. The count it holds is the tally BEFORE
         * this paint, so this is the last chance to print what the rate
         * limit ate; after the return there is nothing left to print it. */
        if (d->canvas.consecutive_failures + 1 >= MANGO_CANVAS_MAX_FAILURES)
            lua_canvas_flush_suppressed();
    }

    lua_settop(LS, base);
}

/* -------------------------------------------------------------------------
 * mango.deco.attach / detach / redraw / damage (contract §3, T064)
 * ---------------------------------------------------------------------- */

/* attach and detach use lua_plugin.h's LUA_REJECT_IN_PAINT, the same macro
 * the fifteen compositor mutators use. They mutate the list
 * client_draw_decorations() is walking with wl_list_for_each, and detach
 * frees the very node it is standing on: the same hazard as T068 applied to
 * a different list, so the same refusal and the same wording. */

static int lua_deco_fail(lua_State *LL, const char *why) {
    lua_pushnil(LL);
    lua_pushstring(LL, why);
    return 2;
}

/* A client comes in either as the integer handle get_clients() reports or as
 * the whole client table a hook was handed. Accepting only one of the two
 * would make half the documented call sites fail on a type error. */
static Client *lua_deco_client_arg(lua_State *LL, int idx) {
    if (lua_istable(LL, idx)) {
        lua_getfield(LL, idx, "handle");
        if (!lua_isnumber(LL, -1)) {
            lua_pop(LL, 1);
            return NULL;
        }
        uint64_t h = (uint64_t)lua_tonumber(LL, -1);
        lua_pop(LL, 1);
        return lua_handle_resolve(h);
    }
    return lua_handle_resolve((uint64_t)luaL_checkinteger(LL, idx));
}

/* Reject a spec field that is documented but not implemented, by name. The
 * three pointer fields are FR-029. Silence would be worse than either. */
static const char *lua_deco_unsupported_field(lua_State *LL, int idx) {
    static const struct {
        const char *field;
        const char *why;
    } rejected[] = {
        {"on_click", "on_click: pointer interaction not yet supported"},
        {"on_enter", "on_enter: pointer interaction not yet supported"},
        {"on_leave", "on_leave: pointer interaction not yet supported"},
        {NULL, NULL}};

    for (int i = 0; rejected[i].field; i++) {
        lua_getfield(LL, idx, rejected[i].field);
        bool present = !lua_isnil(LL, -1);
        lua_pop(LL, 1);
        if (present)
            return rejected[i].why;
    }
    return NULL;
}

/* Reads a numeric spec field, naming the field when it is the wrong type.
 * luaL_checknumber on a stack slot would report "bad argument #-1", which
 * tells the author nothing about which key they got wrong. */
static int lua_deco_optint(lua_State *LL, int idx, const char *key,
                           int fallback) {
    lua_getfield(LL, idx, key);
    if (lua_isnil(LL, -1)) {
        lua_pop(LL, 1);
        return fallback;
    }
    if (!lua_isnumber(LL, -1))
        return luaL_error(LL, "%s: expected a number", key);
    int v = (int)lua_tonumber(LL, -1);
    lua_pop(LL, 1);
    return v;
}

/* The per-decoration `settle` table, contracts/lua-api.md §3.
 *
 * The clock belongs to the client and only the shaping belongs to the
 * decoration, so this needs no second timer: client_settle_window_box_for()
 * reads the client's time_started and applies these two numbers to it. Two
 * decorations on one window therefore start together and arrive apart.
 *
 * `curve` is refused by name. It selects one of the 256-point tables baked at
 * config parse time (parse_config.h, DECOSETTLE), and baking one per
 * decoration is not worth what it buys; a decoration that wants a different
 * shape gets it from delay and duration.
 *
 * Out-of-range values are refused rather than clamped. src/deco/settle.h
 * clamps as well, defensively, but a script asking for a 2000ms delay and
 * silently getting 500 has no way to learn that from Lua.
 *
 * An unrecognised key is refused too. That is the failure this whole binding
 * exists to repair: a field that looks accepted and does nothing.
 */
/*
 * `blur = true`, or `blur = {strength=, alpha=, radius=}`.
 *
 * Backdrop blur is what separates glass from mere translucency, and a paint
 * callback cannot produce it: Cairo is handed the decoration's own surface and
 * can never sample what is behind it. scenefx supplies it as a wlr_scene_blur
 * NODE, and there is no blur setter for a wlr_scene_buffer, which is what a
 * decoration is. So asking for blur here adds a node underneath; see
 * decoration_attach().
 *
 * Ranges are refused rather than clamped, for the reason settle gives: a
 * script that asks for alpha 3 and silently gets 1 has no way to find out.
 */
static const char *lua_deco_read_blur(lua_State *LL, int idx,
                                      DecorationSpec *spec) {
    lua_getfield(LL, idx, "blur");
    if (lua_isnil(LL, -1)) {
        lua_pop(LL, 1);
        return NULL;
    }
    if (lua_isboolean(LL, -1)) {
        spec->blur = lua_toboolean(LL, -1);
        lua_pop(LL, 1);
        spec->blur_strength = 1.0f;
        spec->blur_alpha = 1.0f;
        spec->blur_radius = 0;
        return NULL;
    }
    if (!lua_istable(LL, -1)) {
        lua_pop(LL, 1);
        return "blur: expected true, or a table of {strength=, alpha=, "
               "radius=}";
    }

    const int t = lua_gettop(LL);
    const char *err = NULL;

    lua_pushnil(LL);
    while (!err && lua_next(LL, t)) {
        /* lua_type, not lua_isstring: lua_tostring on a number key would
         * convert it in place and break the lua_next walk. */
        const char *k =
            lua_type(LL, -2) == LUA_TSTRING ? lua_tostring(LL, -2) : NULL;
        if (!k)
            err = "blur: keys must be strings; expected strength, alpha or "
                  "radius";
        else if (strcmp(k, "strength") != 0 && strcmp(k, "alpha") != 0 &&
                 strcmp(k, "radius") != 0)
            err = "blur: unknown key; expected strength, alpha or radius";
        lua_pop(LL, 1);
        if (err)
            lua_pop(LL, 1);
    }
    if (err) {
        lua_pop(LL, 1);
        return err;
    }

    double strength = 1.0, alpha = 1.0, radius = 0.0;
    lua_getfield(LL, t, "strength");
    if (!lua_isnil(LL, -1)) {
        if (!lua_isnumber(LL, -1)) {
            lua_pop(LL, 2);
            return "blur.strength: expected a number";
        }
        strength = lua_tonumber(LL, -1);
    }
    lua_pop(LL, 1);
    lua_getfield(LL, t, "alpha");
    if (!lua_isnil(LL, -1)) {
        if (!lua_isnumber(LL, -1)) {
            lua_pop(LL, 2);
            return "blur.alpha: expected a number";
        }
        alpha = lua_tonumber(LL, -1);
    }
    lua_pop(LL, 1);
    lua_getfield(LL, t, "radius");
    if (!lua_isnil(LL, -1)) {
        if (!lua_isnumber(LL, -1)) {
            lua_pop(LL, 2);
            return "blur.radius: expected a number";
        }
        radius = lua_tonumber(LL, -1);
    }
    lua_pop(LL, 1);
    lua_pop(LL, 1);

    if (!(strength >= 0.0 && strength <= 1.0))
        return "blur.strength: must be between 0 and 1";
    if (!(alpha >= 0.0 && alpha <= 1.0))
        return "blur.alpha: must be between 0 and 1";
    if (!(radius >= 0.0 && radius <= 200.0))
        return "blur.radius: must be between 0 and 200";

    spec->blur = true;
    spec->blur_strength = (float)strength;
    spec->blur_alpha = (float)alpha;
    spec->blur_radius = (int32_t)radius;
    return NULL;
}

static const char *lua_deco_read_settle(lua_State *LL, int idx,
                                        DecorationSpec *spec) {
    lua_getfield(LL, idx, "settle");
    if (lua_isnil(LL, -1)) {
        lua_pop(LL, 1);
        return NULL;
    }
    if (!lua_istable(LL, -1)) {
        lua_pop(LL, 1);
        return "settle: expected a table of {delay=, duration=}";
    }
    const int t = lua_gettop(LL);
    const char *err = NULL;

    lua_pushnil(LL);
    while (!err && lua_next(LL, t)) {
        /* lua_type, not lua_isstring: lua_tostring on a *number* key would
         * convert it in place and break the lua_next walk. */
        const char *k =
            lua_type(LL, -2) == LUA_TSTRING ? lua_tostring(LL, -2) : NULL;
        if (!k)
            err = "settle: keys must be strings; expected delay or duration";
        else if (strcmp(k, "curve") == 0)
            err = "settle.curve: a per-decoration curve is not supported. The "
                  "curve names a baked table; set deco_settle_curve instead";
        else if (strcmp(k, "delay") != 0 && strcmp(k, "duration") != 0)
            err = "settle: unknown key; expected delay or duration";
        lua_pop(LL, 1);
        if (err)
            lua_pop(LL, 1); /* the key lua_next left behind */
    }
    if (err) {
        lua_pop(LL, 1);
        return err;
    }

    int32_t delay = config.deco_settle_delay;
    int32_t duration = config.deco_settle_duration;

    lua_getfield(LL, t, "delay");
    if (!lua_isnil(LL, -1)) {
        if (!lua_isnumber(LL, -1)) {
            lua_pop(LL, 2);
            return "settle.delay: expected a number";
        }
        delay = (int32_t)lua_tonumber(LL, -1);
    }
    lua_pop(LL, 1);

    lua_getfield(LL, t, "duration");
    if (!lua_isnil(LL, -1)) {
        if (!lua_isnumber(LL, -1)) {
            lua_pop(LL, 2);
            return "settle.duration: expected a number";
        }
        duration = (int32_t)lua_tonumber(LL, -1);
    }
    lua_pop(LL, 1);
    lua_pop(LL, 1); /* the settle table */

    if (delay < 0 || delay > 500)
        return "settle.delay: must be between 0 and 500 ms, the same range "
               "deco_settle_delay takes";
    if (duration < 0 || duration > 2000)
        return "settle.duration: must be between 0 and 2000 ms, the same "
               "range deco_settle_duration takes";

    spec->settle_override = true;
    spec->settle_delay = delay;
    spec->settle_duration = duration;
    return NULL;
}

static int lua_api_deco_attach(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "deco.attach");

    Client *c = lua_deco_client_arg(LL, 1);
    luaL_checktype(LL, 2, LUA_TTABLE);
    if (!c)
        return lua_deco_fail(LL, "invalid or dead client handle");

    const char *unsupported = lua_deco_unsupported_field(LL, 2);
    if (unsupported)
        return lua_deco_fail(LL, unsupported);

    DecorationSpec spec = {0};

    /* anchor */
    lua_getfield(LL, 2, "anchor");
    if (!lua_isstring(LL, -1)) {
        lua_pop(LL, 1);
        return lua_deco_fail(LL, "anchor: required, one of top, right, "
                                 "bottom, left, overlay");
    }
    const char *anchor = lua_tostring(LL, -1);
    if (strcmp(anchor, "top") == 0)
        spec.anchor = DECO_TOP;
    else if (strcmp(anchor, "right") == 0)
        spec.anchor = DECO_RIGHT;
    else if (strcmp(anchor, "bottom") == 0)
        spec.anchor = DECO_BOTTOM;
    else if (strcmp(anchor, "left") == 0)
        spec.anchor = DECO_LEFT;
    else if (strcmp(anchor, "overlay") == 0)
        spec.anchor = DECO_OVERLAY;
    else {
        lua_pop(LL, 1);
        return lua_deco_fail(LL, "anchor: expected one of top, right, bottom, "
                                 "left, overlay");
    }
    lua_pop(LL, 1);

    /* layer */
    lua_getfield(LL, 2, "layer");
    if (lua_isnil(LL, -1))
        spec.layer = DECO_BELOW;
    else {
        const char *layer = lua_tostring(LL, -1);
        if (layer && strcmp(layer, "below") == 0)
            spec.layer = DECO_BELOW;
        else if (layer && strcmp(layer, "above") == 0)
            spec.layer = DECO_ABOVE;
        else {
            lua_pop(LL, 1);
            return lua_deco_fail(LL, "layer: expected below or above");
        }
    }
    lua_pop(LL, 1);

    /* stretch */
    lua_getfield(LL, 2, "stretch");
    if (lua_isnil(LL, -1))
        spec.stretch = STRETCH_NONE;
    else {
        const char *stretch = lua_tostring(LL, -1);
        if (stretch && strcmp(stretch, "none") == 0)
            spec.stretch = STRETCH_NONE;
        else if (stretch && strcmp(stretch, "x") == 0)
            spec.stretch = STRETCH_X;
        else if (stretch && strcmp(stretch, "y") == 0)
            spec.stretch = STRETCH_Y;
        else if (stretch && strcmp(stretch, "both") == 0)
            spec.stretch = STRETCH_BOTH;
        else {
            lua_pop(LL, 1);
            return lua_deco_fail(LL,
                                 "stretch: expected none, x, y or both");
        }
    }
    lua_pop(LL, 1);

    const char *settle_err = lua_deco_read_settle(LL, 2, &spec);
    if (settle_err)
        return lua_deco_fail(LL, settle_err);

    const char *blur_err = lua_deco_read_blur(LL, 2, &spec);
    if (blur_err)
        return lua_deco_fail(LL, blur_err);

    spec.extent = lua_deco_optint(LL, 2, "extent", 0);
    spec.standoff = lua_deco_optint(LL, 2, "standoff", 0);
    spec.min_w = lua_deco_optint(LL, 2, "min_w", 0);
    spec.min_h = lua_deco_optint(LL, 2, "min_h", 0);

    if (spec.anchor != DECO_OVERLAY && spec.extent < 1)
        return lua_deco_fail(
            LL, "extent: an anchored decoration needs at least 1 pixel");
    if (spec.min_w < 0 || spec.min_h < 0)
        return lua_deco_fail(LL, "min_w and min_h must not be negative");

    /* paint — checked last, because it is the one field this has to keep a
     * reference to, and a reference taken before a later field fails would
     * have to be given back. */
    lua_getfield(LL, 2, "paint");
    if (!lua_isfunction(LL, -1)) {
        lua_pop(LL, 1);
        return lua_deco_fail(LL, "paint: a paint function is required");
    }

    spec.paint_fn = lua_canvas_paint_thunk;
    spec.user = NULL;

    Decoration *d = decoration_attach(c, &spec);
    if (!d) {
        lua_pop(LL, 1);
        return lua_deco_fail(LL, "the client cannot take a decoration right "
                                 "now (unmapped, or an unmanaged X11 surface)");
    }

    uint64_t handle = lua_canvas_handle_alloc(d, LL);
    if (handle == 0) {
        decoration_destroy(d);
        lua_pop(LL, 1);
        return lua_deco_fail(LL, "decoration table full");
    }

    /* luaL_ref pops the function. */
    d->paint_ref = luaL_ref(LL, LUA_REGISTRYINDEX);

    /* A freshly attached decoration is dirty but nothing has asked for a
     * frame. client_draw_frame() returns early unless need_output_flush is
     * set, so without this the first paint waits for the window to move. */
    decoration_redraw(d);

    lua_pushnumber(LL, (lua_Number)handle);
    return 1;
}

static int lua_api_deco_detach(lua_State *LL) {
    LUA_REJECT_IN_PAINT(LL, "deco.detach");
    Decoration *d = lua_canvas_resolve((uint64_t)luaL_checkinteger(LL, 1));
    if (!d) {
        lua_pushboolean(LL, 0);
        return 1;
    }
    Client *c = d->client;
    decoration_destroy(d);
    /* The node is gone; the frame that removes it still has to be asked for. */
    if (c) {
        c->need_output_flush = true;
        if (c->mon && c->mon->wlr_output)
            wlr_output_schedule_frame(c->mon->wlr_output);
    }
    lua_pushboolean(LL, 1);
    return 1;
}

/* Redrawing the decoration being painted is refused rather than dropped:
 * canvas.c clears the dirty flag after the callback returns, so marking it
 * from inside would look like it worked and never repaint. */
static int lua_api_deco_redraw(lua_State *LL) {
    Decoration *d = lua_canvas_resolve((uint64_t)luaL_checkinteger(LL, 1));
    if (!d) {
        lua_pushboolean(LL, 0);
        return 1;
    }
    if (d == lua_canvas_painting)
        return luaL_error(LL, "mango.deco.redraw: cannot redraw the "
                              "decoration currently being painted");
    decoration_redraw(d);
    lua_pushboolean(LL, 1);
    return 1;
}

static int lua_api_deco_damage(lua_State *LL) {
    Decoration *d = lua_canvas_resolve((uint64_t)luaL_checkinteger(LL, 1));
    if (!d) {
        lua_pushboolean(LL, 0);
        return 1;
    }
    if (d == lua_canvas_painting)
        return luaL_error(LL, "mango.deco.damage: cannot damage the "
                              "decoration currently being painted");
    int32_t x = (int32_t)luaL_checknumber(LL, 2);
    int32_t y = (int32_t)luaL_checknumber(LL, 3);
    int32_t w = (int32_t)luaL_checknumber(LL, 4);
    int32_t h = (int32_t)luaL_checknumber(LL, 5);
    lua_pushboolean(LL, decoration_damage(d, x, y, w, h));
    return 1;
}

static const luaL_Reg lua_deco_api[] = {{"attach", lua_api_deco_attach},
                                        {"detach", lua_api_deco_detach},
                                        {"redraw", lua_api_deco_redraw},
                                        {"damage", lua_api_deco_damage},
                                        {NULL, NULL}};

/* -------------------------------------------------------------------------
 * Registration
 *
 * Called from lua_register_mango_api() in lua_plugin.h with the `mango` table
 * on top of the stack, the same way ui_register_lua_api() attaches mango.ui.
 * Metatables live in the registry, so a reload into a fresh state builds them
 * again; there is nothing to tear down.
 * ---------------------------------------------------------------------- */
static void lua_canvas_register_api(lua_State *LL) {
    if (!lua_canvas_table_ready)
        lua_canvas_table_init();

    /* context metatable: complete at registration time, never patched later */
    luaL_newmetatable(LL, LUA_DECO_CTX_MT);
    lua_newtable(LL);
    luaL_setfuncs(LL, lua_deco_ctx_methods, 0);
    lua_setfield(LL, -2, "__index");
    lua_pushcfunction(LL, lua_deco_ctx_tostring);
    lua_setfield(LL, -2, "__tostring");
    /* No __gc: the cairo_t is borrowed from canvas.c, which destroys it. */
    lua_pushstring(LL, "mango.deco.context");
    lua_setfield(LL, -2, "__metatable"); /* getmetatable() cannot reach in */
    lua_pop(LL, 1);

    /* pattern metatable */
    luaL_newmetatable(LL, LUA_DECO_PATTERN_MT);
    lua_newtable(LL);
    luaL_setfuncs(LL, lua_deco_pattern_methods, 0);
    lua_setfield(LL, -2, "__index");
    lua_pushcfunction(LL, lua_deco_pattern_gc);
    lua_setfield(LL, -2, "__gc");
    lua_pushcfunction(LL, lua_deco_pattern_tostring);
    lua_setfield(LL, -2, "__tostring");
    lua_pushstring(LL, "mango.deco.pattern");
    lua_setfield(LL, -2, "__metatable");
    lua_pop(LL, 1);

    /* mango.deco */
    luaL_newlib(LL, lua_deco_api);
    luaL_newlib(LL, lua_deco_pattern_ctors);
    lua_setfield(LL, -2, "pattern");
    lua_setfield(LL, -2, "deco");
}
