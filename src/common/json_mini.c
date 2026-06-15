/*
 * json_mini.c — JSON reader/writer for mango-ui IPC.
 * See json_mini.h for scope & limitations.
 */
#include "json_mini.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *skip_ws(const char *p) {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    return p;
}

/* Find `"field":` inside the top-level object pointed at by `obj` (which must
 * start at the `{`). Returns pointer to the first non-ws char of the value,
 * or NULL if not found. Honors brace/bracket depth and skips over string
 * literals so a field name appearing inside a value string doesn't confuse us. */
static const char *find_field(const char *obj, const char *field) {
    if (!obj || *obj != '{') return NULL;
    size_t fn = strlen(field);
    int depth = 0;
    const char *p = obj;
    while (*p) {
        if (*p == '{' || *p == '[') { depth++; p++; continue; }
        if (*p == '}' || *p == ']') { depth--; p++; if (depth == 0) return NULL; continue; }
        if (*p == '"') {
            const char *key_start = p + 1;
            p++;
            while (*p && *p != '"') {
                if (*p == '\\' && p[1]) p += 2;
                else p++;
            }
            size_t key_len = (size_t)(p - key_start);
            if (*p == '"') p++;
            if (depth == 1 && key_len == fn && strncmp(key_start, field, fn) == 0) {
                p = skip_ws(p);
                if (*p != ':') continue;
                p++;
                p = skip_ws(p);
                return p;
            }
            continue;
        }
        p++;
    }
    return NULL;
}

/* Given a pointer to the start of a JSON value, find its end. Returns pointer
 * one past the last character of the value, or NULL on malformed input. */
static const char *value_end(const char *v) {
    if (!v) return NULL;
    if (*v == '"') {
        const char *p = v + 1;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p += 2;
            else p++;
        }
        if (*p != '"') return NULL;
        return p + 1;
    }
    if (*v == '{' || *v == '[') {
        char open = *v;
        char close = (open == '{') ? '}' : ']';
        int depth = 0;
        const char *p = v;
        while (*p) {
            if (*p == '"') {
                p++;
                while (*p && *p != '"') {
                    if (*p == '\\' && p[1]) p += 2;
                    else p++;
                }
                if (*p == '"') p++;
                continue;
            }
            if (*p == open) depth++;
            else if (*p == close) {
                depth--;
                if (depth == 0) return p + 1;
            }
            p++;
        }
        return NULL;
    }
    const char *p = v;
    while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
        p++;
    return p;
}

int json_mini_streq(const char *p, size_t len, const char *s) {
    if (!p || !s) return 0;
    size_t sl = strlen(s);
    return sl == len && strncmp(p, s, len) == 0;
}

int json_mini_parse_frame(const char *line, JsonFrame *out) {
    memset(out, 0, sizeof(*out));
    if (!line) return 0;
    const char *p = skip_ws(line);
    if (*p != '{') return 0;

    const char *v = find_field(p, "id");
    if (v) {
        char *endp = NULL;
        unsigned long long n = strtoull(v, &endp, 10);
        if (endp != v) {
            out->has_id = 1;
            out->id     = (uint64_t)n;
        }
    }

    v = find_field(p, "result");
    if (v) {
        const char *end = value_end(v);
        if (end) {
            out->has_result   = 1;
            out->result_start = v;
            out->result_len   = (size_t)(end - v);
        }
    }

    v = find_field(p, "error");
    if (v && *v == '{') {
        out->has_error = 1;
        const char *code = find_field(v, "code");
        if (code) out->error_code = (int)strtol(code, NULL, 10);
        const char *msg = find_field(v, "message");
        if (msg && *msg == '"') {
            const char *start = msg + 1;
            const char *end   = start;
            while (*end && *end != '"') {
                if (*end == '\\' && end[1]) end += 2;
                else end++;
            }
            out->error_message_start = start;
            out->error_message_len   = (size_t)(end - start);
        }
    }

    v = find_field(p, "event");
    if (v && *v == '"') {
        out->is_event = 1;
        const char *start = v + 1;
        const char *end   = start;
        while (*end && *end != '"') {
            if (*end == '\\' && end[1]) end += 2;
            else end++;
        }
        out->event_name_start = start;
        out->event_name_len   = (size_t)(end - start);

        const char *d = find_field(p, "data");
        if (d) {
            const char *de = value_end(d);
            if (de) {
                out->event_data_start = d;
                out->event_data_len   = (size_t)(de - d);
            }
        }
    }

    return (out->has_id || out->is_event || out->has_result || out->has_error) ? 1 : 0;
}

int json_mini_result_has_true_field(const char *res, size_t len, const char *field) {
    if (!res || !field) return 0;
    size_t fn = strlen(field);
    for (size_t i = 0; i + fn + 2 < len; i++) {
        if (res[i] != '"') continue;
        if (strncmp(res + i + 1, field, fn) != 0) continue;
        if (res[i + 1 + fn] != '"') continue;
        size_t j = i + 2 + fn;
        while (j < len && (res[j] == ' ' || res[j] == '\t')) j++;
        if (j < len && res[j] != ':') continue;
        j++;
        while (j < len && (res[j] == ' ' || res[j] == '\t')) j++;
        if (j + 4 <= len && strncmp(res + j, "true", 4) == 0) return 1;
    }
    return 0;
}

int json_mini_format_hello(char *buf, size_t cap, uint64_t id, uint32_t version) {
    int n = snprintf(buf, cap,
                     "{\"id\":%llu,\"kind\":\"hello\",\"version\":%u}",
                     (unsigned long long)id, (unsigned)version);
    if (n < 0 || (size_t)n >= cap) return -1;
    return n;
}

int json_mini_format_ping(char *buf, size_t cap, uint64_t id) {
    int n = snprintf(buf, cap,
                     "{\"id\":%llu,\"kind\":\"ping\"}",
                     (unsigned long long)id);
    if (n < 0 || (size_t)n >= cap) return -1;
    return n;
}

/* ==================================================================
 * JsonValue tree parser — arena-allocated, one free() per document.
 * ================================================================== */

#define JSON_ARENA_BLOCK_SIZE (16 * 1024)
#define JSON_MAX_PARSE_DEPTH  32

typedef struct ArenaBlock {
    struct ArenaBlock *next;
    size_t             used;
    size_t             cap;
    char               data[];
} ArenaBlock;

struct JsonArena {
    ArenaBlock *head;
};

JsonArena *json_arena_new(void) {
    JsonArena *a = (JsonArena *)calloc(1, sizeof(*a));
    return a;
}

void json_arena_free(JsonArena *a) {
    if (!a) return;
    ArenaBlock *b = a->head;
    while (b) {
        ArenaBlock *n = b->next;
        free(b);
        b = n;
    }
    free(a);
}

static void *arena_alloc(JsonArena *a, size_t size) {
    if (!a) return NULL;
    size = (size + 7) & ~(size_t)7; /* 8-byte align */
    if (!a->head || a->head->used + size > a->head->cap) {
        size_t cap = JSON_ARENA_BLOCK_SIZE;
        if (size > cap) cap = size + 64;
        ArenaBlock *b = (ArenaBlock *)malloc(sizeof(*b) + cap);
        if (!b) return NULL;
        b->next = a->head;
        b->used = 0;
        b->cap  = cap;
        a->head = b;
    }
    void *out = a->head->data + a->head->used;
    a->head->used += size;
    return out;
}

static char *arena_strndup(JsonArena *a, const char *s, size_t n) {
    char *p = (char *)arena_alloc(a, n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

typedef struct {
    const char *src;
    const char *end;
    JsonArena  *arena;
    int         depth;
} ParseCtx;

static JsonValue *parse_value(ParseCtx *pc);

static int parse_hex4(const char *p, unsigned *out) {
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        char c = p[i];
        unsigned d;
        if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
        else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a') + 10;
        else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A') + 10;
        else return -1;
        v = (v << 4) | d;
    }
    *out = v;
    return 0;
}

static int encode_utf8(unsigned cp, char *dst) {
    if (cp < 0x80)       { dst[0] = (char)cp; return 1; }
    if (cp < 0x800)      { dst[0] = (char)(0xC0 | (cp >> 6));
                           dst[1] = (char)(0x80 | (cp & 0x3F)); return 2; }
    if (cp < 0x10000)    { dst[0] = (char)(0xE0 | (cp >> 12));
                           dst[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
                           dst[2] = (char)(0x80 | (cp & 0x3F)); return 3; }
    dst[0] = (char)(0xF0 | (cp >> 18));
    dst[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    dst[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    dst[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

static void skip_ws_ctx(ParseCtx *pc) {
    while (pc->src < pc->end) {
        char c = *pc->src;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') pc->src++;
        else break;
    }
}

static JsonValue *parse_string(ParseCtx *pc) {
    if (pc->src >= pc->end || *pc->src != '"') return NULL;
    pc->src++;
    const char *start = pc->src;
    size_t rough_len = 0;
    while (pc->src < pc->end && *pc->src != '"') {
        if (*pc->src == '\\' && pc->src + 1 < pc->end) {
            pc->src += 2;
            rough_len += 2;
        } else {
            pc->src++;
            rough_len++;
        }
    }
    if (pc->src >= pc->end) return NULL;
    const char *raw_end = pc->src;
    pc->src++; /* closing quote */

    /* Allocate a buffer up to rough_len (decoding only shrinks) and decode. */
    char *buf = (char *)arena_alloc(pc->arena, rough_len + 1);
    if (!buf) return NULL;
    size_t out_len = 0;
    for (const char *p = start; p < raw_end;) {
        if (*p != '\\') {
            buf[out_len++] = *p++;
            continue;
        }
        if (p + 1 >= raw_end) { buf[out_len++] = '\\'; p++; continue; }
        char esc = p[1];
        switch (esc) {
            case '"':  buf[out_len++] = '"';  p += 2; break;
            case '\\': buf[out_len++] = '\\'; p += 2; break;
            case '/':  buf[out_len++] = '/';  p += 2; break;
            case 'b':  buf[out_len++] = '\b'; p += 2; break;
            case 'f':  buf[out_len++] = '\f'; p += 2; break;
            case 'n':  buf[out_len++] = '\n'; p += 2; break;
            case 'r':  buf[out_len++] = '\r'; p += 2; break;
            case 't':  buf[out_len++] = '\t'; p += 2; break;
            case 'u': {
                if (p + 6 > raw_end) return NULL;
                unsigned cp;
                if (parse_hex4(p + 2, &cp) < 0) return NULL;
                out_len += (size_t)encode_utf8(cp, buf + out_len);
                p += 6;
                break;
            }
            default: return NULL;
        }
    }
    buf[out_len] = '\0';

    JsonValue *v = (JsonValue *)arena_alloc(pc->arena, sizeof(JsonValue));
    if (!v) return NULL;
    v->type = JM_STRING;
    v->str.data = buf;
    v->str.len  = out_len;
    return v;
}

static JsonValue *parse_number(ParseCtx *pc) {
    const char *start = pc->src;
    if (pc->src < pc->end && (*pc->src == '-' || *pc->src == '+')) pc->src++;
    while (pc->src < pc->end && (isdigit((unsigned char)*pc->src) ||
           *pc->src == '.' || *pc->src == 'e' || *pc->src == 'E' ||
           *pc->src == '-' || *pc->src == '+'))
        pc->src++;
    char tmp[64];
    size_t n = (size_t)(pc->src - start);
    if (n >= sizeof(tmp)) return NULL;
    memcpy(tmp, start, n);
    tmp[n] = '\0';
    JsonValue *v = (JsonValue *)arena_alloc(pc->arena, sizeof(JsonValue));
    if (!v) return NULL;
    v->type = JM_NUMBER;
    v->num  = strtod(tmp, NULL);
    return v;
}

static JsonValue *parse_array(ParseCtx *pc) {
    if (pc->depth++ > JSON_MAX_PARSE_DEPTH) return NULL;
    if (pc->src >= pc->end || *pc->src != '[') { pc->depth--; return NULL; }
    pc->src++;
    JsonValue *v = (JsonValue *)arena_alloc(pc->arena, sizeof(JsonValue));
    if (!v) { pc->depth--; return NULL; }
    v->type = JM_ARRAY;
    v->arr.count = 0;
    v->arr.cap   = 0;
    v->arr.items = NULL;

    skip_ws_ctx(pc);
    if (pc->src < pc->end && *pc->src == ']') {
        pc->src++;
        pc->depth--;
        return v;
    }
    for (;;) {
        skip_ws_ctx(pc);
        JsonValue *item = parse_value(pc);
        if (!item) { pc->depth--; return NULL; }
        if (v->arr.count >= v->arr.cap) {
            size_t new_cap = v->arr.cap ? v->arr.cap * 2 : 4;
            JsonValue **na = (JsonValue **)arena_alloc(pc->arena,
                                                      sizeof(JsonValue *) * new_cap);
            if (!na) { pc->depth--; return NULL; }
            if (v->arr.items)
                memcpy(na, v->arr.items, sizeof(JsonValue *) * v->arr.count);
            v->arr.items = na;
            v->arr.cap   = new_cap;
        }
        v->arr.items[v->arr.count++] = item;

        skip_ws_ctx(pc);
        if (pc->src >= pc->end) { pc->depth--; return NULL; }
        if (*pc->src == ',') { pc->src++; continue; }
        if (*pc->src == ']') { pc->src++; pc->depth--; return v; }
        pc->depth--;
        return NULL;
    }
}

static JsonValue *parse_object(ParseCtx *pc) {
    if (pc->depth++ > JSON_MAX_PARSE_DEPTH) return NULL;
    if (pc->src >= pc->end || *pc->src != '{') { pc->depth--; return NULL; }
    pc->src++;
    JsonValue *v = (JsonValue *)arena_alloc(pc->arena, sizeof(JsonValue));
    if (!v) { pc->depth--; return NULL; }
    v->type = JM_OBJECT;
    v->obj.count  = 0;
    v->obj.cap    = 0;
    v->obj.keys   = NULL;
    v->obj.values = NULL;

    skip_ws_ctx(pc);
    if (pc->src < pc->end && *pc->src == '}') {
        pc->src++; pc->depth--; return v;
    }
    for (;;) {
        skip_ws_ctx(pc);
        if (pc->src >= pc->end || *pc->src != '"') { pc->depth--; return NULL; }
        JsonValue *k = parse_string(pc);
        if (!k) { pc->depth--; return NULL; }
        skip_ws_ctx(pc);
        if (pc->src >= pc->end || *pc->src != ':') { pc->depth--; return NULL; }
        pc->src++;
        skip_ws_ctx(pc);
        JsonValue *val = parse_value(pc);
        if (!val) { pc->depth--; return NULL; }

        if (v->obj.count >= v->obj.cap) {
            size_t new_cap = v->obj.cap ? v->obj.cap * 2 : 4;
            char **nk = (char **)arena_alloc(pc->arena, sizeof(char *) * new_cap);
            JsonValue **nv = (JsonValue **)arena_alloc(pc->arena,
                                                       sizeof(JsonValue *) * new_cap);
            if (!nk || !nv) { pc->depth--; return NULL; }
            if (v->obj.keys)   memcpy(nk, v->obj.keys,   sizeof(char *) * v->obj.count);
            if (v->obj.values) memcpy(nv, v->obj.values, sizeof(JsonValue *) * v->obj.count);
            v->obj.keys   = nk;
            v->obj.values = nv;
            v->obj.cap    = new_cap;
        }
        v->obj.keys[v->obj.count]   = k->str.data;
        v->obj.values[v->obj.count] = val;
        v->obj.count++;

        skip_ws_ctx(pc);
        if (pc->src >= pc->end) { pc->depth--; return NULL; }
        if (*pc->src == ',') { pc->src++; continue; }
        if (*pc->src == '}') { pc->src++; pc->depth--; return v; }
        pc->depth--;
        return NULL;
    }
}

static JsonValue *parse_value(ParseCtx *pc) {
    skip_ws_ctx(pc);
    if (pc->src >= pc->end) return NULL;
    char c = *pc->src;
    if (c == '{') return parse_object(pc);
    if (c == '[') return parse_array(pc);
    if (c == '"') return parse_string(pc);
    if (c == 't' && pc->src + 4 <= pc->end && memcmp(pc->src, "true", 4) == 0) {
        pc->src += 4;
        JsonValue *v = (JsonValue *)arena_alloc(pc->arena, sizeof(JsonValue));
        if (!v) return NULL;
        v->type = JM_BOOL; v->b = 1; return v;
    }
    if (c == 'f' && pc->src + 5 <= pc->end && memcmp(pc->src, "false", 5) == 0) {
        pc->src += 5;
        JsonValue *v = (JsonValue *)arena_alloc(pc->arena, sizeof(JsonValue));
        if (!v) return NULL;
        v->type = JM_BOOL; v->b = 0; return v;
    }
    if (c == 'n' && pc->src + 4 <= pc->end && memcmp(pc->src, "null", 4) == 0) {
        pc->src += 4;
        JsonValue *v = (JsonValue *)arena_alloc(pc->arena, sizeof(JsonValue));
        if (!v) return NULL;
        v->type = JM_NULL; return v;
    }
    return parse_number(pc);
}

JsonValue *json_parse_slice(JsonArena *arena, const char *src, size_t len) {
    if (!arena || !src) return NULL;
    ParseCtx pc = { .src = src, .end = src + len, .arena = arena, .depth = 0 };
    return parse_value(&pc);
}

JsonValue *json_parse(JsonArena *arena, const char *src) {
    if (!src) return NULL;
    return json_parse_slice(arena, src, strlen(src));
}

const JsonValue *json_obj_get(const JsonValue *v, const char *key) {
    if (!v || v->type != JM_OBJECT || !key) return NULL;
    for (size_t i = 0; i < v->obj.count; i++) {
        if (strcmp(v->obj.keys[i], key) == 0) return v->obj.values[i];
    }
    return NULL;
}

int json_as_bool(const JsonValue *v, int fallback) {
    if (!v) return fallback;
    if (v->type == JM_BOOL) return v->b;
    if (v->type == JM_NUMBER) return v->num != 0.0;
    return fallback;
}

double json_as_number(const JsonValue *v, double fallback) {
    if (!v) return fallback;
    if (v->type == JM_NUMBER) return v->num;
    if (v->type == JM_BOOL)   return (double)v->b;
    return fallback;
}

const char *json_as_string(const JsonValue *v, size_t *out_len) {
    if (!v || v->type != JM_STRING) { if (out_len) *out_len = 0; return NULL; }
    if (out_len) *out_len = v->str.len;
    return v->str.data;
}

/* ==================================================================
 * Lua-table → JSON encoder (LUA_PLUGIN only).
 * ================================================================== */

#ifdef LUA_PLUGIN
#include <lauxlib.h>
#include <lua.h>
#include <lualib.h>

/* LuaJIT 2.x ships Lua 5.1 API surface by default. lua_rawlen / lua_absindex
 * are Lua 5.2+ additions. Provide equivalents so this file compiles on both
 * LuaJIT 2.1 (LUA_VERSION_NUM == 501) and Lua 5.4 (LUA_VERSION_NUM == 504). */
#if LUA_VERSION_NUM < 502
#define lua_rawlen(L, idx)   lua_objlen((L), (idx))
static inline int mango_lua_absindex(lua_State *L, int idx) {
    if (idx > 0 || idx <= LUA_REGISTRYINDEX) return idx;
    return lua_gettop(L) + idx + 1;
}
#define lua_absindex(L, idx) mango_lua_absindex((L), (idx))
#endif

#define ENC_MAX_DEPTH 32

typedef struct {
    char  *buf;
    size_t cap;
    size_t pos;
    int    depth;
} Encoder;

static int enc_raw(Encoder *e, const char *s, size_t n) {
    if (e->pos + n > e->cap) return -1;
    memcpy(e->buf + e->pos, s, n);
    e->pos += n;
    return 0;
}

static int enc_char(Encoder *e, char c) {
    if (e->pos + 1 > e->cap) return -1;
    e->buf[e->pos++] = c;
    return 0;
}

static int enc_string(Encoder *e, const char *s, size_t n) {
    if (enc_char(e, '"') < 0) return -1;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '"')  { if (enc_raw(e, "\\\"", 2) < 0) return -1; continue; }
        if (c == '\\') { if (enc_raw(e, "\\\\", 2) < 0) return -1; continue; }
        if (c == '\n') { if (enc_raw(e, "\\n", 2) < 0) return -1; continue; }
        if (c == '\r') { if (enc_raw(e, "\\r", 2) < 0) return -1; continue; }
        if (c == '\t') { if (enc_raw(e, "\\t", 2) < 0) return -1; continue; }
        if (c == '\b') { if (enc_raw(e, "\\b", 2) < 0) return -1; continue; }
        if (c == '\f') { if (enc_raw(e, "\\f", 2) < 0) return -1; continue; }
        if (c < 0x20) {
            char tmp[8];
            int k = snprintf(tmp, sizeof(tmp), "\\u%04x", c);
            if (k < 0 || enc_raw(e, tmp, (size_t)k) < 0) return -1;
            continue;
        }
        if (enc_char(e, (char)c) < 0) return -1;
    }
    return enc_char(e, '"');
}

static int enc_lua_value(Encoder *e, lua_State *L, int idx);

static int table_is_array(lua_State *L, int idx) {
    if (lua_type(L, idx) != LUA_TTABLE) return 0;
    lua_Integer n = (lua_Integer)lua_rawlen(L, idx);
    if (n == 0) return -1; /* ambiguous: empty; treat as object */

    /* Ensure keys 1..n exist and nothing else. */
    lua_Integer seen = 0;
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        if (lua_type(L, -2) != LUA_TNUMBER) {
            lua_pop(L, 2);
            return 0;
        }
        lua_Integer k = lua_tointeger(L, -2);
        if (k < 1 || k > n) { lua_pop(L, 2); return 0; }
        seen++;
        lua_pop(L, 1);
    }
    return seen == n ? 1 : 0;
}

static int enc_lua_array(Encoder *e, lua_State *L, int idx) {
    if (enc_char(e, '[') < 0) return -1;
    lua_Integer n = (lua_Integer)lua_rawlen(L, idx);
    for (lua_Integer i = 1; i <= n; i++) {
        if (i > 1 && enc_char(e, ',') < 0) return -1;
        lua_rawgeti(L, idx, i);
        int rc = enc_lua_value(e, L, lua_gettop(L));
        lua_pop(L, 1);
        if (rc < 0) return rc;
    }
    return enc_char(e, ']');
}

static int enc_lua_object(Encoder *e, lua_State *L, int idx) {
    if (enc_char(e, '{') < 0) return -1;
    int first = 1;
    lua_pushnil(L);
    while (lua_next(L, idx) != 0) {
        /* key at -2, value at -1 */
        if (lua_type(L, -2) != LUA_TSTRING) {
            /* Skip non-string keys — unsupported in JSON objects. */
            lua_pop(L, 1);
            continue;
        }
        if (!first && enc_char(e, ',') < 0) { lua_pop(L, 2); return -1; }
        first = 0;
        size_t klen;
        const char *key = lua_tolstring(L, -2, &klen);
        if (enc_string(e, key, klen) < 0) { lua_pop(L, 2); return -1; }
        if (enc_char(e, ':') < 0) { lua_pop(L, 2); return -1; }
        int rc = enc_lua_value(e, L, lua_gettop(L));
        if (rc < 0) { lua_pop(L, 2); return rc; }
        lua_pop(L, 1);
    }
    return enc_char(e, '}');
}

static int enc_lua_value(Encoder *e, lua_State *L, int idx) {
    int t = lua_type(L, idx);
    switch (t) {
        case LUA_TNIL:
            return enc_raw(e, "null", 4);
        case LUA_TBOOLEAN:
            return enc_raw(e, lua_toboolean(L, idx) ? "true" : "false",
                           lua_toboolean(L, idx) ? 4 : 5);
        case LUA_TNUMBER: {
            char tmp[64];
            int n;
#if LUA_VERSION_NUM >= 503
            if (lua_isinteger(L, idx))
                n = snprintf(tmp, sizeof(tmp), "%lld",
                             (long long)lua_tointeger(L, idx));
            else
#endif
                n = snprintf(tmp, sizeof(tmp), "%.17g", (double)lua_tonumber(L, idx));
            if (n < 0 || (size_t)n >= sizeof(tmp)) return -1;
            return enc_raw(e, tmp, (size_t)n);
        }
        case LUA_TSTRING: {
            size_t sn;
            const char *s = lua_tolstring(L, idx, &sn);
            return enc_string(e, s, sn);
        }
        case LUA_TTABLE: {
            if (e->depth >= ENC_MAX_DEPTH) return -2;
            e->depth++;
            int arr = table_is_array(L, idx);
            int rc = arr == 1 ? enc_lua_array(e, L, idx) : enc_lua_object(e, L, idx);
            e->depth--;
            return rc;
        }
        default:
            return -2; /* function, userdata, thread — unsupported */
    }
}

int json_mini_encode_lua_table(lua_State *L, int stack_idx, char *out, size_t cap) {
    if (!out || cap == 0) return -1;
    Encoder e = { .buf = out, .cap = cap, .pos = 0, .depth = 0 };
    int abs_idx = lua_absindex(L, stack_idx);
    int rc = enc_lua_value(&e, L, abs_idx);
    if (rc < 0) return rc;
    if (e.pos >= e.cap) return -1;
    e.buf[e.pos] = '\0';
    return (int)e.pos;
}
#endif /* LUA_PLUGIN */
