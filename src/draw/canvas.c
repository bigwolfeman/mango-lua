#include "canvas.h"

#include <math.h>
#include <stddef.h>
#include <wlr/util/log.h>

/* Scale a logical extent to physical pixels. Rounded up, so a fractional
 * output scale never leaves the last row or column of a decoration
 * unrasterised. */
static int32_t canvas_to_pixels(int32_t logical, float scale) {
	double v = ceil((double)logical * (double)scale);
	if (v < 1.0)
		return 0;
	if (v > (double)INT32_MAX)
		return 0;
	return (int32_t)v;
}

void mango_canvas_init(MangoCanvas *canvas,
					   struct wlr_scene_buffer *scene_buffer) {
	if (!canvas)
		return;

	mango_cairo_node_init(&canvas->node, scene_buffer);

	canvas->paint_fn = NULL;
	canvas->user = NULL;

	canvas->logical_width = 0;
	canvas->logical_height = 0;
	canvas->scale = 0.0f;

	canvas->dirty = false;
	canvas->damage_valid = false;
	pixman_region32_init(&canvas->damage);

	canvas->paint_epoch = 0;
	canvas->consecutive_failures = 0;
	canvas->paint_failed = false;
	canvas->disabled = false;
}

void mango_canvas_set_paint(MangoCanvas *canvas, MangoCanvasPaintFn paint_fn,
							void *user) {
	if (!canvas)
		return;

	canvas->paint_fn = paint_fn;
	canvas->user = user;

	/* A new callback draws something new, and it starts with a clean failure
	 * record: the ten failures that disabled the old one say nothing about
	 * this one. */
	canvas->consecutive_failures = 0;
	canvas->disabled = false;
	mango_canvas_mark_dirty(canvas);
}

void mango_canvas_mark_dirty(MangoCanvas *canvas) {
	if (!canvas)
		return;

	canvas->dirty = true;
	canvas->damage_valid = false;
	pixman_region32_clear(&canvas->damage);
}

bool mango_canvas_damage(MangoCanvas *canvas, int32_t x, int32_t y, int32_t w,
						 int32_t h) {
	if (!canvas || w < 1 || h < 1)
		return false;

	if (!canvas->dirty) {
		/* First damage since the last render starts a fresh region. */
		canvas->dirty = true;
		canvas->damage_valid = true;
		pixman_region32_clear(&canvas->damage);
	}

	/* A full repaint already pending stays a full repaint. Unioning into a
	 * region nobody will read would only cost time. */
	if (canvas->damage_valid)
		pixman_region32_union_rect(&canvas->damage, &canvas->damage, x, y,
								   (unsigned int)w, (unsigned int)h);

	return true;
}

void mango_canvas_note_paint_failure(MangoCanvas *canvas) {
	if (canvas)
		canvas->paint_failed = true;
}

bool mango_canvas_is_disabled(const MangoCanvas *canvas) {
	return canvas && canvas->disabled;
}

uint64_t mango_canvas_epoch(const MangoCanvas *canvas) {
	return canvas ? canvas->paint_epoch : 0;
}

/* Translate the accumulated logical damage into buffer-local pixels.
 *
 * Buffer-local means physical pixels of this surface, which is what
 * wlr_scene_buffer_set_buffer_with_damage takes. Each rectangle is grown
 * outwards to whole pixels: a half-covered pixel is a changed pixel. */
static void canvas_damage_to_buffer(const MangoCanvas *canvas, float scale,
									int32_t pixel_width, int32_t pixel_height,
									pixman_region32_t *out) {
	pixman_region32_init(out);

	int nrects = 0;
	const pixman_box32_t *rects = pixman_region32_rectangles(
		(pixman_region32_t *)&canvas->damage, &nrects);

	for (int i = 0; i < nrects; i++) {
		int32_t x1 = (int32_t)floor((double)rects[i].x1 * (double)scale);
		int32_t y1 = (int32_t)floor((double)rects[i].y1 * (double)scale);
		int32_t x2 = (int32_t)ceil((double)rects[i].x2 * (double)scale);
		int32_t y2 = (int32_t)ceil((double)rects[i].y2 * (double)scale);

		if (x1 < 0)
			x1 = 0;
		if (y1 < 0)
			y1 = 0;
		if (x2 > pixel_width)
			x2 = pixel_width;
		if (y2 > pixel_height)
			y2 = pixel_height;
		if (x2 <= x1 || y2 <= y1)
			continue;

		pixman_region32_union_rect(out, out, x1, y1, (unsigned int)(x2 - x1),
								   (unsigned int)(y2 - y1));
	}
}

bool mango_canvas_wants_render(const MangoCanvas *canvas, int32_t logical_width,
							   int32_t logical_height, float scale) {
	if (!canvas || canvas->disabled || !canvas->paint_fn)
		return false;

	if (logical_width < 1 || logical_height < 1 || !(scale > 0.0f))
		return false;

	if (canvas_to_pixels(logical_width, scale) < 1 ||
		canvas_to_pixels(logical_height, scale) < 1)
		return false;

	return canvas->dirty || logical_width != canvas->logical_width ||
		   logical_height != canvas->logical_height || scale != canvas->scale;
}

bool mango_canvas_render(MangoCanvas *canvas, int32_t logical_width,
						 int32_t logical_height, float scale) {
	if (!mango_canvas_wants_render(canvas, logical_width, logical_height,
								   scale))
		return false;

	int32_t pixel_width = canvas_to_pixels(logical_width, scale);
	int32_t pixel_height = canvas_to_pixels(logical_height, scale);

	bool geometry_changed = logical_width != canvas->logical_width ||
							logical_height != canvas->logical_height ||
							scale != canvas->scale;

	/* Partial damage needs the same wrapper on both sides of the repaint. A
	 * surface that changes pixel size is reallocated inside begin(), which
	 * makes any region meaningless, so the honest answer there is "all of
	 * it". */
	bool partial = canvas->dirty && canvas->damage_valid && !geometry_changed &&
				   canvas->node.buffer != NULL &&
				   canvas->node.pixel_width == pixel_width &&
				   canvas->node.pixel_height == pixel_height;

	cairo_t *cr =
		mango_cairo_node_begin(&canvas->node, pixel_width, pixel_height);
	if (!cr) {
		/* begin() has already said what went wrong. Count it: a surface that
		 * cannot be allocated at this size will not start succeeding on the
		 * next frame either. */
		canvas->logical_width = logical_width;
		canvas->logical_height = logical_height;
		canvas->scale = scale;
		canvas->dirty = false;
		canvas->damage_valid = false;
		pixman_region32_clear(&canvas->damage);
		if (++canvas->consecutive_failures >= MANGO_CANVAS_MAX_FAILURES) {
			canvas->disabled = true;
			wlr_log(WLR_ERROR,
					"canvas: disabled after %u consecutive failed paints",
					canvas->consecutive_failures);
		}
		return false;
	}

	/* The callback works in logical coordinates and never sees the output
	 * scale. That is the whole point of taking the scale as an argument: a
	 * script draws a 24-pixel bar and gets a 24-pixel bar on every output. */
	cairo_scale(cr, (double)scale, (double)scale);

	canvas->paint_failed = false;
	canvas->paint_fn(cr, (int)logical_width, (int)logical_height, canvas->user);

	/* Deliberately no save/restore fence around the callback. A callback that
	 * has already unbalanced the stack would only be hidden by one, and
	 * cairo_status() below reports exactly that: one stray restore latches
	 * CAIRO_STATUS_INVALID_RESTORE, after which the context silently ignores
	 * every operation (research D-19). Reading the status is how this layer
	 * notices. */
	cairo_status_t status = cairo_status(cr);
	cairo_destroy(cr);

	/* Bumped after the callback returns, so a context a script stashed during
	 * this paint compares unequal from here on (data-model E-07). */
	canvas->paint_epoch++;

	canvas->logical_width = logical_width;
	canvas->logical_height = logical_height;
	canvas->scale = scale;
	canvas->dirty = false;

	if (canvas->paint_failed || status != CAIRO_STATUS_SUCCESS) {
		if (status != CAIRO_STATUS_SUCCESS)
			wlr_log(WLR_ERROR, "canvas: paint left the context in error: %s",
					cairo_status_to_string(status));
		canvas->damage_valid = false;
		pixman_region32_clear(&canvas->damage);

		/* Not committed on purpose: the scene keeps the last good buffer, so
		 * a broken paint leaves the previous frame on screen instead of a
		 * hole (T069). */
		if (++canvas->consecutive_failures >= MANGO_CANVAS_MAX_FAILURES) {
			canvas->disabled = true;
			wlr_log(WLR_ERROR,
					"canvas: disabled after %u consecutive failed paints",
					canvas->consecutive_failures);
		}
		return false;
	}

	canvas->consecutive_failures = 0;

	if (partial) {
		pixman_region32_t buffer_damage;
		canvas_damage_to_buffer(canvas, scale, pixel_width, pixel_height,
								&buffer_damage);
		if (pixman_region32_not_empty(&buffer_damage))
			mango_cairo_node_commit(&canvas->node, logical_width,
									logical_height, scale, &buffer_damage);
		else
			mango_cairo_node_commit(&canvas->node, logical_width,
									logical_height, scale, NULL);
		pixman_region32_fini(&buffer_damage);
	} else {
		mango_cairo_node_commit(&canvas->node, logical_width, logical_height,
								scale, NULL);
	}

	canvas->damage_valid = false;
	pixman_region32_clear(&canvas->damage);
	return true;
}

void mango_canvas_reset(MangoCanvas *canvas) {
	if (!canvas)
		return;

	mango_cairo_node_clear(&canvas->node);
	canvas->logical_width = 0;
	canvas->logical_height = 0;
	canvas->scale = 0.0f;
	canvas->dirty = false;
	canvas->damage_valid = false;
	pixman_region32_clear(&canvas->damage);
}

void mango_canvas_finish(MangoCanvas *canvas) {
	if (!canvas)
		return;

	mango_cairo_node_clear(&canvas->node);
	/* Re-initialised, not just released: pixman_region32_fini() on an already
	 * finished region is a double free, and this being idempotent is what
	 * lets destroynotify() run the same teardown unmapnotify() already ran. */
	pixman_region32_fini(&canvas->damage);
	pixman_region32_init(&canvas->damage);

	canvas->node.scene_buffer = NULL;
	canvas->paint_fn = NULL;
	canvas->user = NULL;
	canvas->logical_width = 0;
	canvas->logical_height = 0;
	canvas->scale = 0.0f;
	canvas->dirty = false;
	canvas->damage_valid = false;
	canvas->disabled = true;
}
