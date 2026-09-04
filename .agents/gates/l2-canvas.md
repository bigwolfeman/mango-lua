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

- [ ] G1: the canvas is its own translation unit with no compositor globals
  CHECK: ls src/draw/canvas.c src/draw/canvas.h && grep -c "canvas.c" meson.build
  EXPECT: /^1\s*$/m
  EVIDENCE: pending

- [ ] G2: it holds no Lua and no compositor state, which is what lets it
      compile separately at all
  CHECK: grep -c "lua_State\|lua_\|selmon\|&clients" src/draw/canvas.c
  EXPECT: /^0/
  EVIDENCE: pending

- [ ] G3: **T048.** No `cached_*` shadow-copy dirty check. A canvas's inputs
      are arbitrary script closure state that C cannot hash, so canvases are
      dirtied explicitly. Copying the text-node pattern here would silently
      skip repaints.
  CHECK: grep -c "cached_" src/draw/canvas.c
  EXPECT: /^0/
  EVIDENCE: pending

- [ ] G4: `deco_below` and `deco_above` straddle `scene_surface`, created in
      `mapnotify` and destroyed with the client
  EVIDENCE: pending

- [ ] G5: `deco_above` is suppressed while fullscreen; `deco_below` follows the
      existing border suppression rules (FR-016)
  EVIDENCE: pending

- [ ] G6: decoration geometry comes from `c->animation.current` in the existing
      draw chain, so decorations follow motion at zero script cost
  EVIDENCE: pending

- [ ] G7: **T053, teardown ordering.** All decorations for a client are torn
      down in `destroynotify` **before** the `Client` is freed, beside the
      existing `lua_handle_free(c)`. Verify under ASan, not by reading:
      `meson setup build-asan -Dasan=true && ninja -C build-asan`, then open
      and close clients repeatedly.
  EVIDENCE: pending

- [ ] G8: a decoration actually draws, tracks its window, and leaves no
      artifact when the window closes. Drive it from C with a test paint_fn;
      there is no Lua yet. Extend `tools/gate-conf/` and use
      `tools/gate-deco.sh` as the model — it already drives scenarios over IPC
      and counts the decoration's own pixels so "did not draw" reports 0
      instead of hiding inside a hash.
  EVIDENCE: pending

- [ ] G9: nothing existing moved
  CHECK: bash tools/gate-suite.sh /tmp/g-l2canvas 2>/dev/null | tail -1; bash tools/gate-deco.sh /tmp/g-l2deco 2>/dev/null | tail -1
  EXPECT: DECO GATE: identical
  EVIDENCE: pending

- [ ] G10: build clean
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning"
  EXPECT: /^0/
  EVIDENCE: pending
