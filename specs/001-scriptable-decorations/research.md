# Phase 0 Research: Scriptable Window Decorations

**Feature**: `001-scriptable-decorations` | **Date**: 2026-09-04
**Method**: Six rounds of structured design interview with the operator, then six
read-only research agents against the `main` worktree and against pinned upstream
sources for scenefx 0.5 and AwesomeWM.

Every decision below carries the evidence that produced it. Nothing here was
verified by running the compositor; see **Unverified** at the end.

---

## D-01: The border needs no new scene nodes

**Decision**: Asymmetric per-edge borders are produced by making the existing
single border rect's surface offset and clipped region per-edge. No node is added,
split, or reparented.

**Rationale**: The compositor draws its border as one `wlr_scene_rect` spanning the
whole window box, with the inner area punched out by a clipped region, and lays the
surface on top at an offset. Five lines carry the whole visual change
(`src/animation/client.h:648-651`, `:674`).

scenefx 0.5 was verified from sources byte-identical to the installed headers.
`struct clipped_region` carries a full `wlr_box`, uploaded as independent absolute
`clip_position` and `clip_size` uniforms, and the CPU side performs a plain
`pixman_region32_subtract` of that box. No stage of the pipeline assumes the inner
box is centred in the outer one.

**Alternatives considered**:
- *Eight nodes, four edges plus four corner tiles* (the niri focus-ring model).
  Rejected for the border: it buys nothing once the single rect is proven to handle
  asymmetric insets, and it multiplies per-frame region intersections by eight. It
  remains the right structure if per-corner **art** is ever wanted, which is a
  different feature.
- *One full-window Cairo canvas per client.* Rejected on memory: 14.06 MiB of
  system memory plus an equal GPU texture per window at 2560x1440, to draw a 3-pixel
  ring that is currently one GPU rect.

**Qualification**: Inner corner rounding cannot be truly concentric under
asymmetric insets, because each corner gets one scalar radius drawing a circular
arc. This is the source-level confirmation of D-02.

---

## D-02: Rounded corners require matching adjacent widths

**Decision**: A corner renders rounded only where its two adjoining edges have equal
thickness. Where they differ, the corner renders as a square mitre.

**Rationale**: See the qualification in D-01. A band of varying width around an arc
is not expressible with one outer and one inner radius. Forcing a constant band
produces a visible step where the arc meets the thinner edge, which reads as a
rendering bug. A square mitre where two different thicknesses meet is what a
physical picture frame does and reads as deliberate.

**Alternatives considered**:
- *Corner takes the thicker edge.* Rejected: produces the step artifact above.
- *Cairo corner tile whenever widths differ.* Deferred, not rejected. It is the
  correct long-term answer and it is what the canvas half of this feature makes
  possible. It is out of scope for the first release because it would make Cairo
  load-bearing for borders and undo D-11.

---

## D-03: The two "hardest" `bw` sites dissolve

**Decision**: Delete `bwoffset` and `delete `delta` in `client_draw_shadow` rather
than widening either to four values.

**Rationale**: This overturns the plan's own risk assessment, and it is the single
largest reduction in scope found during research.

`bwoffset` (`src/animation/client.h:304`) looks like a border width. It is a
boolean. Expanding the arithmetic shows `client_box` is always
`c->animation.current` shrunk by `bwoffset` per side, so `bwoffset` only selects
which rectangle the shadow hugs: the surface rect or the full geometry rect. That
is one bit. Its `bw != 0` truthiness test is dead code, because the zero case
produces the same result on both arms, which means the "any nonzero or all nonzero"
question never has to be answered.

`delta = config.shadows_size + bw - bwoffset` (`:309`) feeds `width + 2*delta`. But
`width` came from `client_actual_size()`, which already stripped both borders. The
`bw` terms cancel:

```
width + 2*delta = (cur.width - 2*bw) + 2*shadows_size + 2*bw - 2*bwoffset
                = client_box.width + 2*shadows_size
```

The shadow box is a **uniform** growth of the client box and stays uniform after the
split. All asymmetry lives in `client_box`, which is already a full `wlr_box`.

The hide test at `:711` is the same illusion. Its `+ bw` exists only to cancel a
`- bw` introduced by the preceding branch. That is why no position in the
expression names an edge: the edge was hidden inside an algebraic cancellation.

**Alternatives considered**: widening each to a four-vector, which was the plan
before the algebra was checked. It would have produced a shadow geometry that
cannot be expressed as a `wlr_box` growth, and a redesign of a function this
feature has no business touching.

---

## D-04: Resolutions for the nine judgment-call `bw` sites

**Decision**: 182 sites total, 173 mechanical. The nine that need a decision resolve
as follows.

| Site | Resolution | Confidence |
|---|---|---|
| `animation/client.h:304` `bwoffset` (×2) | Delete. Build `client_box` from `check_hit_no_border(c)` directly. | 9/10 |
| `animation/client.h:309` `delta` | Delete. `bw` cancels; shadow stays a uniform growth. | 9/10 |
| `animation/client.h:648/658/660` `inner_surface_*` | `:648` is the pair, `:658` guard and `:659` body are both left-only. Fold guard and body into `inner_surface_width -= GEZERO(left - bw.left)`. | 9/10 |
| `animation/client.h:711` hide test (×2) | Carry a `width_bias`/`height_bias` out of the branch that created it; default `MANGO_MAX` so a uniform config is bit-exact. | 8/10 |
| `overview/overview.h:284` `bw == 0` sentinel | Add `bool has_overview_backup`; move the repair into `overview_restore()` and delete the late re-derivation. | 8/10 |
| `fetch/client.h:94` `cbw` polarity | **Not inverted.** Mechanical split. | 8/10 |

**Rationale for the folded guard**: `:658` reads `c->bw` while `:659` reads the local
`bw`. A mechanical pass that treats them as separate sites can easily assign them
different edges. Folding them into one expression removes the opportunity.

**Rationale for `MANGO_MAX` as the hide-test default**: it makes the no-branch-fired
path reproduce today's behaviour bit-exactly, which is what makes the whole 182-site
change diff-testable. `bw.left + bw.right` would double the bias and hide windows a
full border early.

**Rationale for the overview flag**: the value test is unfixable, not merely ugly.
`bw == 0` collides with five legitimate zero states. And under four values, an
intentionally asymmetric client such as `{top: 24, right: 0, bottom: 0, left: 0}`
would have its borders silently reset to the global default on every overview exit.

**Correction recorded**: an earlier research pass flagged `fetch/client.h:94` as an
inverted polarity bug. It is correct. When `hit_no_border` is true and smartgaps is
off, the border is retained in geometry but painted as nothing, so content is inset
by `bw` and the geometry box must overhang by `bw` to put content flush against the
monitor edge. Two agents disagreed here; the reasoning that traces intent through
`fake_no_border` is the stronger one.

---

## D-05: Borders do not participate in tiling

**Decision**: The four-value split touches no layout code.

**Rationale**: Verified with exact per-file counts. All seven files in `src/layout/`
contain **zero** `bw` references, as do `src/action/`, `src/ipc/ipc.h`,
`src/ui_client.h`, and `src/draw/text-node.*`. The tiler computes a box from monitor
geometry and gaps and hands it to `resize()`; the border is inset entirely inside
that box. `src/overview/overview.h` is the sole exception at 9 sites.

**Consequence**: this corrects the framing used during the design interview. Making
borders push neighbouring windows apart would be a separate and much larger change.
Per-edge widths change how much of an already-assigned box the application gets, not
where the box is.

---

## D-06: Config accepts commas, spaces, and per-edge keys

**Decision**: Split border width values on `", \t"` so both `borderpx=3,6,9,12` and
`borderpx=3 6 9 12` parse. Also accept `borderpx_top` and its three siblings.

**Rationale**: This revises the design interview's "CSS shorthand" answer on evidence
that was not available then.

Every existing multi-value key in this config uses **commas** — fourteen of them.
There are zero space-delimited parses anywhere. The only general splitter,
`parse_double_array`, is comma-hardwired.

The `setoption` dispatch joins trailing keybind fields with commas, so
`bind=SUPER,x,setoption,borderpx,3,6,9,12` works for free while a space form is not
expressible on that path at all.

And on the Nix side, `toMango` sets `listsAsDuplicateKeys = true`, so a Nix list
emits repeated lines and the last wins — a Nix list is actively the wrong shape.
Meanwhile `flattenAttrs` joins nested attributes with an underscore, so
`borderpx = { top = 3; }` becomes `borderpx_top = 3` with zero Nix code.

Accepting all three surfaces costs one delimiter string and four extra `strcmp`
arms, and it means the keybind path and the Nix path both work untouched.

**Alternatives considered**:
- *Space only.* Rejected: unreachable from keybinds, first of its kind in the file.
- *Comma only.* Rejected: gives up the Nix nested-attribute shape.
- *Four keys only.* Rejected: verbose in the file, and four `arrange()` sweeps
  unless batched.

**Correction to the spec**: the Nix module declares **no** config keys at all;
`settings` is a free-form recursive type. New keys flow through with no module
change. Only the documentation and the example config need updating.

---

## D-07: The settle animation hooks into `client_draw_frame`

**Decision**: A new per-client settle animation, modelled on the existing opacity
animation, driven from `client_draw_frame()` as a sibling of
`client_apply_focus_opacity()`.

**Rationale**: The obvious hook is wrong. `client_apply_clip()`, which drives every
`client_draw_*`, is gated behind `c->need_output_flush`, and that flag is cleared
the instant motion ends (`src/animation/client.h:1167`, `:1618`). A settle animation
runs precisely when that gate is closed, so it would never tick.

`client_apply_focus_opacity()` is the only thing called on every frame for every
client, in both branches of `client_draw_frame`. The existing opacity animation is
the right template on four counts: it owns its own clock independent of
`c->animation`, it is not gated by `need_output_flush`, it returns `true` while
running which propagates to `need_more_frames` and keeps the frame pump alive by
itself, and it already demonstrates the arbitration a settle animation needs by
explicitly yielding to the geometry animation.

**Ordering constraint**: `client_draw_border` mutates `c->bw` in place and sets
`c->fake_no_border`; `client_draw_shadow`, `client_draw_shield` and
`client_draw_blur` all read `c->bw`. A settle animation that changes border width
must land **before** `client_draw_border` or it is one frame stale in shadow and
blur geometry.

---

## D-08: The delay must gate before the easing call

**Decision**: Implement the settle delay by skipping the tick while the elapsed time
is below the delay, never by feeding negative progress into the easing function.

**Rationale**: `find_animation_curve_at()` binary-searches a baked 256-point table.
For `t >= 1.0` it correctly returns 1.0, which is why nothing clamps it. For
negative `t` the comparison `baked_points[middle].x <= t` is always false, `up`
collapses to 1, and the function returns `baked_points[1].y` — a small positive
number, not zero. A delay folded into `t` would produce a visible jump at the start
of every delayed transition.

**Alternatives considered**: a `wl_event_source` timer per pending settle, matching
the `LuaTimer` precedent. It lets the frame pump idle during the delay, but the
callback must schedule its own frame and must be removed on `destroynotify` or it
fires against a freed `Client*`. Correct for long delays; the in-tick offset is the
lower-risk fit for the sub-500ms delays this feature caps at.

---

## D-09: Three paths never reach the settle event

**Decision**: The settle trigger must handle all three, or be documented as
motion-animation-only.

**Rationale**: The completion block at `src/animation/client.h:1145` fires only when
animations are enabled and the client is not being dragged. Motion ends with no
notification when `config.animations` is false (the `else` branch at `:1612-1619`
snaps geometry and clears the flag), while dragging as `grabc` (`resize()` has a
third path at `:1395-1415` that clears `running` directly and returns), and in
`set_arrange_hidden` (`src/animation/tag.h:131`, `:142`).

A settle feature that hooks only the completion block silently does nothing while
you drag a window, which is exactly when it would be noticed.

---

## D-10: `mango.on` becomes additive with generation-tagged handles

**Decision**: `LuaHookSlot lua_hook_refs[HOOK_COUNT][16]`, fixed 2-D array with a
`LUA_NOREF` sentinel and a generation counter per slot. `mango.on` returns an opaque
handle; `mango.off(handle)` removes.

**Rationale**: Every registration table in this codebase is a fixed array with a
sentinel — 512 client handles, 64 keybinds, 16 timers, 32 pending IPC requests. No
`malloc`-backed registration list exists in the Lua layer.

Capacity 16 matches `LUA_TIMER_MAX`, the closest analogue (a per-plugin resource
with an explicit cancel API), and gives roughly 8x headroom over the worst observed
real case. 512 is wrong here: that number exists because clients arrive from the
outside world and cannot be refused. Hook handlers are registered by the config
author, who can be told no.

The reload snapshot at `src/lua_plugin.h:1618-1626` is a stack `memcpy` of whole
fixed arrays, alongside `LuaKeybind saved_keybinds[64]` and `LuaTimer
saved_timers[16]`. A fixed 2-D array preserves that idiom at 1152 bytes. A linked
list would force walk-and-rebuild on both the failure and success paths, roughly
tripling the most fragile function in the file.

The generation counter mirrors the existing ABA-safe client handle and is what makes
`mango.off` safe against a stale handle held across a reload. **A bare slot index
must not be handed out**: a stale `off()` would unregister an unrelated new handler.

**Iteration must be registration order**, which means compacting on removal, which
in turn is exactly why the handle carries a generation and `off()` searches by it.

**This change repairs two existing bugs.** Shipped assets have two live collisions
today: `assets/util/rules.lua:56` and `assets/plugins/session.lua:609` both register
`on_rule`, and `assets/util/spawn_target.lua:119` and `session.lua:610` both register
`on_client_map`. Whichever loads last silently unregisters the other, and load order
is raw readdir order.

**Migration cost**: three shipped sites use `mango.on(event, function() end)` as an
unregister idiom and must be converted in the same change. The operator's own
`~/.config/mango/lua/init.lua` has four such sites and additionally registers
`on_restore_rule` twice, at lines 584 and 691.

---

## D-11: Multi-handler `on_rule` merges field by field

**Decision**: Run every handler, merge returned tables field by field with later
handlers overriding, shallow replacement for `geom` and `float_geom`, applied once
after the loop.

**Rationale**: `on_rule` is the only hook whose return value the compositor consumes.
It reads twelve optional fields and applies them directly to the `Client`, then does
one `setmon()` and one `arrange()`, with a comment at `src/lua_plugin.h:1495-1499`
explicitly reasoning about that being a single arrange.

Merging is the only option where two independent plugins both work — one setting
`tags` and one setting `noblur` must not silently cancel each other. Shallow
replacement for the geometry sub-tables is the honest choice; deep-merging x/y/w/h
across handlers produces boxes no handler asked for.

**Alternatives considered**:
- *Last non-nil wins.* Rejected: registration order is readdir order, so the winner
  is effectively arbitrary and the loss is silent.
- *First non-nil wins, short-circuit.* Rejected: makes `{}` versus `nil` a
  load-bearing distinction users will get wrong, and blinds later handlers.
- *Apply each handler's table immediately.* **The trap.** Smallest diff, and it
  quietly multiplies `setmon()` and `arrange()` by the handler count. Also hands
  later handlers a client table built before earlier mutations.

**New hazard to handle**: today a broken handler breaks only itself, because it is
the only handler. With a list, each handler needs its own `lua_pcall` and the loop
must continue past a failure, or one bad plugin silently blinds every other plugin
to that event.

**Reentrancy**: keep `lua_in_hook` set around the whole loop, not per handler.
Per-handler would let handler one trigger a nested fire that runs handler two out of
order.

---

## D-12: The canvas splits across a translation-unit boundary

**Decision**: `src/draw/canvas.c` holds Cairo, `wlr_buffer` and scene plumbing with
no Lua and no compositor globals, taking a
`void (*paint_fn)(cairo_t *, int w, int h, void *user)`. `src/lua_canvas.h` is
`#include`d into `mango.c` after `lua_plugin.h` and holds the bindings and the thunk
that installs `paint_fn`.

**Rationale**: A separately compiled `.c` cannot see the `static` globals in
`mango.c`, including `lua_State *L`. `text-node.c` never needed them; a canvas does.
The boundary is therefore forced, and it is a good one: the drawing code becomes
independently reasonable and cannot reach compositor state by accident.

**Build note**: `src/draw/text-node.c` is already separately compiled
(`meson.build:152`), so this fits the build as it stands. Both `CLAUDE.md` and
`src/CLAUDE.md:5-8` describe a stale set of compiled files and should be corrected
in this change. `cairo` reaches the build transitively through `pangocairo`; adding
an explicit dependency is hygiene rather than a fix.

---

## D-13: Factor the Cairo-buffer bridge out of `text-node.c`

**Decision**: Extract roughly 60 lines into a shared `mango_cairo_node` used by the
existing two text nodes and by the canvas.

**Rationale**: The duplication cost is already visible. `MangoJumpLabel` and
`MangoGroupBar` are about 90% the same struct, and their two update functions are
about 200 lines each with roughly 40 lines of real difference. A third copy for the
canvas triples the number of places the three defects below must be fixed.

The genuinely reusable pieces are the `wlr_buffer_impl`, `draw_rounded_rect`, the
size-change detect and realloc, the clear-to-transparent, and the commit sequence —
the last of which is byte-for-byte identical in both existing copies.

**What must not be copied**: the `cached_*` shadow-copy dirty check. It looks
generic and is not. A canvas's inputs are arbitrary Lua closure state, which C
cannot hash. Canvases need an explicit `damage`/`redraw` signal instead.

---

## D-14: Three defects in the existing bridge, one of them a use-after-free window

**Decision**: Fix all three while factoring, since the factoring touches the same
lines.

1. **Whole-buffer damage.** `set_buffer_with_damage` appears nowhere under `src/`.
   Worse than an omission: every repaint `calloc`s a *fresh* wrapper and hands a new
   `struct wlr_buffer *` to `wlr_scene_buffer_set_buffer`, so wlroots damages the
   whole node and a damage region would be ignored anyway. Reusing one wrapper is the
   prerequisite for partial damage.

2. **Stale output scale.** `mango_group_bar_set_size` re-renders using
   `node->last_scale`, falling back to `1.0f`. After a cross-monitor move to a
   different scale, a size change re-rasterises at the previous monitor's scale.
   For the canvas, scale must be a **required argument** of the commit helper, never
   a remembered field.

3. **Ownership window.** `text_buffer_destroy` frees only the wrapper; the
   `cairo_surface_t` is destroyed separately, and the code calls `wlr_buffer_drop()`
   then immediately `cairo_surface_destroy()`. `wlr_buffer_drop` releases only the
   producer reference. A consumer holding a lock keeps the `wlr_buffer` alive, and
   its `begin_data_ptr_access` would hand out a pointer into freed Cairo memory. The
   buffer should own the surface: reference at init, destroy inside the impl. A
   canvas repainting near frame rate hits this window far more often than a title bar.

---

## D-15: Lua binding portability

**Decision**: Userdata carrying a generation-tagged handle, one metatable built
complete at registration time, all coordinates as `luaL_checknumber`.

**Rationale, verified by grepping the installed headers rather than from memory**:
LuaJIT 2.1 ships the 5.2 auxiliary API this design needs — `luaL_newmetatable`,
`luaL_checkudata`, `luaL_setfuncs`, `luaL_testudata`, `luaL_setmetatable`,
`luaL_newlib` are all present. The metatable idiom needs no shim.

`lua_rawlen` and `lua_absindex` are missing from LuaJIT and are **already shimmed**
in this repo at `src/common/json_mini.c:558-568`; that is the pattern to copy.

Uservalues must not be used: 5.4 has `lua_setiuservalue` and LuaJIT has 5.1-style
`lua_setfenv`. Store `luaL_ref` integers in the C struct, as every other
registration in this codebase already does.

Taking all coordinates as doubles sidesteps the 5.3+ integer subtype entirely, and
costs nothing because Cairo's whole API is `double`.

**Build risk found**: `meson.build:45` is `dependency('luajit', required: false)`
with **no version floor**. LuaJIT 2.0 lacks `luaL_setmetatable` and
`luaL_testudata`. Add `version: '>=2.1'`.

---

## D-16: Two validity axes, not one

**Decision**: A generation-tagged handle for canvas liveness, plus a separate
`paint_epoch` stamped on the context userdata.

**Rationale**: The existing 512-slot generation scheme answers "does this canvas
still exist". It does not answer "is this `cairo_t` still alive". A script that
stashes `cr` in an upvalue and calls `cr:line_to()` from a timer would write into a
context C has already destroyed. Stamping the context and bumping the canvas's epoch
when the callback returns turns that into a clean Lua error instead of heap
corruption.

**Performance caveat on reuse**: `lua_handle_alloc`, `lua_handle_free` and
`lua_handle_of` are O(n) linear scans over 512 slots. The comment at
`src/lua_plugin.h:106-107` notes this is acceptable because they are not in hot
paths, which is true for clients. It stops being true for canvases resolved per draw
call. Add a free-list head and cache the handle on the canvas struct.

---

## D-17: A separate paint guard, with asymmetric refusal

**Decision**: A `lua_in_paint` flag distinct from `lua_in_hook`. A paint that
triggers another paint is dropped. Compositor APIs that mutate scene or layout state
**refuse with a Lua error** while painting; pure queries stay allowed.

**Rationale**: `lua_in_hook` is a drop, not a queue — a hook fired while another runs
never runs at all. Sharing it with paint is wrong in both directions. A paint
dropped because a hook happened to be running leaves stale pixels with no error and
no retry, which is the failure mode where the surface looks fine and is lying. A
hook dropped because a repaint happened to be running silently loses
`on_focus_change`.

Refusal rather than silent drop matters because of a specific hazard:
`src/mango.c:5620` iterates clients with `wl_list_for_each`, **not** the `_safe`
variant. A Lua-triggered client destroy from inside paint is a use-after-free of the
iterator.

---

## D-18: On paint error, leave the previous pixels

**Decision**: When the paint `pcall` fails, do not call
`wlr_scene_buffer_set_buffer*`. The partial garbage stays in the offscreen surface
and is never committed; the scene keeps the last good buffer.

**Rationale**: Clearing to transparent makes a typo in a hot-reloaded script look
like the decoration was deliberately removed — the same class of lie as an empty
state that reads "no data" when the call actually failed. Not committing is also
cheaper than the alternative of painting into a scratch surface and swapping.

**Two additions the existing hook helpers do not need**: rate-limit the stderr
message, because a paint erroring at 60 Hz floods the journal; and after N
consecutive failures, disable that canvas's callback and log once rather than
burning a `pcall` per frame forever.

**Also worth changing**: every existing `lua_pcall` in this codebase passes `0` as
the message handler, so errors carry no traceback. For paint, where the author is
iterating on geometry, installing `debug.traceback` is worth the setup.

---

## D-19: Guard `save`/`restore` depth

**Decision**: Count `cairo_save` depth in the C wrapper, reject an unbalanced
`restore` with a Lua error, unwind leftover saves after the callback returns, and
check `cairo_status(cr)` once per paint.

**Rationale**: An over-`restore` puts the context into
`CAIRO_STATUS_INVALID_RESTORE`, after which the context **silently ignores every
subsequent operation and cannot be reset**. Without this guard, one stray `restore`
in a script produces a blank decoration with no error anywhere — a self-inflicted
version of exactly the failure this project's standing rules exist to prevent.

---

## D-20: Do not expose `cairo_create`

**Decision**: The paint callback receives a borrowed, non-owning context userdata,
invalidated when the callback returns. `cairo_create` and `cairo_surface_t` are not
exposed.

**Rationale**: Exposing `cairo_create` requires exposing surfaces, which lets a
script allocate image surfaces of arbitrary size inside the compositor process.
Where a genuine need exists — building a pattern from an image, for instance — a
narrow C-side entry point such as `pattern_from_png(path)` does the surface work in
C and hands back only a pattern.

**Pattern objects do need their own userdata**, because
`cairo_pattern_create_rgba`, `_linear` and `_radial` return refcount-1 objects the
caller must destroy. `cairo_set_source` and `cairo_mask` take their own reference,
so a Lua-held pattern stays valid after use. `cairo_extend_t` should be bound as a
string mapped in C, not as a raw integer into an enum slot.

---

## D-21: Vendoring and licensing

**Decision**: Vendor `lib/gears/shape.lua` and `lib/gears/matrix.lua` to
`assets/vendor/awesome/`; reimplement `gears/color.lua`'s parsing rather than
vendoring it.

**Rationale**: `shape.lua` calls **14** distinct Cairo context methods, not the six
the original design assumed, and `curve_to` is never called at all. Its entire
`gears` coupling is two lines using `gears.math.sign` (a nine-line function, inline
it) and one line using `gears.matrix` inside `module.transform`. `matrix.lua`
requires lgi at load time but touches Cairo in exactly one function body.

`color.lua` is a different story: every function named `create_*_pattern` is a thin
wrapper whose payload is a C constructor, and named colours route through Pango. The
genuinely reusable part is roughly 60 to 80 lines of string parsing.

All three files parse clean under LuaJIT, 5.1 and 5.4; the authors already wrote the
`unpack` and `math.pow` compatibility shims.

**Licensing**: AwesomeWM is GPL-2.0-or-later, which combines into this project's
GPL-3.0. The files carry **no license headers**, only `@author` and `@copyright`
LDoc tags roughly 40 lines in. The obligation is to preserve those tags, add a dated
modification notice, and add `LICENSE.awesome` at the repository root matching the
existing `LICENSE.dwl` convention.

**Note**: `module.radial_progress` paints directly with ten `cr:stroke()` calls,
breaking the "all shapes only append to the path" model the API design assumed.

---

## Bugs found, deliberately out of scope

These are pre-existing and are **not** fixed by this feature. Each would perturb the
pixel diff that makes the 182-site border change verifiable, so each wants its own
change with that diff in hand.

| Bug | Location | Effect |
|---|---|---|
| Shadow offset bias | `box_shadow.frag:73` vs `animation/client.h:318-323`, `layer.h:204-208` | Every shadow sits `shadows_size` px down and right of its window; 10 px by default. Also present in the layer path, which has no borders, so it is upstream. |
| Validation hole | `config/parse_config.h:4444` | `return parse_correct \|\| keybindings_conflict` makes `mango -p` report success when parsing failed but a keybind conflict also exists. **This is the gate the Nix build-time validation depends on.** |
| Clamp bypass | `lua_plugin.h:958` | `mango.set_config("borderpx", n)` bypasses both the 0-200 clamp and `reapply_property()`. Unclamped, and existing windows never pick up the change. |
| Dead store | `animation/client.h:505-520` | The whole `if (client_is_ignore_output_clip(c))` body in `client_draw_blur` is unconditionally overwritten on the next four lines. A copy-paste of `client_draw_shield` that lost its `else`. Blur is mis-sized in the common case. |
| Snap arithmetic | `mango.c:1981` | `apply_window_snap` reads the global `config.borderpx` rather than `c->bw`, and its condition is inverted. Floating snap is off by a border width. |
| Clip over-extension | `animation/client.h:662-666` | A visible border stripe is eaten when a window slides off screen by less than a border width. |
| Broken doc example | `README.md:170` | `mango.set_config("border_width", "2")` names a key in neither whitelist and passes a string where an integer is required. |
| Stale build docs | `CLAUDE.md`, `src/CLAUDE.md:5-8` | Both claim `ext-protocol/wlr_ext_workspace_v1.c` compiles (it does not exist) and both omit `src/draw/text-node.c` (which does compile). |

---

## Unverified

Nothing in this document was confirmed by building or running the compositor.
Specifically:

- Every geometric derivation in D-01 through D-04 is algebra checked against quoted
  code and worked numeric examples, not against pixels.
- The scenefx 0.5 conclusion rests on source reading. The clone was confirmed
  byte-identical to the installed headers, but no frame was rendered.
- The negative-`t` easing behaviour in D-08 was traced by hand through the binary
  search, not executed. The delay design hangs on it, so it is the single most
  valuable thing to confirm first in the guest.
- The three `text-node.c` defects in D-14 were read from the code; none was
  reproduced at runtime.
- Whether `on_restore_rule` in `session.lua` checks its `restore_hook_active` guard
  on entry was not confirmed; only the flag assignments were read.
- Fractional output scale cannot be exercised: all three of the operator's displays
  run at scale 1.0. Any scale-related requirement is reasoned, not tested.
