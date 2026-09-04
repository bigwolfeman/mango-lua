/* on_client_resize: the throttled geometry-settled event (T092, FR-027).
 *
 * WHAT IT IS FOR
 *
 * contracts/lua-api.md §2: `mango.on("on_client_resize", function(client) end)`
 * fires once a client's geometry has stopped changing, never while it is still
 * changing. FR-028 is the reason it exists at all - a script that restyles a
 * border in response to a window's new size needs to be told the size is new.
 *
 * WHY IT IS THROTTLED IN C AND NOT IN LUA
 *
 * The obvious place to fire it is wherever geometry is assigned, and that is
 * wrong twice over. Motion assigns geometry every frame, so a 60-step drag at
 * 144 Hz would deliver hundreds of calls for one gesture, and the first plugin
 * doing real work in the handler would take the frame rate down with it. A
 * throttle written in Lua cannot fix that: the cost is in crossing into Lua,
 * which has already happened by the time a Lua-side rate limiter runs.
 *
 * So this file holds the event back on two independent grounds:
 *
 *   1. Structurally, one event per gesture. The geometry has to have *stopped*:
 *      no animation running, not the drag target, and no decoration settle in
 *      flight. Every frame of the motion sets `owed`; only the frame after it
 *      ends clears it. This is contracts/lua-api.md §2's "cannot be called more
 *      than once per settle regardless of how many frames the motion spanned".
 *
 *   2. A floor of CLIENT_RESIZE_NOTIFY_FLOOR_MS between two events on one
 *      client, which bounds the case structure alone does not: a held keybind
 *      repeating `movewin` with animations off makes every repeat its own
 *      completed gesture. Held back, never dropped - `owed` stays set and the
 *      event goes out on the first frame past the floor, carrying the geometry
 *      it ended up with rather than the one it had when the floor started.
 *
 * WHY IT IS QUEUED RATHER THAN FIRED HERE
 *
 * This runs from client_draw_frame(), which mango.c reaches through
 * `wl_list_for_each(c, &clients, link)` - not the _safe variant. Calling into
 * Lua from inside that loop is the hazard lua_in_paint exists for (T068), and
 * raising lua_in_paint around the call would be safe and useless: that guard
 * refuses the seventeen mutators, and a handler that cannot call
 * mango.set_config cannot do the FR-028 job the event is for.
 *
 * The event is therefore queued here and flushed by lua_flush_client_resize()
 * after the loop has finished. The queue holds Lua client *handles*, not
 * pointers: a handler that destroys some other queued client leaves a handle
 * that no longer resolves, and the entry is dropped instead of dereferenced.
 * Iterating _safe would not have covered that - _safe protects the cursor, not
 * the rest of the list.
 *
 * This file is #included into mango.c after deco/settle.h and before
 * animation/client.h, which is what calls the tick.
 */

#ifndef MANGO_CLIENT_RESIZE_NOTIFY_H
#define MANGO_CLIENT_RESIZE_NOTIFY_H

/* Two events on one client per this many milliseconds, at most. 100 puts the
 * ceiling at 10 per second per window, which is below the 25-30/s a held
 * keybind reaches and far below a 144 Hz frame loop. */
#define CLIENT_RESIZE_NOTIFY_FLOOR_MS 100

#ifdef LUA_PLUGIN
/* Both defined in lua_plugin.h, a later include in this same translation unit,
 * the same way mango.c forward-declares lua_ipc_dispatch() for ipc/ipc.h. */
static bool lua_wants_client_resize(void);
static bool lua_queue_client_resize(Client *c);
#endif

/*
 * One frame of the tracker. Returns true while an event is owed but not yet
 * sendable, which client_draw_frame() OR-s into its return value so the frame
 * pump keeps running until the floor has passed. Without that a window that
 * stops moving inside the floor window would sit on an undelivered event until
 * something unrelated asked for the next frame.
 */
static bool client_resize_notify_tick(Client *c) {
	if (!c || c->iskilling)
		return false;

	/*
	 * Nobody is listening: do nothing at all, not even the bookkeeping.
	 *
	 * This is the difference between a feature that costs nothing when unused
	 * and one that does not. Without it, two geometry changes inside the floor
	 * make the tick return true and keep the frame pump running for the rest of
	 * the 100ms - on a compositor with no Lua script at all. It also keeps the
	 * Gate 0 pixel baseline honest: a scenario with no init.lua takes exactly
	 * the path it took before this file existed.
	 *
	 * `valid` is deliberately left false while unwatched, so the first frame
	 * after a script registers a handler adopts the current box rather than
	 * reporting a resize the script was not there for.
	 */
#ifdef LUA_PLUGIN
	if (!lua_wants_client_resize())
		return false;
#else
	return false;
#endif

	struct wlr_box g = c->geom;

	if (!c->resize_notify.valid) {
		/* First sight of this client. Adopting the box rather than firing is
		 * deliberate: a map is on_client_map's event, not a resize, and every
		 * window would otherwise deliver one of each at startup. */
		c->resize_notify.last = g;
		c->resize_notify.valid = true;
		return false;
	}

	if (!wlr_box_equal(&c->resize_notify.last, &g)) {
		c->resize_notify.last = g;
		c->resize_notify.owed = true;
	}

	if (!c->resize_notify.owed)
		return false;

	/* Still in motion. Nothing to report yet, and no frame to ask for: the
	 * thing that is moving the window is already driving the frame loop. */
	if ((config.animations && c->animation.running) || c == grabc ||
		c->settle.running)
		return false;

	uint32_t now = get_now_in_ms();
	if (c->resize_notify.fired_once) {
		/* Unsigned subtraction, so the 49.7-day wrap of get_now_in_ms()
		 * measures the real interval across it rather than a 49-day one. */
		uint32_t since = now - c->resize_notify.fired_ms;
		if (since < CLIENT_RESIZE_NOTIFY_FLOOR_MS)
			return true; /* held back, not dropped */
	}

#ifdef LUA_PLUGIN
	/* Commit the bookkeeping only if the event was actually taken. The queue is
	 * bounded and a client handle can fail to allocate, and both of those are
	 * reachable on a tag switch that settles a hundred windows in one frame.
	 * Clearing `owed` first would turn a full queue into a lost event; leaving
	 * it set makes the next frame try again. This does NOT return true: the
	 * queue is full because the frame is busy, and asking for more frames is
	 * the wrong answer to that. Frames keep coming while windows move.
	 */
	if (!lua_queue_client_resize(c))
		return false;
#endif

	c->resize_notify.owed = false;
	c->resize_notify.fired_ms = now;
	c->resize_notify.fired_once = true;
	return false;
}

#endif // MANGO_CLIENT_RESIZE_NOTIFY_H
