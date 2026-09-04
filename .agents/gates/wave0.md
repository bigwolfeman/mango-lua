# Gates: Wave 0 — environment and verification base

Scope: a build, a way to run it safely, and a way to prove a visual claim.

- [x] G1: build-deco configures and builds clean on unmodified main
  CHECK: ninja -C build-deco 2>&1 | tail -1
  EXPECT: /Linking target mango|no work to do/
  EVIDENCE: `[43/43] Linking target mango`, 43 targets, exit 0.

- [x] G2: T002 luajit pinned to >=2.1
  CHECK: grep -c "dependency('luajit', version : '>=2.1'" meson.build
  EXPECT: /^1\s*$/m
  EVIDENCE: meson.build:45 `luajit_dep = dependency('luajit', version : '>=2.1', required : false)`; configure reports `luajit found: YES 2.1.1783415239`.

- [x] G3: T003 src/CLAUDE.md names the four real translation units
  CHECK: grep -c "src/draw/text-node.c" src/CLAUDE.md; grep -c "wlr_ext_workspace_v1.c" src/CLAUDE.md
  EXPECT: /^1\n0$/
  EVIDENCE: table lists mango.c, common/util.c, common/json_mini.c, draw/text-node.c; the non-existent ext-protocol unit is gone.

- [x] G4: a build runs headless without touching the live session
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/base.conf --out /tmp/g4.png --clients 1 >/dev/null 2>&1 && file /tmp/g4.png
  EXPECT: PNG image data, 1280 x 720
  EVIDENCE: capture succeeded; private HOME and XDG_RUNTIME_DIR; WLR_BACKENDS=headless builds no DRM or libinput backend.

- [x] G5: captures are byte-reproducible, so "pixel-identical" is measurable
  EVIDENCE: three independent launches of the `gaps` scenario produced sha256 fbaf32dd07... three times; ImageChops difference reported 0 differing pixels for all three pairs.

- [x] G6: border geometry is measurable per edge, not eyeballed
  CHECK: bash tools/gate-run.sh --conf tools/gate-conf/gaps.conf --out /tmp/g6.png --clients 2 >/dev/null 2>&1 && ./tools/measure-border.py /tmp/g6.png --color ff00ff
  EXPECT: top=3 right=3 bottom=3 left=3
  EVIDENCE: `box=20,20+695x680 top=3 right=3 bottom=3 left=3 content=23,23 corners=round,round,round,round`.

- [x] G7: Xwayland border path is exercised, not skipped
  CHECK: grep "^x11   client gate-x11" tools/gate-baseline/manifest.txt
  EXPECT: xwl=1
  EVIDENCE: `x11   client gate-x11 xwl=1 focus=1 geom=20,20+695x680`, and the x11 scenario measures a 3px border on it.

- [x] G8: focus can be driven, so per-state gates are runnable
  EVIDENCE: `mmsg dispatch focusstack,1` returns `{"success":true}`; the focused window moved from box 20,20 to box 735,20 in the capture; baseline `gaps` and `gaps-focusnext` differ only in which client carries focus=1, geometry identical.

- [x] G9: Gate 0 baseline recorded and self-verifying
  CHECK: bash tools/gate-suite.sh /tmp/g9 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: fresh run of the unmodified tree reproduced all seven scenario sha256 values exactly.

- [x] G10: T082 settled by execution, not by hand-tracing
  CHECK: ./tools/probe/build-curve-probe.sh >/dev/null && ./tools/probe/curve-probe | tail -1
  EXPECT: negative t yields POSITIVE
  EVIDENCE: `find_animation_curve_at(-1.0, MOVE) = 0.011718170538`; also 0.0117 at t=0.0, so the function has no input yielding zero. D-08 confirmed.

- [x] G11: work is committed, not left in the working tree
  CHECK: git log --oneline -1
  EXPECT: /headless gate harness/
  EVIDENCE: ec37a83, 52 files, 8036 insertions.

ABANDON: none

<!-- Not covered by this wave, stated so it is not implied:
     fractional output scale (headless renders at 1.0 only);
     resolution other than 1280x720 (wlroots 0.20 ignores WLR_HEADLESS_OUTPUT_SIZE);
     real DRM, real input devices, multi-monitor. Those still need the guest. -->
