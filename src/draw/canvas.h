#ifndef MANGO_DRAW_CANVAS_H
#define MANGO_DRAW_CANVAS_H

#include <cairo.h>
#include <pixman.h>
#include <stdbool.h>
#include <stdint.h>
#include <wlr/types/wlr_scene.h>

#include "cairo-node.h"

/*
 * A script-driven Cairo drawing surface on a scene node (data-model E-03).
 *
 * This is its own translation unit. It holds no compositor state, reads no
 * globals, and contains no Lua: it cannot see mango.c's statics, `lua_State
 * *L` included, and must not grow a dependency on them. The only thing it
 * knows about its caller is an opaque `void *user` it hands back untouched.
 *
 * Two rules it inherits from cairo-node.h and does not work around:
 *
 *   - The output scale is an argument of every render, never a remembered
 *     field to fall back on. `scale` below records what the pixels on screen
 *     were drawn at; it is never the source of a later render.
 *   - The wlr_scene_buffer is borrowed. Whoever creates the scene node
 *     positions and destroys it.
 *
 * WHAT THIS DELIBERATELY DOES NOT DO (T048, research D-13)
 *
 * text-node.c keeps a `cached_*` shadow copy of every input and skips the
 * repaint when they all match. That works because C can compare the inputs of
 * a text node: a string, a font, some colours. A canvas's input is an
 * arbitrary script closure over state C cannot see, let alone hash. There is
 * no shadow copy here and there must never be one; a canvas repaints when it
 * is dirtied explicitly, or when its size or output scale changes.
 *
 * PARTIAL DAMAGE, HONESTLY
 *
 * mango_canvas_damage() narrows the region handed to the scene, so wlroots
 * re-uploads and recomposites only that rectangle. It does NOT narrow what
 * Cairo draws: the paint callback always redraws the whole surface, because
 * re-running part of a script closure is not a thing C can ask for. The saved
 * work is the upload and the composite, which is what the region argument of
 * wlr_scene_buffer_set_buffer_with_damage buys. Callers that need the pixels
 * outside the damage rectangle preserved get that for free, since the
 * callback reproduces them.
 */

typedef void (*MangoCanvasPaintFn)(cairo_t *cr, int width, int height,
								   void *user);

/* Consecutive failed paints after which the callback is switched off. A
 * script that raises every frame is a script that would otherwise print at
 * frame rate forever (FR-030, T069). */
#define MANGO_CANVAS_MAX_FAILURES 10

typedef struct {
	/* Owns the Cairo surface and the wlr_buffer wrapper; borrows the scene
	 * buffer it was initialised with. */
	MangoCairoNode node;

	MangoCanvasPaintFn paint_fn;
	void *user;

	/* The geometry of the last attempted paint. A failed attempt records its
	 * geometry too, so a callback that fails does not spin retrying the same
	 * size every frame; it retries when dirtied or when the size or scale
	 * moves again. */
	int32_t logical_width, logical_height;
	float scale;

	/* Explicit dirt. See the T048 note above. */
	bool dirty;
	bool damage_valid;		  /* the region below fully describes the change */
	pixman_region32_t damage; /* logical coordinates, accumulated */

	/* Bumped once every time the paint callback returns. A drawing context
	 * handed to a script is alive only while this matches the value it was
	 * created at (data-model E-07). */
	uint64_t paint_epoch;

	uint32_t consecutive_failures;
	bool paint_failed; /* set from inside the callback for this paint */
	bool disabled;	   /* tripped by MANGO_CANVAS_MAX_FAILURES */
} MangoCanvas;

/* Bind a canvas to an already created scene buffer. Does not take ownership
 * of the scene buffer. Safe to call once per canvas; call
 * mango_canvas_finish() before reinitialising. */
void mango_canvas_init(MangoCanvas *canvas,
					   struct wlr_scene_buffer *scene_buffer);

/* Install the paint callback. Passing NULL leaves the canvas inert: renders
 * become no-ops and nothing already on screen is disturbed. Changing the
 * callback dirties the canvas and clears any failure state. */
void mango_canvas_set_paint(MangoCanvas *canvas, MangoCanvasPaintFn paint_fn,
							void *user);

/* Repaint the whole surface on the next render. */
void mango_canvas_mark_dirty(MangoCanvas *canvas);

/*
 * Repaint on the next render, damaging only this rectangle. Coordinates are
 * logical, relative to the canvas origin. Rectangles accumulate; a
 * mango_canvas_mark_dirty() anywhere in between widens the damage back to the
 * whole surface, as does any change of size or scale.
 *
 * Returns false for a degenerate rectangle, which is not an error: nothing is
 * marked.
 */
bool mango_canvas_damage(MangoCanvas *canvas, int32_t x, int32_t y, int32_t w,
						 int32_t h);

/*
 * Would mango_canvas_render() run the paint callback for these arguments?
 *
 * The same test render() applies, so the two can never drift: a caller
 * enforcing a per-frame ceiling on script paint calls (FR-024) has to know
 * whether a render would cost one *before* spending it. Cheap and pure.
 */
bool mango_canvas_wants_render(const MangoCanvas *canvas, int32_t logical_width,
							   int32_t logical_height, float scale);

/*
 * Draw, if anything asked for it, and publish the result.
 *
 * Repaints when the canvas is dirty or when `logical_width`, `logical_height`
 * or `scale` differ from the last attempt. Returns true only when the
 * callback ran and its pixels reached the scene.
 *
 * A callback that fails - by calling mango_canvas_note_paint_failure(), or by
 * leaving the Cairo context in an error state - does not reach the scene at
 * all, so the last good pixels stay on screen (T069).
 */
bool mango_canvas_render(MangoCanvas *canvas, int32_t logical_width,
						 int32_t logical_height, float scale);

/* Report from inside a paint callback that this paint is not usable. The
 * pixels it drew are discarded and the previous frame stays on screen. */
void mango_canvas_note_paint_failure(MangoCanvas *canvas);

/* True once MANGO_CANVAS_MAX_FAILURES consecutive paints have failed. A
 * disabled canvas renders nothing until mango_canvas_set_paint() installs a
 * callback again. */
bool mango_canvas_is_disabled(const MangoCanvas *canvas);

/* The current epoch. A context captured during paint N is dead as soon as
 * this moves past N (data-model E-07). */
uint64_t mango_canvas_epoch(const MangoCanvas *canvas);

/* Drop the pixels and detach the buffer from the scene node, keeping the
 * callback. The next render allocates a fresh surface and repaints. */
void mango_canvas_reset(MangoCanvas *canvas);

/* Release everything this canvas owns. The borrowed scene buffer is left
 * alone; its owner destroys it. */
void mango_canvas_finish(MangoCanvas *canvas);

#endif // MANGO_DRAW_CANVAS_H
