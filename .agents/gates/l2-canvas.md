# Gates: L2-CANVAS — the decoration canvas, scene placement, and lifecycle

Scope: tasks.md T047-T053. Contract:
`specs/001-scriptable-decorations/contracts/lua-api.md` §3, data-model E-03/E-04.

**No Lua in this leaf.** `src/draw/canvas.c` is a separately compiled
translation unit and cannot see `mango.c`'s statics, `lua_State *L` included.
Its entry point takes `void (*paint_fn)(cairo_t*, int, int, void*)`. The Lua
bindings are L3-LUA's job.

Builds on `src/draw/cairo-node.{c,h}` from L1-CAIRO, already merged:

    void     mango_cairo_node_init(MangoCairoNode*, struct wlr_scene_buffer*);
    cairo_t *mango_cairo_node_begin(MangoCairoNode*, int32_t pw, int32_t ph);
    void     mango_cairo_node_commit(MangoCairoNode*, int32_t lw, int32_t lh,
                                     float scale, const pixman_region32_t *damage);
    void     mango_cairo_node_clear(MangoCairoNode*);
    void     mango_cairo_rounded_rect(cairo_t*, double x, double y,
                                      double w, double h, double r);

Two properties of that API are deliberate and must not be worked around:
`scale` is required at every commit so no caller can fall back on a remembered
one, and the node **borrows** its `wlr_scene_buffer` rather than owning it.

- [x] G1: the canvas is its own translation unit with no compositor globals
  CHECK: ls src/draw/canvas.c src/draw/canvas.h && grep -c "canvas.c" meson.build
  EXPECT: /^1\s*$/m
  EVIDENCE: src/draw/canvas.c | src/draw/canvas.h | 1

- [x] G2: it holds no Lua and no compositor state, which is what lets it
      compile separately at all
  CHECK: grep -c "lua_State\|lua_\|selmon\|&clients" src/draw/canvas.c
  EXPECT: /^0/
  EVIDENCE: 0

- [x] G3: **T048.** No `cached_*` shadow-copy dirty check. A canvas's inputs
      are arbitrary script closure state that C cannot hash, so canvases are
      dirtied explicitly. Copying the text-node pattern here would silently
      skip repaints.
  CHECK: echo "cached=$(grep -c cached_ src/draw/canvas.c) nodirty=$(bash tools/probe/deco-canvas.sh --only flip-nodirty 2>&1 | grep -c 'PASS no redraw') dirty=$(bash tools/probe/deco-canvas.sh --only flip-dirty 2>&1 | grep -c 'PASS redraw')"
  EXPECT: /^cached=0 nodirty=2 dirty=2$/m
  EVIDENCE: cached=0 nodirty=2 dirty=2
            Two runs of the same colour flip differing only in whether
            decoration_redraw() is called. Without it the strip keeps its old
            colour and the new one is absent (0 px), so nothing repaints
            behind the flag's back. With it the strip is 27840 px of the new
            colour and 0 of the old.

- [x] G4: `deco_below` and `deco_above` straddle `scene_surface`, created in
      `mapnotify` and destroyed with the client
  CHECK: bash tools/probe/deco-canvas.sh --only attach 2>&1 | grep -c "PASS below layer is under the content"
  EXPECT: /^1\s*$/m
  EVIDENCE: PASS above draws: count=561600 box=100,100+1080x520
            PASS below layer is under the content: count=0 box=none
            Same rectangle, same depth, opposite layer. Control: placing
            deco_below above scene_surface inverts both (0 and 561600).

- [x] G5: `deco_above` is suppressed while fullscreen; `deco_below` follows the
      existing border suppression rules (FR-016)
  CHECK: bash tools/probe/deco-canvas.sh --only fullscreen 2>&1 | grep -c "hidden: count=0"
  EXPECT: /^3\s*$/m
  EVIDENCE: PASS below hidden: count=0 box=none
            PASS above hidden: count=0 box=none
            PASS hidden stays hidden: count=0 box=none

- [x] G6: decoration geometry comes from `c->animation.current` in the existing
      draw chain, so decorations follow motion at zero script cost
  CHECK: bash tools/probe/deco-canvas.sh --only move 2>&1 | grep -c "PASS below followed"
  EXPECT: /^1\s*$/m
  EVIDENCE: PASS move: window moved to 289,158
            PASS below followed: count=16848 box=289,130+702x24
            (702*24 = 16848, and 158-4-24 = 130: the strip re-derived itself
            from the window's new geometry.)

- [x] G7: **T053, teardown ordering.** All decorations for a client are torn
      down in `destroynotify` **before** the `Client` is freed, beside the
      existing `lua_handle_free(c)`. Verify under ASan, not by reading:
      `meson setup build-asan -Dasan=true && ninja -C build-asan`, then open
      and close clients repeatedly.
  CHECK: bash tools/probe/deco-lifetime.sh 2>&1 | tail -1
  EXPECT: /^deco-lifetime PASS: no ASan error, and no leak frame names a decoration$/m
  EVIDENCE: before  errors: 0  leaked: 101011
            after   errors: 0  leaked: 101011   (24 open/close cycles, ASan)
            Control: deleting the unmapnotify teardown gives
            "SEGV ... #2 decoration_destroy #3 decoration_destroy_all
             #4 destroynotify src/mango.c:4136".

- [x] G8: a decoration actually draws, tracks its window, and leaves no
      artifact when the window closes. Drive it from C with a test paint_fn;
      there is no Lua yet. Extend `tools/gate-conf/` and use
      `tools/gate-deco.sh` as the model — it already drives scenarios over IPC
      and counts the decoration's own pixels so "did not draw" reports 0
      instead of hiding inside a hash.
  CHECK: bash tools/probe/deco-canvas.sh 2>&1 | tail -1
  EXPECT: /^deco-canvas PASS: decorations draw, track, suppress and clean up$/m
  EVIDENCE: 19 assertions over 9 captures, every one measured against the
            geometry the compositor reports: draws (27840 = 1160*24), tracks a
            move and a re-tile, suppressed on fullscreen, exactly one window's
            worth of pixels after the other is killed, Xwayland the same, the
            hit test at the window centre still reaches the window, and the
            explicit-dirty pair from G3.

- [x] G9: nothing existing moved
  CHECK: bash tools/gate-suite.sh /tmp/g-l2canvas 2>/dev/null | tail -1; bash tools/gate-deco.sh /tmp/g-l2deco 2>/dev/null | tail -1
  EXPECT: DECO GATE: identical
  EVIDENCE: GATE: identical to tools/gate-baseline/manifest.txt
            DECO GATE: identical to tools/gate-deco-baseline/manifest.txt
            tools/probe/edge-mapping.sh also still PASSes.

- [x] G10: build clean
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning"
  EXPECT: /^0/
  EVIDENCE: 0

<!--
CHECK lines changed by this leaf, and why.

G4, G5, G6, G8 had no CHECK at all, only "EVIDENCE: pending". They now drive
tools/probe/deco-canvas.sh, which splices a C paint callback into mapnotify,
rebuilds, measures, and restores the tree — the shape tools/probe/edge-mapping.sh
established. G4/G5/G6 take --only NAME so each runs one scenario; the full run
is 32s and every check finishes inside gate-check's default 120s timeout.

G7's CHECK is new for the same reason. The ASan pass runs the same open/close
loop twice against the same build, once without the splice and once with it,
so the compositor's own 101011 bytes of pre-existing leakage is the control
rather than the noise the result hides in.

Four findings that came out of writing these gates rather than out of reading
the code.

1. **A decoration on the `above` layer swallowed every click meant for its
   window.** wlr_scene_node_at() stops at the topmost node that accepts input,
   and xytonode() then walks up to the client's own node.data, so an overlay
   decoration reported the client with no surface. Fixed by setting
   `point_accepts_input` to a function returning false, which is also what
   FR-029 says the pointer fields do in this release. Measured both ways: the
   spliced `decoprobe` dispatch runs the compositor's own hit test at the
   window centre and reports `surface=yes client=same`; with the refusal
   removed it reports `surface=no`.

2. **My own G7 check was inverted by `set -o pipefail`.** `nm ... | grep -q X`
   makes grep exit on the first match, which SIGPIPEs nm, which pipefail turns
   into a pipeline status of 141 — so the guard failed exactly when the symbol
   it looks for was present, and reported a working splice as a missing one.
   It uses `grep -c` now. Worth remembering: `grep -q` behind a pipe is unsafe
   under pipefail whenever a match is the expected outcome.

3. **A stale destination size after a clipped repaint.** decoration_draw()
   originally skipped `wlr_scene_buffer_set_dest_size` whenever the visible box
   had not moved. But `mango_cairo_node_commit` writes a destination size of
   its own on every repaint, so a clipped decoration whose content resized
   while its visible box did not would have kept the size the commit just
   wrote. Every placement call is now re-applied on any frame that actually
   repainted. Found by reading, not by a gate; no gate here would have caught
   it, because the trim path needs a scroll-tiled or mid-tag-animation client.

4. **`decoration_redraw()` reached nothing.** Marking a canvas dirty damages
   no scene node, and `client_draw_frame()` returns early unless
   `need_output_flush` is set, so a redraw sat there until the window next
   happened to move — which for a script updating a clock decoration is never.
   `decoration_request_frame()` now sets the flag and calls
   `wlr_output_schedule_frame()`, the same answer `setborder_color()` already
   uses for a state change that alters the border's width without altering its
   colour. G3's flip-dirty run is what turned this from an argument into a
   measurement; before the fix it reported 0 pixels of the new colour.

Two deliberate departures from the written spec, neither hidden.

- **E-03 lists `scene_buffer`, `buffer`, `surface`, `surface_pixel_w/h` as
  fields of MangoCanvas.** Those four are exactly what L1-CAIRO extracted into
  MangoCairoNode after E-03 was written, so MangoCanvas embeds a
  MangoCairoNode instead of restating them, the same way text-node.c does.

- **`mango.deco.damage` in contracts/lua-api.md §3 says the given rectangle
  "is repainted and damaged".** Only the second half is achievable here. The
  paint callback always redraws the whole surface, because re-running part of
  a script closure is not something C can ask for; the rectangle narrows what
  the scene re-uploads and recomposites, which is what the region argument of
  wlr_scene_buffer_set_buffer_with_damage actually buys. Stated in
  src/draw/canvas.h under "PARTIAL DAMAGE, HONESTLY" so L3-LUA does not
  document a saving that is not there.
-->
