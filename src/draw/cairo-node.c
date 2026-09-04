#include "cairo-node.h"

#include <drm_fourcc.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <wayland-server-core.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/util/log.h>

/* Spelled out rather than taken from M_PI or G_PI so this unit needs neither
 * _DEFAULT_SOURCE nor glib. The value is the same double either way. */
#define MANGO_CAIRO_PI 3.14159265358979323846

/*
 * A wlr_buffer backed by a Cairo image surface.
 *
 * The wrapper holds its own reference to the surface. wlr_buffer_drop()
 * releases only the producer reference, so when a consumer still holds a lock
 * the wrapper outlives the drop; without this reference its
 * begin_data_ptr_access would then hand out a pointer into freed Cairo
 * memory.
 */
struct mango_cairo_buffer {
	struct wlr_buffer base;
	cairo_surface_t *surface; /* owned reference */
};

static void cairo_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct mango_cairo_buffer *buf = wl_container_of(wlr_buffer, buf, base);
	cairo_surface_destroy(buf->surface);
	free(buf);
}

static bool cairo_buffer_begin_data_ptr_access(struct wlr_buffer *wlr_buffer,
											   uint32_t flags, void **data,
											   uint32_t *format,
											   size_t *stride) {
	(void)flags;
	struct mango_cairo_buffer *buf = wl_container_of(wlr_buffer, buf, base);

	unsigned char *pixels = cairo_image_surface_get_data(buf->surface);
	if (!pixels) {
		/* A surface in an error state has no pixel data. Say so instead of
		 * handing wlroots a NULL to upload from. */
		wlr_log(WLR_ERROR, "cairo-node: surface has no data (%s)",
				cairo_status_to_string(cairo_surface_status(buf->surface)));
		return false;
	}

	*data = pixels;
	*format = DRM_FORMAT_ARGB8888;
	*stride = (size_t)cairo_image_surface_get_stride(buf->surface);
	return true;
}

static void cairo_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
	(void)wlr_buffer;
}

static const struct wlr_buffer_impl cairo_buffer_impl = {
	.destroy = cairo_buffer_destroy,
	.begin_data_ptr_access = cairo_buffer_begin_data_ptr_access,
	.end_data_ptr_access = cairo_buffer_end_data_ptr_access,
};

void mango_cairo_node_init(MangoCairoNode *node,
						   struct wlr_scene_buffer *scene_buffer) {
	if (!node)
		return;

	node->scene_buffer = scene_buffer;
	node->surface = NULL;
	node->buffer = NULL;
	node->pixel_width = 0;
	node->pixel_height = 0;
}

/*
 * Release the wrapper and the surface.
 *
 * Order matters. The wrapper is dropped first while it still holds its
 * reference, so if a consumer has the buffer locked the pixels stay alive
 * until that lock ends and cairo_buffer_destroy runs. Dropping does not need
 * the buffer detached from the scene first: wlroots removes its own release
 * listener when the buffer is released, and a scene buffer that still holds a
 * lock simply defers the destroy.
 */
static void cairo_node_release_surface(MangoCairoNode *node) {
	if (node->buffer) {
		wlr_buffer_drop(&node->buffer->base);
		node->buffer = NULL;
	}
	if (node->surface) {
		cairo_surface_destroy(node->surface);
		node->surface = NULL;
	}
	node->pixel_width = 0;
	node->pixel_height = 0;
}

cairo_t *mango_cairo_node_begin(MangoCairoNode *node, int32_t pixel_width,
								int32_t pixel_height) {
	if (!node || pixel_width < 1 || pixel_height < 1)
		return NULL;

	if (!node->surface || node->pixel_width != pixel_width ||
		node->pixel_height != pixel_height) {
		/* A wlr_buffer's dimensions are fixed at wlr_buffer_init, so a
		 * resized surface needs a new wrapper. A repaint at a steady size
		 * keeps both, which is what lets wlroots take a damage region. */
		cairo_node_release_surface(node);

		cairo_surface_t *surface = cairo_image_surface_create(
			CAIRO_FORMAT_ARGB32, pixel_width, pixel_height);
		if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
			wlr_log(WLR_ERROR, "cairo-node: %dx%d surface failed: %s",
					pixel_width, pixel_height,
					cairo_status_to_string(cairo_surface_status(surface)));
			cairo_surface_destroy(surface);
			return NULL;
		}

		node->surface = surface;
		node->pixel_width = pixel_width;
		node->pixel_height = pixel_height;
	}

	cairo_t *cr = cairo_create(node->surface);
	if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
		wlr_log(WLR_ERROR, "cairo-node: context failed: %s",
				cairo_status_to_string(cairo_status(cr)));
		cairo_destroy(cr);
		return NULL;
	}

	cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.0);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

	return cr;
}

void mango_cairo_node_commit(MangoCairoNode *node, int32_t logical_width,
							 int32_t logical_height, float scale,
							 const pixman_region32_t *damage) {
	if (!node || !node->scene_buffer || !node->surface)
		return;

	if (!(scale > 0.0f)) {
		wlr_log(WLR_ERROR, "cairo-node: refusing commit at scale %f", scale);
		return;
	}

	cairo_surface_flush(node->surface);

	if (!node->buffer) {
		struct mango_cairo_buffer *buf = calloc(1, sizeof(*buf));
		if (!buf) {
			wlr_log(WLR_ERROR, "cairo-node: buffer wrapper allocation failed");
			return;
		}
		wlr_buffer_init(&buf->base, &cairo_buffer_impl, node->pixel_width,
						node->pixel_height);
		buf->surface = cairo_surface_reference(node->surface);
		node->buffer = buf;
	}

	/* The same wrapper goes back every repaint. wlroots drops its cached
	 * texture on every set, so the new pixels are re-uploaded, and only the
	 * region named here is damaged. NULL means the whole buffer, which is
	 * what a caller that repaints from scratch should pass. */
	wlr_scene_buffer_set_buffer_with_damage(node->scene_buffer,
											&node->buffer->base, damage);
	wlr_scene_buffer_set_dest_size(node->scene_buffer, logical_width,
								   logical_height);
}

void mango_cairo_node_clear(MangoCairoNode *node) {
	if (!node)
		return;

	if (node->scene_buffer) {
		wlr_scene_buffer_set_buffer(node->scene_buffer, NULL);
		wlr_scene_buffer_set_dest_size(node->scene_buffer, 0, 0);
	}
	cairo_node_release_surface(node);
}

void mango_cairo_rounded_rect(cairo_t *cr, double x, double y, double w,
							  double h, double r) {
	if (w <= 0.0 || h <= 0.0)
		return;

	double degrees = MANGO_CAIRO_PI / 180.0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -90 * degrees, 0 * degrees);
	cairo_arc(cr, x + w - r, y + h - r, r, 0 * degrees, 90 * degrees);
	cairo_arc(cr, x + r, y + h - r, r, 90 * degrees, 180 * degrees);
	cairo_arc(cr, x + r, y + r, r, 180 * degrees, 270 * degrees);
	cairo_close_path(cr);
}
