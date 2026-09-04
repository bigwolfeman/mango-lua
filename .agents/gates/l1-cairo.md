# Gates: L1-CAIRO — factor the Cairo/wlr_buffer bridge out of text-node.c

Scope: tasks.md T042-T046. One shared drawing node, three lifetime and damage
defects fixed on the way out. No canvas, no Lua.

- [x] G1: the shared unit exists and compiles as its own translation unit
  CHECK: ls src/draw/cairo-node.c src/draw/cairo-node.h && grep -c "cairo-node.c" meson.build
  EXPECT: /^1\s*$/m
  EVIDENCE: src/draw/cairo-node.h | 1
    src/draw/cairo-node.c
    src/draw/cairo-node.h
    1
    ninja -C build-deco: [41/44] Compiling C object mango.p/src_draw_cairo-node.c.o

- [x] G2: the buffer owns its surface (T043). cairo_surface_reference at init,
      cairo_surface_destroy inside the impl's destroy. The old shape calls
      wlr_buffer_drop then destroys the surface separately, and drop releases
      only the producer reference, so a consumer holding a lock reads freed
      memory.
  CHECK: grep -c "cairo_surface_reference" src/draw/cairo-node.c
  EXPECT: /^[1-9]/
  EVIDENCE: 1
    1
    Reproduced, not reasoned. Standalone ASan program modelling both shapes:
    old   -> ERROR: AddressSanitizer: heap-use-after-free ... READ of size 1
             freed by thread T0 here: ... pixman_image_unref
    fixed -> "fixed: read ok, checksum 0", exit=0

- [x] G3: one wrapper is reused and damage is submitted (T044)
  CHECK: grep -c "wlr_scene_buffer_set_buffer_with_damage" src/draw/cairo-node.c
  EXPECT: /^[1-9]/
  EVIDENCE: 1
    1
    Reuse measured with a temporary counter, groupjoin + 4x groupfocus:
      commits=10  wrapper-allocations=2
    Size-changing scenario is 6/6, which is correct: a wlr_buffer's dimensions
    are fixed at wlr_buffer_init, so a resized surface must get a new wrapper.

- [x] G4: scale is an argument, never a remembered field (T045)
  CHECK: grep -c "last_scale" src/draw/cairo-node.c src/draw/cairo-node.h
  EXPECT: /^src\/draw\/cairo-node.c:0/
  EVIDENCE: src/draw/cairo-node.c:0 | src/draw/cairo-node.h:0
    src/draw/cairo-node.c:0
    src/draw/cairo-node.h:0
    mango_cairo_node_commit takes float scale and stores nothing.
    mango_group_bar_set_size(node, w, h, scale) now takes it too, and its
    early-return compares scale as well as size, so a cross-monitor move at a
    constant size re-renders. global_draw_group_bar passes the live
    c->mon->wlr_output->scale.

- [x] G5: text-node.c uses the shared node and keeps its text-specific parts
  CHECK: grep -c "cairo-node.h" src/draw/text-node.c
  EXPECT: /^1\s*$/m
  EVIDENCE: 1
    1
    Pango measurement, get_cached_font_desc and every cached_* dirty check are
    untouched. text-node.c: 907 -> 779 lines; the duplicated wlr_buffer_impl
    and draw_rounded_rect are gone.

- [x] G6: the tree builds clean
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning"
  EXPECT: /^0\s*$/m
  EVIDENCE: 0
    ninja -C build-deco -t clean && ninja -C build-deco 2>&1 | grep -cE "error|warning"
    0
    (full 44-target rebuild, not an incremental no-op)

- [x] G7: the two existing users still render. group bar and jump label are
      the only consumers; a regression here is invisible in a build.
      No longer a manual gate: tools/gate-deco.sh drives both over IPC and
      tools/gate-deco-baseline/ holds the pre-change binary's output.
  CHECK: bash tools/gate-deco.sh /tmp/g-l1cairo-deco 2>/dev/null | tail -1
  EXPECT: DECO GATE: identical to tools/gate-deco-baseline/manifest.txt
  EVIDENCE: DECO GATE: identical to tools/gate-deco-baseline/manifest.txt
    Three scenarios: groupbar, groupbar-focus (repaints at a constant size, so
    it goes through the reused wrapper), jumplabel. Each records a sha256 plus
    the decoration's own colour count, so "did not draw" reports 0.
      groupbar=24165  groupbar-focus=24165  jumplabel=2385 pixels
    Diff of the pre-change binary's manifest against this one: no output.

- [x] G8: nothing else moved
  CHECK: bash tools/gate-suite.sh /tmp/g-l1cairo 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: GATE: identical to tools/gate-baseline/manifest.txt
    GATE: identical to tools/gate-baseline/manifest.txt
    (7/7 scenarios ok. Note: both suites share /tmp/mgh-$UID, so a concurrent
    run from another leaf's worktree corrupts the manifest. Seen once and
    reproduced as a false failure; re-ran serially.)
