# Gates: L1-BW — split Client.bw into a per-edge struct

Scope: tasks.md T008-T024. Turn the scalar border width into four edges and
prove the change is invisible. No configuration, no rendering change yet.

- [ ] G1: struct client_bw exists, clockwise, signed
  CHECK: grep -A4 "struct client_bw" src/mango.c | head -6
  EXPECT: /int32_t/
  EVIDENCE: pending

- [ ] G2: Client.bw and overview_backup_bw both carry it
  CHECK: grep -cE "struct client_bw (bw|overview_backup_bw);" src/mango.c
  EXPECT: 2
  EVIDENCE: pending

- [ ] G3: the bw == 0 sentinel is replaced by an explicit flag
  CHECK: grep -c "has_overview_backup" src/mango.c src/overview/overview.h
  EXPECT: /^src\/mango.c:[1-9]/
  EVIDENCE: pending

- [ ] G4: bwoffset and delta are deleted, not widened
  CHECK: grep -c "bwoffset\|int32_t delta" src/animation/client.h
  EXPECT: 0
  EVIDENCE: pending

- [ ] G5: the tree builds clean; the compiler is the check that no scalar use
      of bw survives, because a struct cannot be used in arithmetic
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning: .*sign-compare"
  EXPECT: 0
  EVIDENCE: pending

- [ ] G6: nothing moved by a pixel. This is the gate the whole leaf exists for.
  CHECK: bash tools/gate-suite.sh /tmp/g-l1bw 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: pending

- [ ] G7: formatting is clean, so the diff is reviewable
  CHECK: ./format.sh >/dev/null 2>&1; git diff --stat -- src/ | tail -1
  EXPECT: /changed/
  EVIDENCE: pending

<!--
G5 and G6 are deliberately layered. G5 is the type system: once `bw` is a
struct, every arithmetic use of it is a compile error, so the 173 mechanical
sites cannot be half-converted. G6 catches the errors G5 cannot: an edge
converted to the wrong edge still compiles and still moves a pixel.

T017 (src/fetch/client.h:94) has correct polarity as written. It compensates
for fake_no_border's retained inset. Split it into four fields; do not "fix"
the sign.
-->
