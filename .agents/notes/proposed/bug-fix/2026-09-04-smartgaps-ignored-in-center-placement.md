# Agent Note: setclient_coordinate_center ignores config.smartgaps when clamping offset placement

Status: proposed

## Problem

`setclient_coordinate_center` computes an offset-placement clamp using
whether the border is *conceptually* hidden, without checking whether
`config.smartgaps` has actually collapsed that border's reserved geometry
space to zero. The result is a boundary clamp that can be off by up to one
border width whenever `smartgaps` is enabled.

`src/fetch/client.h:94` (confirmed exact, matching `tasks.md`'s function
citation with no line drift found):

```c
uint32_t cbw = c && check_hit_no_border(c) ? c->bw : 0;
```

`check_hit_no_border` (same file, `:1-24`) answers "is the border not being
rendered", from `render_border`, per-tag `no_render_border`, and
`config.no_border_when_single`. It has, and needs, no `config.smartgaps`
term of its own — `smartgaps` is not a border-visibility switch by itself.

But `smartgaps` changes what a "border not rendered" answer *means* for
reserved geometry. `client_draw_border` (`src/animation/client.h:630-638`)
is the canonical site for this distinction:

```c
if (hit_no_border && config.smartgaps) {
	c->bw = 0;
	c->fake_no_border = true;
} else if (hit_no_border && !config.smartgaps) {
	wlr_scene_rect_set_size(c->border, 0, 0);
	wlr_scene_node_set_position(&c->scene_surface->node, c->bw, c->bw);
	c->fake_no_border = true;
	return;
}
```

When `hit_no_border` and `smartgaps` are **both** true, `c->bw` itself
becomes `0` — no space is reserved for the border at all. When
`hit_no_border` is true but `smartgaps` is **off**, `c->bw` is left alone —
the border is invisible but its geometry space is still reserved
(`fake_no_border`). These are two different amounts of reserved space, and
every other border-aware read in the file (this same function, and
`apply_window_snap` once its own inverted-condition defect is fixed) needs
to know which one applies.

`setclient_coordinate_center`'s `cbw` computation reads `check_hit_no_border(c)`
alone and uses `c->bw` whenever it's true, regardless of `config.smartgaps`.
It is used to clamp offset-placed windows (the `offsetx`/`offsety` percentage
placement path, `:99-116`) to the monitor bounds:

```c
if (tempbox.x < m->m.x) {
	tempbox.x = m->m.x - cbw;
}
if (tempbox.x + tempbox.width > m->m.x + m->m.width) {
	tempbox.x = m->m.x + m->m.width - tempbox.width + cbw;
}
```

Because `cbw` doesn't distinguish the two `smartgaps` cases, a client placed
through this path while `hit_no_border` is true and `smartgaps` is on gets
clamped as though `c->bw` border space is still reserved, when
`client_draw_border` will actually collapse it to zero on the very next
frame. The clamp target and the drawn geometry disagree by up to one border
width along whichever axis has a nonzero offset.

## Proposal

Match the same two-way split `client_draw_border` already uses:

```c
uint32_t cbw = (c && check_hit_no_border(c) && !config.smartgaps) ? c->bw : 0;
```

This reduces to today's behaviour whenever `config.smartgaps` is off (the
common case exercised by every current gate scenario, all of which set
`smartgaps=0`), which is why the bug has no signature in the existing
baseline.

## Alternatives considered

**Fix in this feature's diff.** Rejected per `PLAN.md`'s scope decision. This
line is not one of the 182 catalogued `bw` sites in `research.md` D-04/D-05
— `research.md` explicitly names `fetch/client.h:94`'s `cbw` polarity as
"not inverted" and settles it as a correct mechanical split for the
*border-width* question, which is a separate question from the `smartgaps`
omission found here. Conflating the two in one diff would make the 182-site
mechanical change harder to review against its own stated scope.

**Add the `config.smartgaps` check inside `check_hit_no_border` itself**
instead of at each call site. Considered, and rejected.

`check_hit_no_border` has five call sites, and they split two ways. Two pair
it with `config.smartgaps` immediately and explicitly —
`src/animation/client.h:621` (`client_draw_border`, whose 630/633 branches
are the canonical statement of the distinction) and `:1382`. Three do not:
`src/animation/client.h:296`, `src/dispatch/bind_define.h:2244`, and the
`cbw` line this note is about.

That split is the argument against folding `smartgaps` in. The function
answers "is the border hidden", which is genuinely a different question from
"how much geometry space does a hidden border still reserve". Three callers
want only the first question answered. Changing the function changes the
answer for all five at once, fixing one site by silently altering two that
are correct today.

Whether `:296` and `bind_define.h:2244` *should* consult `smartgaps` is a
separate question this note does not settle. `:296` is inside the shadow
path, which `tasks.md` T011 deletes outright, so it may resolve itself.

## Acceptance criteria

Not exercised by the current suite: all three `tools/gate-conf/*.conf`
files set `smartgaps=0`, which is exactly the value under which this bug is
inert. Proof needs a new scenario: `smartgaps=1`, a single visible client
(to trigger `config.no_border_when_single`, one of `check_hit_no_border`'s
true-producing conditions) placed through a nonzero-offset path — the
scratchpad geometry call (`src/fetch/client.h` callers of
`setclient_coordinate_center` with nonzero `offsetx`/`offsety`) is the most
direct trigger, since most other call sites in `src/mango.c` and
`src/dispatch/bind_define.h` pass `0, 0`.

- Before the fix: the client's placed `x`/`y` (visible in
  `tools/gate-suite.sh`'s per-client `geom=` line) is offset from the
  monitor edge by `c->bw` in the direction the offset pushes it, even though
  `client_draw_border` has zeroed `c->bw` for that same client.
- After the fix: the placed position matches the zero-border-reservation
  geometry `client_draw_border` actually draws.

## Risks

- `check_hit_no_border`'s `config.no_border_when_single` branch depends on
  `c->mon->visible_clients`, which is a live count; the new scenario needs
  a placement dispatch (not just a spawn) to land after that count is
  accurate, or the reproduction will silently test the wrong branch.
- This is the narrowest-blast-radius fix of the six: it only changes
  behaviour for the `smartgaps=1` AND `hit_no_border` AND nonzero-offset
  intersection, which based on current call sites is dominated by the
  scratchpad path.
