#ifndef MANGO_DRAW_CAIRO_NODE_H
#define MANGO_DRAW_CAIRO_NODE_H

#include <cairo.h>
#include <pixman.h>
#include <stdint.h>
#include <wlr/types/wlr_scene.h>

/*
 * Cairo image surface published on a wlr_scene_buffer.
 *
 * This is a drawing primitive. It holds no compositor state, reads no
 * globals, and knows nothing about Lua. It compiles as its own translation
 * unit, so it cannot see mango.c's statics even if it wanted to.
 *
 * Three properties are the reason it exists (research D-14):
 *
 *   1. The wlr_buffer wrapper owns a reference to the Cairo surface. The
 *      surface is destroyed from inside the buffer's destroy callback, so a
 *      consumer still holding a wlr_buffer_lock() can never read freed
 *      pixels. wlr_buffer_drop() releases only the producer reference.
 *
 *   2. Exactly one wrapper exists per surface and is reused across repaints.
 *      Handing wlroots a fresh wlr_buffer every frame makes it damage the
 *      whole node and makes any damage region meaningless. Reuse is the
 *      prerequisite for partial damage.
 *
 *   3. The output scale is a required argument of the commit call and is
 *      never stored. A remembered scale goes stale the moment the node moves
 *      to a monitor with a different scale.
 */

struct mango_cairo_buffer;

typedef struct {
	/* Borrowed. The caller creates, positions and destroys the scene node;
	 * this struct only attaches buffers to it and sets its destination
	 * size. */
	struct wlr_scene_buffer *scene_buffer;

	/* Owned. NULL until the first successful begin, and again after
	 * clear. */
	cairo_surface_t *surface;

	/* Owned. One wrapper per surface, allocated on first commit and reused
	 * until the surface is replaced. */
	struct mango_cairo_buffer *buffer;

	/* Physical size of `surface`, in pixels. Zero when there is no
	 * surface. */
	int32_t pixel_width, pixel_height;
} MangoCairoNode;

/* Bind a node to an already created scene buffer. Does not take ownership of
 * the scene buffer. */
void mango_cairo_node_init(MangoCairoNode *node,
						   struct wlr_scene_buffer *scene_buffer);

/*
 * Make `surface` exactly pixel_width x pixel_height and return a drawing
 * context cleared to transparent. The surface is reallocated only when the
 * size actually changes, so a repaint at a steady size keeps its wrapper.
 *
 * Returns NULL on a non-positive size or an allocation failure; the caller
 * must check. The caller owns the returned context and destroys it.
 */
cairo_t *mango_cairo_node_begin(MangoCairoNode *node, int32_t pixel_width,
								int32_t pixel_height);

/*
 * Flush the surface and publish it on the scene buffer at the given logical
 * size.
 *
 * `scale` is the output scale the surface was rasterised at. It is required
 * at every commit precisely so that no caller can fall back on a remembered
 * one; the node stores no scale of its own. A non-positive scale is rejected
 * and reported.
 *
 * `damage` is in buffer-local coordinates, that is physical pixels of this
 * surface, matching wlr_scene_buffer_set_buffer_with_damage. NULL means the
 * whole buffer changed, which is the honest answer for any caller that
 * repaints its surface from scratch.
 */
void mango_cairo_node_commit(MangoCairoNode *node, int32_t logical_width,
							 int32_t logical_height, float scale,
							 const pixman_region32_t *damage);

/* Detach the buffer from the scene node and release the surface. The node
 * stays usable: a later begin allocates a fresh surface. */
void mango_cairo_node_clear(MangoCairoNode *node);

/* Rounded rectangle path, shared so every decoration rounds its corners the
 * same way. Draws nothing when the box is empty. */
void mango_cairo_rounded_rect(cairo_t *cr, double x, double y, double w,
							  double h, double r);

#endif // MANGO_DRAW_CAIRO_NODE_H
