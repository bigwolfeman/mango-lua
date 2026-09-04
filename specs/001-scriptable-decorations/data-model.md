# Phase 1 Data Model: Scriptable Window Decorations

**Feature**: `001-scriptable-decorations` | **Date**: 2026-09-04
**Derived from**: [spec.md](./spec.md) entities, [research.md](./research.md) decisions.

This is a C compositor, so the data model is structs, a configuration schema, and
the lifetimes that connect them. Field types are given concretely because
signedness and width are load-bearing in several places.

---

## E-01 `struct client_bw` — per-edge border width

Replaces the scalar `uint32_t bw` on `Client` (`src/mango.c:394`).

```c
struct client_bw {
    int32_t top, right, bottom, left;   /* clockwise, matching fx_corner_radii */
};
```

**Why clockwise**: matches `struct fx_corner_radii { top_left, top_right,
bottom_right, bottom_left }` from scenefx, so a reader moves between the two without
re-orienting.

**Why signed**: the current field is `uint32_t` and it already produces two latent
wraparound bugs where it meets signed geometry (`mango.c:1982`,
`client/client.h:507`). Several comparisons such as `left > c->bw` silently promote
a signed operand to unsigned today. Signed fields remove that class.

**Invariant**: every component is in `[0, 200]`, enforced at every entry point. The
existing clamp lives in `override_config()` and is bypassed by the Lua path; see
D-06 and the bug table in research.

**Derived quantities used throughout**:

| Expression | Replaces |
|---|---|
| `bw.left + bw.right` | `2 * bw` on the width axis |
| `bw.top + bw.bottom` | `2 * bw` on the height axis |
| `(bw.left, bw.top)` | the surface offset `(bw, bw)` |

**Companion field**: `bool has_overview_backup` on `Client`, alongside
`overview_backup_bw` which also becomes a `struct client_bw`. This exists to
replace the `bw == 0` sentinel, which collides with five legitimate zero states
(D-04). It fits existing padding near `fake_no_border`.

---

## E-02 Border specification — resolved appearance for one client

Not a stored struct. A resolution performed each time the border is drawn, from
four ordered sources. Recording it as an entity because the precedence is the part
people get wrong.

**Resolution order**, lowest precedence first:

1. Global config: `borderpx`, `focusborderpx`, `urgentborderpx`
2. Per-tag: `no_render_border` (suppression only, not width)
3. Per-window rule: `isnoborder` (suppression only)
4. Script override, per client

**State selection**: the client's state picks which of the three width sets is
*drawn*. It never picks how much space is *reserved*.

```
reserved[edge] = max(borderpx[edge], focusborderpx[edge], urgentborderpx[edge])
drawn[edge]    = widths_for_current_state[edge]
```

`reserved` is what `struct client_bw` holds and what insets the surface.
`drawn` is what the border rect paints. The gap between them is transparent.

**This is the mechanism that satisfies FR-004**: because reservation is
state-independent, a focus change alters only `drawn`, so no window moves or
resizes. It is also the source of the spec's acknowledged limitation — an inactive
window with a thinner border leaves a transparent band rather than reclaiming space.

**Corner rounding rule** (FR-005): a corner is rounded only when its two adjoining
edges have equal `drawn` width. Otherwise its radius is zero and it renders as a
square mitre. Expressed against `fx_corner_radii`:

```
corners.top_left     = (drawn.top    == drawn.left)  ? radius : 0
corners.top_right    = (drawn.top    == drawn.right) ? radius : 0
corners.bottom_right = (drawn.bottom == drawn.right) ? radius : 0
corners.bottom_left  = (drawn.bottom == drawn.left)  ? radius : 0
```

Existing monitor-edge suppression in `set_client_corner_location()` still applies
on top, zeroing corners that meet a screen edge.

---

## E-03 `MangoCanvas` — a Cairo drawing surface on a scene node

Lives in `src/draw/canvas.c`. Contains no Lua and no compositor globals (D-12).

```c
struct mango_cairo_buffer {
    struct wlr_buffer  base;
    cairo_surface_t   *surface;      /* OWNED: referenced at init, destroyed in impl */
};

typedef struct {
    struct wlr_scene_buffer   *scene_buffer;
    struct mango_cairo_buffer *buffer;       /* one, reused across repaints */
    cairo_surface_t           *surface;
    int      surface_pixel_w, surface_pixel_h;
    int32_t  logical_width, logical_height;
    float    scale;                          /* the scale THIS content was drawn at */

    void   (*paint_fn)(cairo_t *, int w, int h, void *user);
    void    *user;

    uint64_t paint_epoch;                    /* bumped when a paint callback returns */
    uint32_t consecutive_failures;
} MangoCanvas;
```

**Three deliberate departures from `text-node.c`** (D-14):

- The buffer **owns** its surface. `text-node.c` drops the buffer then destroys the
  surface separately, leaving a window where a consumer holding a lock can read
  freed memory.
- **One buffer wrapper**, reused. `text-node.c` allocates a fresh wrapper every
  repaint, which is why partial damage is impossible there.
- **`scale` is an argument, never a remembered field to fall back on.**
  `text-node.c` re-renders from `node->last_scale`, which goes stale across a
  cross-monitor move.

**No `cached_*` shadow copies.** They work for text because C can compare the
inputs. A canvas's inputs are arbitrary script closure state, which C cannot hash.
Canvases are dirtied explicitly.

---

## E-04 `Decoration` — a canvas anchored to a client

```c
typedef enum { DECO_TOP, DECO_RIGHT, DECO_BOTTOM, DECO_LEFT, DECO_OVERLAY } DecoAnchor;
typedef enum { DECO_BELOW, DECO_ABOVE } DecoLayer;
typedef enum { STRETCH_NONE, STRETCH_X, STRETCH_Y, STRETCH_BOTH } DecoStretch;

typedef struct {
    Client      *client;         /* owner; decoration dies with it */
    MangoCanvas  canvas;

    DecoAnchor   anchor;
    DecoLayer    layer;
    int32_t      extent;         /* thickness along the anchored axis, logical px */
    int32_t      standoff;       /* gap between window edge and decoration */

    DecoStretch  stretch;
    int32_t      min_w, min_h;   /* below this, stretching is replaced by a repaint */
    float        last_paint_w, last_paint_h;   /* drift threshold reference */
    uint32_t     redraws_this_gesture;         /* capped at 5, FR-023 */

    int          paint_ref;      /* luaL_ref into the registry; LUA_NOREF when dead */
    uint32_t     generation;     /* ABA safety for the Lua-visible handle */
} Decoration;
```

**Ownership**: a decoration belongs to exactly one client and is destroyed in
`destroynotify` before the `Client` is freed. Scripts never hold a `Decoration *`;
they hold a generation-tagged integer handle (E-06).

**Placement**: `layer` selects one of two scene trees per client that straddle
`scene_surface`. `DECO_BELOW` follows the existing border suppression rules;
`DECO_ABOVE` has its own policy and is unconditionally hidden in fullscreen
(FR-016).

**Geometry** is computed per frame from `c->animation.current`, which is what makes
decorations follow motion with zero script cost. Every existing `client_draw_*`
already reads that field.

---

## E-05 `SettleAnimation` — the post-motion transition

Modelled directly on `struct mango_opacity_animation` (`src/mango.c:313`), which is
the only existing animation that owns its own clock and is driven every frame rather
than through the `need_output_flush` gate.

```c
typedef struct {
    bool     running;
    bool     waiting;            /* in the delay window, before the curve starts */
    uint32_t time_started;       /* ms, CLOCK_MONOTONIC via get_now_in_ms() */
    uint32_t delay;              /* ms, clamped to [0, 500] */
    uint32_t duration;           /* ms, defaults to animation_duration_move */
    int32_t  curve;              /* animation action index selecting a baked curve */

    struct wlr_box initial, target;
} SettleAnimation;
```

**Progress**:

```
elapsed = now - time_started
if (elapsed < delay)        -> waiting, no interpolation, DO NOT call the easing fn
else linear = (elapsed - delay) / duration
     eased  = find_animation_curve_at(linear, curve)
```

**The guard is the point.** `find_animation_curve_at` returns `baked_points[1].y`
for negative input, a small positive number rather than zero, so folding the delay
into the progress value produces a visible jump (D-08).

**Completion**: `linear >= 1.0` clears `running`, exactly as the opacity animation
does at `src/animation/client.h:1571`.

**State transitions**:

```
idle ──window motion settles──> waiting ──delay elapsed──> running ──progress>=1──> idle
  ^                                 │                          │
  └───── new motion starts ─────────┴──────────────────────────┘   (restart from current)
```

A new motion beginning mid-settle restarts from the current interpolated value, not
from `initial`, which is what the opacity animation does when it re-seeds
`initial_*` from `current_*`.

---

## E-06 Handles — the script-visible identity of a canvas or hook

Two tables, one scheme, both mirroring the existing 512-slot client handle
(`src/lua_plugin.h:54-114`).

```c
typedef struct { uint32_t generation; MangoCanvas *canvas; } LuaCanvasSlot;
typedef struct { int lua_ref; uint32_t generation; }         LuaHookSlot;

static LuaCanvasSlot lua_canvas_table[LUA_CANVAS_SLOTS];          /* 256 */
static LuaHookSlot   lua_hook_refs[HOOK_COUNT][LUA_HOOK_HANDLERS_MAX];  /* 9 x 16 */
```

**Never hand out a bare index.** Hook slots compact on removal to preserve
registration order, so an index alone would let a stale `mango.off()` unregister
an unrelated handler.

**Encoding, amended 2026-09-04 during implementation.** This section originally
specified `(slot << 32) | generation`, matching the client handle. That is
incompatible with the compaction sentence directly above it: once slots compact,
the slot index inside a live handle names a different handler, which is the
exact failure the paragraph exists to prevent. Both statements were in the
document and only one can hold.

Resolved in favour of compaction, because `contracts/lua-api.md` §1 makes
registration order part of the public contract ("handlers fire in registration
order") while the encoding is an internal detail. A canvas handle keeps
`(slot << 32) | generation`; canvases are addressed by slot and do not reorder.

A hook handle is `(generation << 8) | hook_id`, where `generation` is a per-event
counter that increments on every registration and is **never reused**. That is
strictly stronger than a per-slot generation: a counter that never repeats cannot
collide at all, so a stale `mango.off()` fails on a value that has no live
handler rather than on a value that happens to disagree.

The first implementation used a free list with per-slot generations and no
compaction, and its own probe caught the consequence: a handler registered after
a removal fired *early*, in the freed hole, violating registration order.

Both forms round-trip through `luaL_checkinteger` and are exact on LuaJIT's
doubles, well inside 2^53.

**Capacity rationale** (D-10): 16 handlers per hook matches `LUA_TIMER_MAX`, the
closest analogue — a per-plugin resource with an explicit cancel API. 512 is wrong
because that number exists for clients, which arrive from outside and cannot be
refused; hook handlers are registered by the config author.

**Performance note**: the existing `lua_handle_alloc`/`_free`/`_of` are O(n) scans
over 512 slots, acceptable because they are not hot. Canvases resolve per draw call,
so the canvas table needs a free-list head and a handle cached on the canvas struct
(D-16).

---

## E-07 Paint context — a borrowed, epoch-stamped `cairo_t`

```c
typedef struct {
    cairo_t  *cr;             /* borrowed; NOT owned by Lua */
    uint64_t  epoch;          /* must equal the canvas's current paint_epoch */
    uint64_t  canvas_handle;
    int32_t   save_depth;     /* balanced-restore guard */
} LuaPaintCtx;
```

**Two validity axes, because one is not enough** (D-16). The canvas handle's
generation answers "does this canvas still exist". The epoch answers "is this
`cairo_t` still alive". A script that stashes the context in an upvalue and draws
from a timer fails the epoch check and gets a clean Lua error instead of writing
into destroyed memory.

**`save_depth` exists because of a silent failure mode** (D-19): an unbalanced
`cairo_restore` latches `CAIRO_STATUS_INVALID_RESTORE`, after which the context
ignores every subsequent operation and cannot be reset. Without the counter, one
stray `restore` yields a blank decoration and no error anywhere.

---

## E-08 Configuration schema

| Key | Type | Default | Range | Notes |
|---|---|---|---|---|
| `borderpx` | 1, 2, or 4 values | `4` | each `[0,200]` | Existing key, extended. One value means all edges. |
| `borderpx_top` / `_right` / `_bottom` / `_left` | int | inherits `borderpx` | `[0,200]` | Individual override. Also the shape Nix produces from nested attributes. |
| `focusborderpx` | same as `borderpx` | inherits `borderpx` | `[0,200]` | Widths for the focused state. |
| `urgentborderpx` | same as `borderpx` | inherits `borderpx` | `[0,200]` | Widths for the urgent state. |
| `deco_settle_duration` | int ms | `animation_duration_move` | `[0,2000]` | |
| `deco_settle_delay` | int ms | `0` | `[0,500]` | Capped so a decoration reads as style, not lag. |
| `deco_settle_curve` | 4 doubles | `animation_curve_move` | — | Same bezier form as existing curves. |
| `deco_repaint_threshold` | percent | `25` | `[1,100]` | Size drift before a stretched decoration repaints. |
| `deco_paint_budget` | int | `32` | `[1,256]` | Script paint calls per frame before deferral. |

**Multi-value parsing**: split on `", \t"` so both comma and space forms work
(D-06). Arity 1, 2, or 4 following CSS ordering: one value is all edges, two are
vertical then horizontal, four are top, right, bottom, left. Any other arity is an
error that returns `false` from `parse_option`, matching how `animation_curve_*`
already reports a bad arity.

**Validation must be reachable from every writer.** Today only `override_config()`
clamps, and the Lua path does not call it. Every new key needs its clamp applied on
the Lua path too, or the multi-value surface multiplies the existing overflow by
four.

---

## Entity relationships

```
Monitor
  └── Client
        ├── struct client_bw bw               (E-01) reserved widths, per edge
        ├── struct client_bw overview_backup_bw + bool has_overview_backup
        ├── SettleAnimation settle            (E-05)
        ├── scene tree
        │     ├── deco_below   ──┐
        │     ├── scene_surface  │             (E-04) 0..N Decorations,
        │     └── deco_above   ──┘                    split across the two trees
        └── border rect + shadow + blur       existing, unchanged in count

Decoration (E-04)
  └── MangoCanvas (E-03)
        └── mango_cairo_buffer ── wlr_buffer ── wlr_scene_buffer

Lua script
  ├── canvas handle  ──> LuaCanvasSlot (E-06) ──> MangoCanvas
  ├── hook handle    ──> LuaHookSlot   (E-06) ──> registry ref
  └── paint context  ──> LuaPaintCtx   (E-07) ──> borrowed cairo_t, epoch-checked
```

---

## Lifecycle rules

**Decoration creation**: only from a script, at any time after the client is mapped.

**Decoration destruction**: three triggers, all of which must run before the
underlying object is freed.

1. Client destroyed — torn down in `destroynotify`, before `Client` is freed and
   alongside the existing `lua_handle_free(c)`.
2. Script detaches explicitly.
3. **Config reload — all decorations are destroyed** (FR-015). The new script
   re-creates whatever it wants.

**Reload is the delicate one.** `lua_load_init_script()` builds a fresh
`lua_State`, snapshots the C-side registration arrays, resets them, and on failure
restores the snapshot while the old state keeps running. Canvas and hook
registrations must join that snapshot dance, because a `luaL_ref` belongs to a
specific `lua_State` and unref-ing against the wrong one is exactly the bug the
comment at `src/lua_plugin.h:1613-1620` documents having already been fixed once.

For the C-side objects, destroying every canvas during before-reload teardown is
the only policy that leaves no orphan scene nodes unreachable from any script
reference.
