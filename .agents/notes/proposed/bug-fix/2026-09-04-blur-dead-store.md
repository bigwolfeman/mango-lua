# Agent Note: client_draw_blur dead store discards the ignore-output-clip case

Status: proposed

## Problem

`client_draw_blur` (`src/animation/client.h:492-524`) computes the blur
node's position and size twice for the same code path, and the second
computation unconditionally overwrites the first with no `else`:

```c
if (config.blur && !c->noblur) {

	if (client_is_ignore_output_clip(c)) {
		blur_x = c->bw;
		blur_y = c->bw;
		blur_width = c->animation.current.width - 2 * (int32_t)c->bw;
		blur_height = c->animation.current.height - 2 * (int32_t)c->bw;
	}

	blur_x = clip_box.x + (int32_t)c->bw;
	blur_y = clip_box.y + (int32_t)c->bw;
	blur_width = c->animation.current.width - 2 * (int32_t)c->bw -
				 clip_box.width - clip_box.x;
	blur_height = c->animation.current.height - 2 * (int32_t)c->bw -
				  clip_box.height - clip_box.y;
	wlr_scene_node_set_enabled(&c->blur->node, true);
	wlr_scene_node_set_position(&c->blur->node, blur_x, blur_y);
	wlr_scene_blur_set_size(c->blur, blur_width, blur_height);
} else {
	wlr_scene_node_set_enabled(&c->blur->node, false);
}
```

The `if (client_is_ignore_output_clip(c))` body is lines 506-511; the block
that unconditionally reassigns all four variables starts two lines after its
closing brace, at line 513, and runs through line 518. `tasks.md` cites
`505-520`; the actual span the two computations occupy is `504-521`
(`504` is the `if (config.blur...)` guard, `521` the `wlr_scene_blur_set_size`
call) — close enough to be the same finding, corrected here to the exact
statement lines.

Whatever `blur_x`/`blur_y`/`blur_width`/`blur_height` are set to inside the
`client_is_ignore_output_clip(c)` branch is discarded four lines later,
every time, because nothing conditions the second assignment on the first
having *not* run. This reads as a copy-paste of the equivalent block in
`client_draw_shield` that lost its `else` — the sibling function this one
was evidently modelled on branches the two cases apart rather than falling
through one into the other. The practical effect: a client for which
`client_is_ignore_output_clip(c)` is true is blurred using the same
`clip_box`-relative geometry as a client for which it is false, so its blur
region is sized and positioned against output-edge clipping it was supposed
to be exempt from.

## Proposal

Give the two branches an `else`, matching the evident intent:

```c
if (client_is_ignore_output_clip(c)) {
	blur_x = c->bw;
	blur_y = c->bw;
	blur_width = c->animation.current.width - 2 * (int32_t)c->bw;
	blur_height = c->animation.current.height - 2 * (int32_t)c->bw;
} else {
	blur_x = clip_box.x + (int32_t)c->bw;
	blur_y = clip_box.y + (int32_t)c->bw;
	blur_width = c->animation.current.width - 2 * (int32_t)c->bw -
				 clip_box.width - clip_box.x;
	blur_height = c->animation.current.height - 2 * (int32_t)c->bw -
				  clip_box.height - clip_box.y;
}
wlr_scene_node_set_enabled(&c->blur->node, true);
wlr_scene_node_set_position(&c->blur->node, blur_x, blur_y);
wlr_scene_blur_set_size(c->blur, blur_width, blur_height);
```

`client_draw_shield` should be read alongside this fix to confirm which of
the two branches it actually implements as its non-defective reference, and
that `client_is_ignore_output_clip(c)`'s semantics (which clients answer
true — likely floating or always-on-top clients not subject to per-output
tiling clip) still match the branch this restores.

## Alternatives considered

**Delete the `client_is_ignore_output_clip(c)` branch instead of restoring
it**, on the theory that four lines of dead code for over a year (this is
inherited, not introduced by the fork) means nobody has needed the
exemption. Rejected: `client_is_ignore_output_clip` is a real, named
predicate used elsewhere in the file (`client_draw_shield`), so it encodes a
real distinction the author intended blur to also respect; deleting the
branch converts a bug into a deliberate, undocumented feature removal.

**Fix in this feature's diff.** Rejected per `PLAN.md`'s scope decision:
`client_draw_blur` reads `c->bw`, and this feature's per-edge border split
touches every `c->bw` read site in this file. Landing the dead-store fix in
the same diff as the four-value border split would make it impossible to
tell, from the pixel diff alone, which change caused which pixels to move.

## Acceptance criteria

Not provable by the current suite: every config in `tools/gate-conf/` sets
`blur=0`, and `tools/measure-border.py` measures border-colour pixels, not
blur node geometry. Proof needs a new scenario (`blur=1` config) and a new
measurement, most directly `wlr_scene_blur`'s node position/size read back
through a debug IPC dump or a purpose-built probe akin to
`tools/probe/curve-probe.c`, since blur has no distinct colour signature a
screenshot diff can key on.

With such tooling:
- Construct one client for which `client_is_ignore_output_clip(c)` is true
  and one for which it is false, both under the same `clip_box`.
- Before the fix: both clients' blur node geometry is identical (derived
  from `clip_box` alone).
- After the fix: the ignore-output-clip client's blur geometry is
  `(c->bw, c->bw, current.width - 2*bw, current.height - 2*bw)`, independent
  of `clip_box`; the other client's is unchanged.

## Risks

- `client_is_ignore_output_clip(c)`'s current call sites (this note found
  only `client_draw_blur` and `client_draw_shield`) should be re-confirmed
  before trusting `client_draw_shield`'s branch as the correct template;
  it was read, not diffed line-for-line against this function, as part of
  filing this note.
- Any client currently relying on today's (wrong) uniform blur sizing —
  unlikely, but unverified — would see its blur region move when this is
  fixed.
