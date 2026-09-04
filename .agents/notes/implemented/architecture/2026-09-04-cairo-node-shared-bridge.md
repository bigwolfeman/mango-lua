# Agent Note: One Cairo-to-wlr_buffer bridge, with its three lifetime defects fixed

Status: implemented

## Problem

`src/draw/text-node.c` carried the same 60-line Cairo-to-`wlr_buffer` bridge
twice, once for `MangoJumpLabel` and once for `MangoGroupBar`: the
`wlr_buffer_impl`, the rounded-rectangle path, the size-change reallocation,
the clear-to-transparent, and the commit sequence. The Lua canvas
(`specs/001-scriptable-decorations`, US2) needs a third copy.

Three defects lived in both copies (research D-14):

1. **Ownership window.** The code called `wlr_buffer_drop()` and then
   `cairo_surface_destroy()` separately. `wlr_buffer_drop` releases only the
   producer reference; a consumer holding a `wlr_buffer_lock` keeps the wrapper
   alive, and its `begin_data_ptr_access` then hands out a pointer into freed
   Cairo memory.
2. **Whole-buffer damage.** Every repaint `calloc`'d a fresh wrapper, so
   wlroots damaged the whole node and any damage region would be ignored.
3. **Stale scale.** `mango_group_bar_set_size` re-rendered from
   `node->last_scale`, which goes stale across a move to a monitor with a
   different scale.

A canvas repainting near frame rate hits all three far harder than a title bar
does.

## Decision

`src/draw/cairo-node.{c,h}` is a separately compiled translation unit holding
the bridge. It reads no compositor globals and knows nothing about Lua, which
is forced rather than merely intended: a separately compiled `.c` cannot see
`mango.c`'s statics, `lua_State *L` included.

The node does **not** own its `wlr_scene_buffer`. The caller creates,
positions, enables and destroys the scene node and hands the node a borrowed
pointer. That keeps `MangoGroupBar::scene_buffer` and
`MangoJumpLabel::scene_buffer` exactly where five call sites in `mango.c`,
`action/client.h`, `animation/client.h` and `layout/overview.h` already read
them, and it draws the ownership line where it belongs: this unit paints, the
caller places.

The API is four calls plus a shared path builder:

| Call | Role |
|---|---|
| `mango_cairo_node_init` | bind to a scene buffer |
| `mango_cairo_node_begin` | size the surface, return a cleared `cairo_t` |
| `mango_cairo_node_commit` | flush, publish with damage, set dest size |
| `mango_cairo_node_clear` | detach and release |
| `mango_cairo_rounded_rect` | the shared corner path |

Each defect is answered by a structural property, not a comment:

1. `struct mango_cairo_buffer` takes `cairo_surface_reference()` at
   `wlr_buffer_init` and calls `cairo_surface_destroy()` inside the impl's
   `destroy`. The surface now outlives the drop for exactly as long as a
   consumer holds a lock.
2. One wrapper exists per surface and is reused until the surface is resized,
   published through `wlr_scene_buffer_set_buffer_with_damage`. Reuse is the
   prerequisite for partial damage: wlroots drops its cached texture on every
   set, so the new pixels still upload.
3. `scale` is a required argument of `commit` and is stored nowhere.
   `mango_group_bar_set_size` gained a required `scale` argument, and its
   early-return now compares the scale as well as the size, so a cross-monitor
   move at a constant size re-renders instead of reusing the old rasterisation.
   `global_draw_group_bar` passes `c->mon->wlr_output->scale`, the live value.

Both text nodes keep everything text-specific unchanged: Pango measurement, the
font-description cache, and the `cached_*` shadow-copy dirty checks.

## Consequences

`text-node.c` drops from 907 to 779 lines and the duplicated bridge is gone.
The canvas leaf gets a bridge with the defects already fixed rather than a
third copy to fix later.

Rendering is unchanged. `tools/gate-suite.sh` is byte-identical to
`tools/gate-baseline/manifest.txt`, and the three new decoration scenarios in
`tools/gate-deco.sh` are byte-identical between the pre-change and post-change
binaries.

The ownership fix is reproduced, not merely reasoned: a standalone ASan program
modelling the old shape reports `heap-use-after-free`, `READ of size 1`, freed
by `pixman_image_unref`, and the same program with the buffer holding a
reference exits clean. The compositor itself never tripped ASan under either
shape, because the headless renderer uploads the texture and unlocks inside the
same frame; the window is narrow until something repaints at frame rate.

Wrapper reuse is measured, not assumed. A temporary counter over a group-focus
scenario recorded 10 commits against 2 wrapper allocations. Under a
size-changing scenario it is 6 against 6, which is correct: a `wlr_buffer`'s
dimensions are fixed at `wlr_buffer_init`, so a resized surface must get a new
wrapper. The reuse path pays off when content changes at a constant size, which
is the canvas's normal case and the group bar's focus-change case.

Two limits remain. `mango_group_bar_set_focus`, `mango_group_bar_set_colors`
and `mango_group_bar_apply_config` still re-render from `node->last_scale`,
because their callers in `mango.c` and `action/client.h` have no scale to give
and those files belong to other leaves in this wave. After this change
`last_scale` is refreshed on every scale change through `set_size`, so it can
no longer be stale after a cross-monitor move, but the remembered field is
still there. And the headless backend renders at scale 1.0, so every
scale-related claim here is reasoned from the code rather than observed.

## Alternatives considered

**Let `MangoCairoNode` own its `wlr_scene_buffer`.** Rejected. It reads better
in isolation, but `MangoGroupBar::scene_buffer` and
`MangoJumpLabel::scene_buffer` are read from four files this leaf does not own,
so owning the scene buffer would have meant either editing all of them or
keeping a duplicate alias field that drifts. Borrowing keeps one owner and one
name.

**Keep the surface owned by the node and detach from the scene before every
drop.** Rejected. It fixes the same window by a different route, but it makes
every teardown an extra whole-node damage, and it does not help a consumer that
took the data pointer before the detach. Reference counting fixes the window at
its source.

**Convert the dest size from the surface size and `scale` inside `commit`,
so `scale` carries real work.** Rejected. The group bar deliberately
rasterises a surface wider than its logical box, to hold the border overhang,
so `pixel / scale` is not its logical size. Deriving it would have changed
rendered output, which SC-003 forbids. `scale` stays an explicit, validated,
unstored argument; its job is to make a remembered scale impossible.

**Give `text-node.c` a real damage region instead of NULL.** Rejected as
false precision. Both text nodes clear and redraw the entire surface on every
repaint, so the whole buffer *is* the damage. NULL is the honest answer and is
exactly what `wlr_scene_buffer_set_buffer` did before.

**Fix the three defects in place and leave the duplication.** Rejected. It
would have meant fixing each one twice and then a third time in the canvas.
