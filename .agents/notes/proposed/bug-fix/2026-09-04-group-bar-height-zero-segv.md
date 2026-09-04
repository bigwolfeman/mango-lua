# Agent Note: group_bar_height=0 segfaults the compositor on first window map

Status: proposed

## Problem

Setting `group_bar_height=0` in `config.conf` crashes the compositor with
SIGSEGV as soon as the first window maps. The session dies before any client
can connect.

The value is not out of range. `src/config/parse_config.h:4003` clamps it
deliberately:

```c
config.group_bar_height = CLAMP_INT(config.group_bar_height, 0, 500);
```

Zero is inside that range, so the parser accepts it in silence — `mango -c
FILE -p` reports no error — and endorses a value that cannot survive a window
map. Setting a decoration's height to zero to turn it off is an obvious thing
for a user to try.

`client_add_group_bar` returns early without allocating when the height is 0,
leaving `c->group_bar == NULL`. `src/layout/arrange.h:1135`, inside
`pre_calculate_before_arrange`, then dereferences it unguarded:

```c
if (c->group_bar->scene_buffer->node.enabled) {
    client_check_tab_node_visible(c);
}
```

The two branches immediately above it in the same loop do check their pointer
before use; this one does not.

## Reproduced

Independently, on the unmodified tree at commit `c1638b8`, with a config that
is `tools/gate-conf/gaps.conf` plus one line:

```
$ printf 'group_bar_height=0\n' >> gbh0.conf
$ mango -c gbh0.conf -p 2>&1 | grep -ci 'error\|unknown'
0                                   # parser accepts it silently

$ mango -c gbh0.conf            # headless, private HOME and XDG_RUNTIME_DIR
$ foot -e sleep 30              # first client
RESULT: compositor DIED, exit=139     # 139 = SIGSEGV
```

Reproduced identically on the feature branch with the cairo-node refactor
merged, so it is pre-existing and neither introduced nor masked by that work.

Found by the L1-CAIRO leaf while running its own ASan scenarios, and confirmed
by the driver before filing.

## Proposal

Guard the dereference, matching the two branches above it:

```c
if (c->group_bar && c->group_bar->scene_buffer->node.enabled) {
```

Then decide separately what `group_bar_height=0` should *mean*. Two readings
are defensible and the code currently implements neither: it can mean "no group
bar", in which case the guard is the whole fix and every other
`c->group_bar` dereference needs the same audit; or it can mean "invalid", in
which case the clamp floor should be 1 and the parser should say so.

Preferring the first reading, because a user writing 0 is asking for the
decoration to go away, and because a crash is never the right answer to an
in-range value.

## Alternatives considered

**Raise the clamp floor to 1 and leave the dereference unguarded.** Rejected as
the only fix. It closes this path but leaves the invariant "`c->group_bar` is
never NULL after map" undocumented and unenforced, so the next early return in
`client_add_group_bar` reintroduces the same crash somewhere else. A guard costs
one `&&`.

**Allocate a zero-height group bar rather than returning early.** Rejected.
It spends a scene buffer and a Cairo surface per window to represent something
that draws nothing, and every consumer would still need to handle a zero
dimension.

**Fix it inside `001-scriptable-decorations`.** Rejected per the scope decision
in `.agents/PLAN.md`. It is unrelated to border widths, and the six other
deferred defects are held back for the same reason. It is filed at higher
urgency than those, though: this one is a crash, and the others are visual.

## Acceptance criteria

- `group_bar_height=0` with one mapped client leaves the compositor running.
  A scenario for this is cheap: it is `tools/gate-conf/gaps.conf` plus one
  line, and the assertion is that the process is still alive after a client
  maps.
- `tools/gate-deco.sh` still reports `DECO GATE: identical`, so a non-zero
  group bar is unaffected.
- `tools/gate-suite.sh` still reports `GATE: identical`, since none of its
  scenarios enable group bars.
- Every other `c->group_bar` dereference reached from a map or arrange path is
  audited in the same change.

## Risks

The guard is small and local. The real risk is stopping at the guard: if
`c->group_bar` can be NULL here, the same audit is owed everywhere else it is
dereferenced, and `arrange.h`, `action/client.h`, `animation/client.h` and
`layout/overview.h` all read `group_bar->scene_buffer` directly. Fixing one
site and declaring the crash closed would leave the others live.
