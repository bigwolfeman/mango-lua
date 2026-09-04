# Gates: L1-CAIRO — factor the Cairo/wlr_buffer bridge out of text-node.c

Scope: tasks.md T042-T046. One shared drawing node, three lifetime and damage
defects fixed on the way out. No canvas, no Lua.

- [ ] G1: the shared unit exists and compiles as its own translation unit
  CHECK: ls src/draw/cairo-node.c src/draw/cairo-node.h && grep -c "cairo-node.c" meson.build
  EXPECT: /^1\s*$/m
  EVIDENCE: pending

- [ ] G2: the buffer owns its surface (T043). cairo_surface_reference at init,
      cairo_surface_destroy inside the impl's destroy. The old shape calls
      wlr_buffer_drop then destroys the surface separately, and drop releases
      only the producer reference, so a consumer holding a lock reads freed
      memory.
  CHECK: grep -c "cairo_surface_reference" src/draw/cairo-node.c
  EXPECT: /^[1-9]/
  EVIDENCE: pending

- [ ] G3: one wrapper is reused and damage is submitted (T044)
  CHECK: grep -c "wlr_scene_buffer_set_buffer_with_damage" src/draw/cairo-node.c
  EXPECT: /^[1-9]/
  EVIDENCE: pending

- [ ] G4: scale is an argument, never a remembered field (T045)
  CHECK: grep -c "last_scale" src/draw/cairo-node.c src/draw/cairo-node.h
  EXPECT: /^src\/draw\/cairo-node.c:0/
  EVIDENCE: pending

- [ ] G5: text-node.c uses the shared node and keeps its text-specific parts
  CHECK: grep -c "cairo-node.h" src/draw/text-node.c
  EXPECT: /^1\s*$/m
  EVIDENCE: pending

- [ ] G6: the tree builds clean
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning"
  EXPECT: /^0\s*$/m
  EVIDENCE: pending

- [ ] G7: the two existing users still render. group bar and jump label are
      the only consumers; a regression here is invisible in a build.
  EVIDENCE: pending

- [ ] G8: nothing else moved
  CHECK: bash tools/gate-suite.sh /tmp/g-l1cairo 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: pending
