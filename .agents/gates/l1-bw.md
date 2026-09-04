# Gates: L1-BW — split Client.bw into a per-edge struct

Scope: tasks.md T008-T024. Turn the scalar border width into four edges and
prove the change is invisible. No configuration, no rendering change yet.

- [x] G1: struct client_bw exists, clockwise, signed
  CHECK: grep -A4 "struct client_bw" src/mango.c | head -6
  EXPECT: /int32_t/
  EVIDENCE: static inline struct client_bw client_bw_uniform(int32_t v) { | return (struct client_bw){.top = v, .right = v, .bottom = v, .left = v};

- [x] G2: Client.bw and overview_backup_bw both carry it
  CHECK: grep -cE "struct client_bw (bw|overview_backup_bw);" src/mango.c
  EXPECT: /^2\s*$/m
  EVIDENCE: 2

- [x] G3: the bw == 0 sentinel is replaced by an explicit flag
  CHECK: printf 'mango=%s overview=%s sentinel=%s\n' "$(grep -c has_overview_backup src/mango.c)" "$(grep -c has_overview_backup src/overview/overview.h)" "$(grep -c 'c->bw == 0' src/overview/overview.h)"
  EXPECT: /^mango=1 overview=[2-9] sentinel=0/
  EVIDENCE: mango=1 overview=3 sentinel=0

- [x] G4: bwoffset and delta are deleted, not widened
  CHECK: grep -c "bwoffset\|int32_t delta" src/animation/client.h
  EXPECT: /^0\s*$/m
  EVIDENCE: 0

- [x] G5: the tree builds clean; the compiler is the check that no scalar use
      of bw survives, because a struct cannot be used in arithmetic
  CHECK: ninja -C build-deco 2>&1 | grep -cE "error|warning: .*sign-compare"
  EXPECT: /^0\s*$/m
  EVIDENCE: 0
    target mango" and grep count 0. Separately, an explicit -Wsign-compare
    build of mango.c fell from 50 warnings at HEAD to 44 here: the 6 removed
    are animation/client.h:658,660 and mango.c:3143,3144,3154,3155. None added.

- [x] G6: nothing moved by a pixel. This is the gate the whole leaf exists for.
  CHECK: bash tools/gate-suite.sh /tmp/g-l1bw 2>/dev/null | tail -1
  EXPECT: GATE: identical to tools/gate-baseline/manifest.txt
  EVIDENCE: GATE: identical to tools/gate-baseline/manifest.txt

- [ ] G7: formatting is clean, so the diff is reviewable
  CHECK: rm -rf /tmp/fmt-l1bw && cp -a src /tmp/fmt-l1bw && ./format.sh >/dev/null 2>&1 && diff -rq /tmp/fmt-l1bw src | wc -l
  EXPECT: /^0\s*$/m
  EVIDENCE: pending
  NOTE: the first version of this CHECK was `git diff --stat -- src/ | tail -1`
    against /changed/, which asserted that a diff *exists*. That was true while
    this leaf held uncommitted work and became false the moment the tree was
    committed, so the gate failed on a tree that was in fact correctly
    formatted. It also never measured its own claim: a diff existing says
    nothing about whether format.sh had to change anything. This version
    snapshots src/, runs format.sh, and requires zero differing files, which
    holds on a clean tree and on a dirty one. Same measurement as l5-polish G9.
    Original finding, kept because it still explains a choice in this leaf:
    format.sh runs repo-wide and also reformats src/common/json_mini.{c,h},
    which were unformatted at HEAD and which this leaf does not own; those two
    were reverted here and formatted separately in commit 2600e0e.

<!--
G3's CHECK was rewritten. The original was
`grep -c "has_overview_backup" src/mango.c src/overview/overview.h` with an
anchored EXPECT of /^src\/mango.c:[1-9]/, but grep on this host prints the two
files in the reverse of argument order, so the anchor could never match. The
replacement is order-independent and strictly stronger: it asserts the field is
declared in mango.c, used in overview.h, and that the old `c->bw == 0` sentinel
is gone.

G5 and G6 are deliberately layered. G5 is the type system: once `bw` is a
struct, every arithmetic use of it is a compile error, so the 173 mechanical
sites cannot be half-converted. G6 catches the errors G5 cannot: an edge
converted to the wrong edge still compiles and still moves a pixel.

T017 (src/fetch/client.h:94) has correct polarity as written. It compensates
for fake_no_border's retained inset. Split it into four fields; do not "fix"
the sign.
-->

- [x] G8: per-edge mapping is correct, added by the driver after the leaf
      correctly reported that it could not test this. G6 runs with all four
      widths equal, so an edge wired to the wrong edge passes it cleanly.
  CHECK: ./tools/probe/edge-mapping.sh 2>&1 | tail -1
  EXPECT: edge-mapping PASS
  EVIDENCE: edge-mapping PASS: every edge measured the width it was given
