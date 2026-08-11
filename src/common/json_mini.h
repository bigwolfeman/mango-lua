/*
 * json_mini.h — JSON reader/writer for mango-ui IPC.
 *
 * 4a: fixed-shape frame recognizer for hello/ping/ready/shutdown.
 * 4b: generic JsonValue tree parser + Lua-table encoder for arbitrary
 *     widget payloads (menu items, form fields, nested result objects).
 *
 * NOT a spec-complete JSON library. We accept the subset of JSON the daemon
 * produces and rely on serde_json on the other side to keep things clean.
 *
 * Limitations:
 *   - No UTF-16 surrogate pair handling in strings (daemon never emits them).
 *   - Numbers are parsed as double; integers > 2^53 lose precision.
 *   - Objects with duplicate keys: last-wins.
 *   - Max recursion depth for both parse and encode: 32.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int      has_id;
    uint64_t id;

    int      has_result;
    const char *result_start;
    size_t   result_len;

    int      has_error;
    int      error_code;
    const char *error_message_start;
    size_t   error_message_len;

    int      is_event;
    const char *event_name_start;
    size_t   event_name_len;
    const char *event_data_start;
    size_t   event_data_len;
} JsonFrame;

int json_mini_parse_frame(const char *line, JsonFrame *out);
int json_mini_streq(const char *p, size_t len, const char *s);
int json_mini_result_has_true_field(const char *res, size_t len, const char *field);

int json_mini_format_hello(char *buf, size_t cap, uint64_t id, uint32_t version);
int json_mini_format_ping(char *buf, size_t cap, uint64_t id);

/* ------------------------------------------------------------------------
 * Phase 4b — JsonValue tree. Allocated on the heap from a single arena
 * passed by the caller (simple free-list bump allocator) so we can free
 * the whole tree with one call.
 * ---------------------------------------------------------------------- */

typedef enum {
    JM_NULL,
    JM_BOOL,
    JM_NUMBER,
    JM_STRING,
    JM_ARRAY,
    JM_OBJECT,
} JsonType;

typedef struct JsonValue {
    JsonType type;
    union {
        int      b;         /* JM_BOOL */
        double   num;       /* JM_NUMBER */
        struct {
            char  *data;    /* UTF-8, NUL-terminated. Owned by the parser arena. */
            size_t len;
        } str;              /* JM_STRING */
        struct {
            struct JsonValue **items;
            size_t             count;
            size_t             cap;
        } arr;              /* JM_ARRAY */
        struct {
            char              **keys;    /* parallel array with values */
            struct JsonValue  **values;
            size_t              count;
            size_t              cap;
        } obj;              /* JM_OBJECT */
    };
} JsonValue;

/* Opaque arena that owns every string/value allocated during parsing. */
typedef struct JsonArena JsonArena;

JsonArena *json_arena_new(void);
void       json_arena_free(JsonArena *a);

/* Parse any JSON value from a NUL-terminated string. Returns NULL on parse
 * error; arena retains any partially-allocated memory which the caller
 * frees via json_arena_free. */
JsonValue *json_parse(JsonArena *arena, const char *src);

/* Parse from a pointer + length slice (not NUL-terminated). */
JsonValue *json_parse_slice(JsonArena *arena, const char *src, size_t len);

/* Lookup a field in an object value. Returns NULL if missing or type mismatch. */
const JsonValue *json_obj_get(const JsonValue *v, const char *key);

/* Convenience typed accessors: return 0 / NULL if the value is not that type. */
int         json_as_bool(const JsonValue *v, int fallback);
double      json_as_number(const JsonValue *v, double fallback);
const char *json_as_string(const JsonValue *v, size_t *out_len);

/* ------------------------------------------------------------------------
 * Lua-table → JSON encoder. Pulls a table off the given stack index and
 * writes JSON into `out` (up to `cap` bytes). Returns bytes written on
 * success (excluding trailing NUL), -1 on overflow, -2 on unsupported type.
 *
 * Supported Lua types: nil, boolean, number, string, table (array-like or
 * map-like; decided by whether all keys are 1..n integers).
 *
 * Cycle detection: tracks a visit set with max depth 32. Deeper / cyclic
 * tables fail with -2.
 *
 * String escaping: handles `"`, `\`, `\n`, `\r`, `\t`, and any control
 * char < 0x20 (emitted as \u00XX). Higher-plane UTF-8 passes through
 * verbatim (serde_json on the other side accepts that fine).
 *
 * This function lives in json_mini.c but is only compiled when LUA_PLUGIN
 * is defined, because it needs the Lua headers.
 * ---------------------------------------------------------------------- */

#ifdef LUA_PLUGIN
#include <lua.h>
int json_mini_encode_lua_table(lua_State *L, int stack_idx,
                               char *out, size_t cap);
#endif
