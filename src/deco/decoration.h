/* A canvas anchored to a client (data-model E-04).
 *
 * A decoration is a rectangle of script-drawn pixels that keeps station on a
 * window. It owns a wlr_scene_buffer parented to one of the client's two
 * decoration trees, and a MangoCanvas that paints into it.
 *
 * Everything about where a decoration goes is derived, per frame, from
 * c->animation.current in the existing draw chain (T052). That is the same
 * geometry client_draw_border() and client_draw_groupbar() read, so a
 * decoration follows an open, move, resize or tag animation for free: no
 * script runs, no repaint happens, only the node moves.
 *
 * This file is #included into mango.c after deco/border.h and before
 * animation/client.h, which is what calls client_draw_decorations().
 *
 * WHAT LIVES ELSEWHERE
 *
 *   - The pixels: src/draw/canvas.c, a separate translation unit with no
 *     compositor state and no Lua.
 *   - The Lua surface, the paint thunk and the handle table: src/lua_canvas.h
 *     (T062-T069). `paint_ref` and `generation` below are that file's fields;
 *     nothing here reads them.
 *   - Stretch axes and the drift-threshold repaint budget: T089/T090. The
 *     fields are here because E-04 defines them and attach() must accept
 *     them; the behaviour is not implemented yet, and until it is a
 *     decoration repaints whenever its size changes, which is correct and
 *     merely unoptimised.
 */

#ifndef MANGO_DECO_DECORATION_H
#define MANGO_DECO_DECORATION_H

typedef enum {
	DECO_TOP,
	DECO_RIGHT,
	DECO_BOTTOM,
	DECO_LEFT,
	DECO_OVERLAY
} DecoAnchor;

typedef enum { DECO_BELOW, DECO_ABOVE } DecoLayer;

typedef enum { STRETCH_NONE, STRETCH_X, STRETCH_Y, STRETCH_BOTH } DecoStretch;

/* The dead value for Decoration.paint_ref. Spelled through LUA_NOREF where
 * Lua is compiled in so the two can never drift apart. */
#ifdef LUA_PLUGIN
#define DECO_PAINT_REF_NONE LUA_NOREF
#else
#define DECO_PAINT_REF_NONE (-2)
#endif

typedef struct {
	DecoAnchor anchor;
	DecoLayer layer;
	int32_t extent;	  /* thickness along the anchored axis, logical px */
	int32_t standoff; /* gap between the window edge and the decoration */

	DecoStretch stretch;
	int32_t min_w, min_h;

	MangoCanvasPaintFn paint_fn; /* required; called with the Decoration * */
	void *user;					 /* stored on d->user, opaque here */
} DecorationSpec;

typedef struct Decoration {
	Client *client; /* owner; the decoration dies with it */

	/* Owned, unlike the one MangoCairoNode borrows: this struct creates the
	 * scene buffer, so this struct destroys it. */
	struct wlr_scene_buffer *scene_buffer;
	MangoCanvas canvas;

	DecoAnchor anchor;
	DecoLayer layer;
	int32_t extent;
	int32_t standoff;

	DecoStretch stretch;
	int32_t min_w, min_h;
	float last_paint_w, last_paint_h; /* drift threshold reference (T089) */
	uint32_t redraws_this_gesture;	  /* capped at 5, FR-023 (T089) */

	int paint_ref;		 /* luaL_ref, owned by src/lua_canvas.h */
	uint32_t generation; /* ABA safety for the Lua-visible handle */

	/* Whatever the attaching layer wants back. The paint callback is handed
	 * the Decoration itself, so it reaches this through `d->user`. */
	void *user;

	/* Last placement pushed to the scene. wlroots may or may not short
	 * circuit a redundant set; this runs once per decoration per frame, so
	 * it does not rely on that. */
	struct wlr_box placed;
	struct wlr_fbox placed_src;
	bool placed_src_set;
	bool placed_enabled;

	struct wl_list link; /* Client.decorations */
} Decoration;

/* Never reused, so a handle built from it can never name a later decoration
 * that happens to land in the same slot. */
static uint32_t deco_generation_counter;

/* Decorations are not pointer targets in this release (FR-029: the interface
 * accepts the three pointer fields and rejects them). Without this a
 * `layer = "above"` decoration covering a window would swallow every click
 * meant for the window, because wlr_scene_node_at() stops at the topmost node
 * that accepts input and xytonode() then walks up to the client's own
 * node.data. */
static bool deco_point_accepts_input(struct wlr_scene_buffer *buffer,
									 double *sx, double *sy) {
	(void)buffer;
	(void)sx;
	(void)sy;
	return false;
}

/* ---------- lifecycle ---------- */

#ifdef LUA_PLUGIN
/* Defined in src/lua_canvas.h, which mango.c includes much later because it
 * needs `L`. Every decoration dies through decoration_destroy(), including
 * the ones that die with their client, and the Lua layer has two things to
 * undo when that happens: release paint_ref, and clear the handle slot that
 * still points at this struct. Neither is reachable from here, and a
 * decoration that skipped both would leave a registry entry leaked and a
 * live handle resolving to freed memory. */
static void lua_canvas_forget(Decoration *d);
#endif

static void decoration_destroy(Decoration *d) {
	if (!d)
		return;

#ifdef LUA_PLUGIN
	lua_canvas_forget(d);
#endif

	wl_list_remove(&d->link);

	/* The canvas releases its surface and its wlr_buffer wrapper first. The
	 * wrapper holds its own reference to the Cairo surface, so a fadeout
	 * snapshot or an in-flight output commit that still has the buffer
	 * locked keeps reading valid pixels until it lets go. */
	mango_canvas_finish(&d->canvas);

	if (d->scene_buffer) {
		wlr_scene_node_destroy(&d->scene_buffer->node);
		d->scene_buffer = NULL;
	}

	free(d);
}

/* Tear down every decoration on a client.
 *
 * Idempotent, and safe on a client that has been through this once already:
 * the list is left empty, not dangling. Called from unmapnotify() before the
 * client's scene tree is destroyed, and again from destroynotify() before the
 * Client itself is freed (T053). */
static void decoration_destroy_all(Client *c) {
	if (!c || !c->decorations.next)
		return; /* never initialised: nothing was ever attached */

	Decoration *d, *tmp;
	wl_list_for_each_safe(d, tmp, &c->decorations, link) {
		decoration_destroy(d);
	}
	wl_list_init(&c->decorations);
}

/*
 * Attach a decoration to a mapped client.
 *
 * Returns NULL, having allocated nothing, when the client has no decoration
 * trees (it is unmapped, or it is an unmanaged X11 surface), when the spec
 * has no paint callback, or when the spec's numbers cannot describe a
 * rectangle. The caller reports the reason; this layer does not guess.
 */
static Decoration *decoration_attach(Client *c, const DecorationSpec *spec) {
	if (!c || !spec || !spec->paint_fn)
		return NULL;
	/* extent is the thickness along the anchored axis, so an anchored
	 * decoration needs at least one pixel of it. DECO_OVERLAY has no anchored
	 * axis and ignores extent entirely; see decoration_box(). */
	if (spec->anchor != DECO_OVERLAY && spec->extent < 1)
		return NULL;
	if (spec->min_w < 0 || spec->min_h < 0)
		return NULL;

	struct wlr_scene_tree *parent =
		spec->layer == DECO_ABOVE ? c->deco_above : c->deco_below;
	if (!parent)
		return NULL;

	Decoration *d = ecalloc(1, sizeof(*d));
	d->scene_buffer = wlr_scene_buffer_create(parent, NULL);
	if (!d->scene_buffer) {
		free(d);
		return NULL;
	}
	d->scene_buffer->point_accepts_input = deco_point_accepts_input;
	/* No node.data. xytonode() walks up to the client's tree for anything
	 * that has none, and with input refused above it never gets that far. */

	mango_canvas_init(&d->canvas, d->scene_buffer);
	/* The callback's `user` is the Decoration, not spec->user. L3-LUA's paint
	 * thunk needs paint_ref and generation, and attach() is what creates the
	 * struct holding them, so the caller cannot pass it in. Whatever the
	 * caller wanted to hand its own callback is on d->user. */
	mango_canvas_set_paint(&d->canvas, spec->paint_fn, d);

	d->client = c;
	d->anchor = spec->anchor;
	d->layer = spec->layer;
	d->extent = spec->extent;
	d->standoff = spec->standoff;
	d->stretch = spec->stretch;
	d->min_w = spec->min_w;
	d->min_h = spec->min_h;
	d->paint_ref = DECO_PAINT_REF_NONE;
	d->generation = ++deco_generation_counter;
	d->user = spec->user;
	/* ecalloc left placed, placed_src_set and placed_enabled zeroed, which is
	 * the state a freshly created scene buffer is in for everything except
	 * enablement: wlroots creates nodes enabled. */
	wlr_scene_node_set_enabled(&d->scene_buffer->node, false);

	wl_list_insert(c->decorations.prev, &d->link);
	return d;
}

/*
 * Ask for the frame a dirty canvas needs.
 *
 * Marking a canvas dirty damages nothing on its own, and client_draw_frame()
 * returns early unless need_output_flush is set, so a redraw that only marked
 * the canvas would sit there until the window next happened to move. That is
 * the same problem, and the same answer, as a state change that alters the
 * border's width without altering its colour; see setborder_color().
 */
static void decoration_request_frame(Decoration *d) {
	if (!d || !d->client)
		return;

	d->client->need_output_flush = true;
	if (d->client->mon && d->client->mon->wlr_output)
		wlr_output_schedule_frame(d->client->mon->wlr_output);
}

/* Mark for a full repaint on the next frame. */
static void decoration_redraw(Decoration *d) {
	if (!d)
		return;
	mango_canvas_mark_dirty(&d->canvas);
	decoration_request_frame(d);
}

/* Mark a rectangle of the decoration's logical space for repaint. */
static bool decoration_damage(Decoration *d, int32_t x, int32_t y, int32_t w,
							  int32_t h) {
	if (!d || !mango_canvas_damage(&d->canvas, x, y, w, h))
		return false;
	decoration_request_frame(d);
	return true;
}

/* ---------- geometry ---------- */

/*
 * Where a decoration sits, in coordinates local to the client's scene tree.
 *
 * The client's scene node is positioned at c->animation.current's origin, so
 * the window box is {0, 0, cur.width, cur.height} here and an anchored
 * decoration lands outside it: a top decoration at a negative y, a bottom one
 * past cur.height. That is what lets a decoration follow motion without
 * anybody recomputing it.
 *
 * `standoff` pushes the decoration away from the window; a negative standoff
 * pulls it in over the border. `extent` is the thickness along the anchored
 * axis and has no meaning for DECO_OVERLAY, which covers the window box
 * grown by `standoff` on all four sides.
 *
 * Returns false when the result is not a drawable rectangle.
 */
static bool decoration_box(const Decoration *d, struct wlr_box cur,
						   struct wlr_box *out) {
	int32_t w = cur.width, h = cur.height;
	if (!d || !out || w < 1 || h < 1)
		return false;

	switch (d->anchor) {
	case DECO_TOP:
		*out = (struct wlr_box){0, -(d->standoff + d->extent), w, d->extent};
		break;
	case DECO_BOTTOM:
		*out = (struct wlr_box){0, h + d->standoff, w, d->extent};
		break;
	case DECO_LEFT:
		*out = (struct wlr_box){-(d->standoff + d->extent), 0, d->extent, h};
		break;
	case DECO_RIGHT:
		*out = (struct wlr_box){w + d->standoff, 0, d->extent, h};
		break;
	case DECO_OVERLAY:
	default:
		*out = (struct wlr_box){-d->standoff, -d->standoff, w + 2 * d->standoff,
								h + 2 * d->standoff};
		break;
	}

	return out->width >= 1 && out->height >= 1;
}

/*
 * Trim a decoration box to the monitor, the same way the border is trimmed.
 *
 * `offsets` counts how far the client hangs past each monitor edge, in the
 * order compute_edge_offsets() fills it: x left, y top, width right, height
 * bottom. An edge with a zero offset is not clipped at all, which is what
 * keeps a top decoration - which legitimately sits at a negative y - visible
 * on a window that is nowhere near the top of the screen.
 *
 * With every offset zero, and that is every client that is neither scroll
 * tiled nor mid tag animation, this returns `box` unchanged.
 */
static struct wlr_box decoration_trim(struct wlr_box box, struct wlr_box cur,
									  struct ivec2 offsets) {
	int32_t x1 = box.x, y1 = box.y;
	int32_t x2 = box.x + box.width, y2 = box.y + box.height;

	if (offsets.x > 0 && x1 < offsets.x)
		x1 = offsets.x;
	if (offsets.y > 0 && y1 < offsets.y)
		y1 = offsets.y;
	if (offsets.width > 0 && x2 > cur.width - offsets.width)
		x2 = cur.width - offsets.width;
	if (offsets.height > 0 && y2 > cur.height - offsets.height)
		y2 = cur.height - offsets.height;

	return (struct wlr_box){x1, y1, GEZERO(x2 - x1), GEZERO(y2 - y1)};
}

/* ---------- per-frame draw ---------- */

static void decoration_set_enabled(Decoration *d, bool enabled) {
	if (d->placed_enabled == enabled)
		return;
	d->placed_enabled = enabled;
	wlr_scene_node_set_enabled(&d->scene_buffer->node, enabled);
}

static void decoration_draw(Decoration *d, struct wlr_box cur,
							struct ivec2 offsets, float scale) {
	struct wlr_box box;
	if (!decoration_box(d, cur, &box)) {
		decoration_set_enabled(d, false);
		return;
	}

	struct wlr_box vis = decoration_trim(box, cur, offsets);
	if (vis.width < 1 || vis.height < 1) {
		decoration_set_enabled(d, false);
		return;
	}

	/* The canvas is always rasterised at its full logical size. The trim is
	 * applied as a source rectangle on the scene node, so a window sliding
	 * past a monitor edge costs a node update and not a repaint per frame. */
	/* A repaint publishes a new buffer and, with it, a destination size of the
	 * canvas's full logical size. Everything below is therefore re-applied
	 * whenever a repaint actually happened, not only when the visible box
	 * moved: a clipped decoration whose content resized while its visible box
	 * did not would otherwise keep the size the commit just wrote. */
	bool repainted =
		mango_canvas_render(&d->canvas, box.width, box.height, scale);

	if (repainted || d->placed.x != vis.x || d->placed.y != vis.y) {
		wlr_scene_node_set_position(&d->scene_buffer->node, vis.x, vis.y);
		d->placed.x = vis.x;
		d->placed.y = vis.y;
	}

	bool clipped = vis.x != box.x || vis.y != box.y || vis.width != box.width ||
				   vis.height != box.height;
	if (clipped) {
		struct wlr_fbox src = {
			.x = (double)(vis.x - box.x) * (double)scale,
			.y = (double)(vis.y - box.y) * (double)scale,
			.width = (double)vis.width * (double)scale,
			.height = (double)vis.height * (double)scale,
		};
		if (repainted || !d->placed_src_set ||
			!wlr_fbox_equal(&d->placed_src, &src)) {
			wlr_scene_buffer_set_source_box(d->scene_buffer, &src);
			d->placed_src = src;
			d->placed_src_set = true;
		}
	} else if (repainted || d->placed_src_set) {
		wlr_scene_buffer_set_source_box(d->scene_buffer, NULL);
		d->placed_src_set = false;
	}

	if (repainted || d->placed.width != vis.width ||
		d->placed.height != vis.height) {
		wlr_scene_buffer_set_dest_size(d->scene_buffer, vis.width, vis.height);
		d->placed.width = vis.width;
		d->placed.height = vis.height;
	}

	d->last_paint_w = (float)box.width;
	d->last_paint_h = (float)box.height;
	decoration_set_enabled(d, true);
}

/*
 * Draw every decoration on a client. Called from the existing draw chain,
 * after client_draw_border() has settled c->bw and c->fake_no_border.
 *
 * Suppression (T050, FR-016):
 *   - deco_above is hidden while the window is fullscreen, unconditionally
 *     and with no way to override it in this release.
 *   - deco_below follows the border. client_draw_border() hides the ring when
 *     the window is fullscreen and shrinks it to nothing when the window hit
 *     the no-border rule, and c->fake_no_border is the flag that branch
 *     leaves behind, so reading it here keeps the two in step instead of
 *     re-deriving the same condition a second time.
 */
static void client_draw_decorations(Client *c, struct ivec2 offsets) {
	if (!c || c->iskilling || !client_surface(c)->mapped)
		return;
	if (!c->decorations.next || wl_list_empty(&c->decorations))
		return;

	bool above_on = !c->isfullscreen;
	bool below_on = !c->isfullscreen && !c->fake_no_border;

	if (c->deco_above && c->deco_above->node.enabled != above_on)
		wlr_scene_node_set_enabled(&c->deco_above->node, above_on);
	if (c->deco_below && c->deco_below->node.enabled != below_on)
		wlr_scene_node_set_enabled(&c->deco_below->node, below_on);

	if (!above_on && !below_on)
		return;

	float scale = c->mon ? c->mon->wlr_output->scale : 1.0f;
	struct wlr_box cur = c->animation.current;

	Decoration *d;
	wl_list_for_each(d, &c->decorations, link) {
		/* The parent tree is already off; drawing into it would burn a
		 * repaint on pixels nothing can see. */
		if (!(d->layer == DECO_ABOVE ? above_on : below_on))
			continue;
		decoration_draw(d, cur, offsets, scale);
	}
}

#endif // MANGO_DECO_DECORATION_H
