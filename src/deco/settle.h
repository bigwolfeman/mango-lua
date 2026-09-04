/* The decoration settle animation (data-model E-05, research D-07..D-09).
 *
 * WHAT IT IS FOR
 *
 * Decorations follow their window for free: they are children of the client's
 * scene tree and their box is recomputed every frame from the window box, so a
 * move, resize or tag animation carries them along with no script and no
 * repaint (FR-020). What that does not give you is a *finish*. The three code
 * paths that end a window's motion all snap the geometry, and two of them snap
 * it a long way in one frame: dragging as `grabc` and running with
 * `animations=0` both assign c->animation.current = c->geom outright.
 *
 * The settle is the transition over that snap. When motion ends, the window
 * takes its final box immediately and the decorations keep the box they had,
 * then ease into place over `duration` ms after holding for `delay` ms. It is
 * the difference between a decoration welded to the window and one that trails
 * it (FR-021, FR-022).
 *
 * WHY IT IS DRIVEN FROM client_draw_frame() AND NOT FROM client_apply_clip()
 *
 * client_apply_clip() is what runs the whole client_draw_* chain, and it sits
 * below `if (!c->need_output_flush) return ...` in client_draw_frame(). That
 * flag is cleared the instant motion ends, which is the instant a settle
 * starts, so a settle hung off client_apply_clip() would never tick once
 * (D-07). L2-CANVAS hit the same line with decoration_redraw().
 *
 * So client_settle_tick() runs *above* that gate, in both of the states
 * client_draw_frame() can be in, and raises need_output_flush itself while it
 * is running. Its result is OR-ed into the return value beside each of the two
 * client_apply_focus_opacity() calls, which is what keeps the frame pump alive
 * for the duration. Running above the gate rather than beside either call is
 * deliberate and is stronger than either placement alone: the interpolated box
 * is fresh before client_apply_clip() draws with it in the same frame, where a
 * tick placed after that call would be one frame stale.
 *
 * WHY THE DELAY GATES BEFORE THE EASING CALL
 *
 * find_animation_curve_at() binary-searches a baked 256-point table with `up`
 * starting at BAKED_POINTS_COUNT - 1, so index 0 is unreachable and the
 * function has no input that returns zero. Measured, not traced:
 *
 *     find_animation_curve_at(-1.0,  MOVE) = 0.011718170538
 *     find_animation_curve_at( 0.0,  MOVE) = 0.011718170538
 *
 * (tools/probe/curve-probe.c). Folding the delay into t would therefore start
 * every delayed transition 1.2% of the way in and hold it there, which reads as
 * a jump. client_settle_progress() returns SETTLE_WAITING and never reaches the
 * easing call while elapsed is below the delay (D-08).
 *
 * This file is #included into mango.c after deco/decoration.h, so it can reach
 * Decoration. decoration.h calls client_settle_window_box() through the forward
 * declaration in mango.c.
 */

#ifndef MANGO_DECO_SETTLE_H
#define MANGO_DECO_SETTLE_H

/* Returned by client_settle_progress() while inside the delay window. Any
 * value outside [0,1] would do; a named negative one keeps the call sites
 * from reading as a magic number. */
#define SETTLE_WAITING (-1.0)

/* One eased factor for a settle, or SETTLE_WAITING.
 *
 * `delay` and `duration` are passed rather than read from c->settle so a
 * decoration can shorten or lengthen its own share of the client's clock
 * without owning a second one. */
static double client_settle_progress(const Client *c, int32_t delay,
									 int32_t duration) {
	int64_t elapsed =
		(int64_t)get_now_in_ms() - (int64_t)c->settle.time_started;

	/* get_now_in_ms() truncates CLOCK_MONOTONIC to 32 bits, so it wraps after
	 * about 49.7 days of uptime. A settle armed just before the wrap sees a
	 * hugely negative elapsed, would sit in the delay window for another 49
	 * days, and would hold need_output_flush raised for every frame of it.
	 * Finishing instead loses one 500ms flourish once every seven weeks. */
	if (elapsed < 0)
		return 1.0;

	/* Gate the delay here, before the easing call. Never as a negative t. */
	if (elapsed < (int64_t)delay)
		return SETTLE_WAITING;

	if (duration <= 0)
		return 1.0;

	double linear = (double)(elapsed - (int64_t)delay) / (double)duration;
	if (linear >= 1.0)
		return 1.0;

	return find_animation_curve_at(linear, c->settle.curve);
}

/* Linear interpolation of a box, rounded the way the animation driver rounds:
 * truncation through the int32_t assignment, so a settle that lands on the
 * same numbers as client_animation_next_tick() produces the same pixels. */
static struct wlr_box settle_box_lerp(struct wlr_box a, struct wlr_box b,
									  double f) {
	return (struct wlr_box){
		.x = a.x + (int32_t)((b.x - a.x) * f),
		.y = a.y + (int32_t)((b.y - a.y) * f),
		.width = a.width + (int32_t)((b.width - a.width) * f),
		.height = a.height + (int32_t)((b.height - a.height) * f),
	};
}

/*
 * The window box one decoration should be placed against this frame.
 *
 * c->animation.current while nothing is settling, which is the existing
 * behaviour to the pixel. While a settle runs it is the interpolated box, held
 * at `initial` for the length of that decoration's delay.
 *
 * The clock belongs to the client and the shaping to the decoration. That is
 * what lets contracts/lua-api.md's per-decoration `settle` table work without a
 * second timer: two decorations on one window read the same time_started and
 * arrive at different places, one trailing further than the other.
 */
static struct wlr_box client_settle_window_box_for(Client *c,
												   const Decoration *d) {
	if (!c->settle.running)
		return c->animation.current;

	int32_t delay = c->settle.delay;
	int32_t duration = c->settle.duration;
	if (d && d->settle_override) {
		delay = CLAMP_INT(d->settle_delay, 0, 500);
		duration = CLAMP_INT(d->settle_duration, 0, 2000);
	}

	double f = client_settle_progress(c, delay, duration);
	if (f == SETTLE_WAITING)
		return c->settle.initial;

	return settle_box_lerp(c->settle.initial, c->settle.target, f);
}

/* The client-level box: what the settle interpolates before any decoration
 * shortens or lengthens its own share of it. This is the value a re-arm
 * restarts from (E-05). */
static struct wlr_box client_settle_window_box(Client *c) {
	return client_settle_window_box_for(c, NULL);
}

/* True while any decoration on this client still has interpolating left to do.
 * A per-decoration override can outlast the client's own delay+duration, so the
 * animation is finished only when the longest of them is. */
static bool client_settle_still_running(Client *c) {
	int64_t elapsed =
		(int64_t)get_now_in_ms() - (int64_t)c->settle.time_started;
	if (elapsed < 0)
		return false; /* clock wrap; see client_settle_progress() */
	int64_t span = (int64_t)c->settle.delay + c->settle.duration;

	Decoration *d;
	wl_list_for_each(d, &c->decorations, link) {
		if (!d->settle_override)
			continue;
		int64_t s = (int64_t)CLAMP_INT(d->settle_delay, 0, 500) +
					CLAMP_INT(d->settle_duration, 0, 2000);
		if (s > span)
			span = s;
	}

	return elapsed < span;
}

/*
 * Arm the settle: motion has just ended, or has just taken another step of a
 * drag.
 *
 * `initial` is where the decorations are *now*, not where the window was
 * before, which is what E-05 means by restarting a mid-settle animation from
 * the current interpolated value. Re-arming mid-drag is therefore not a
 * restart artifact but the mechanism: each drag step leaves the decorations
 * one step behind, and the last step's clock is the one that runs out.
 *
 * `why` names the call site for the instrumented log line, so a gate can tell
 * the three paths apart instead of inferring which one ran.
 *
 * Does nothing when the two boxes already agree. Arming there would raise
 * need_output_flush every frame for the length of the duration to interpolate
 * between a box and itself, which is a repaint loop with no pixels to show for
 * it.
 */
static void client_settle_arm(Client *c, const char *why) {
	if (!c || c->iskilling)
		return;
	/* decorations.next is NULL on a client that never reached mapnotify(), so
	 * wl_list_empty() cannot be asked first. Nothing to trail either way. */
	if (!c->decorations.next || wl_list_empty(&c->decorations))
		return;

	/* Not client_settle_window_box(): by the time any of the three callers
	 * runs, c->animation.current has already been assigned c->geom, so that
	 * would read the destination as the origin and interpolate a box to
	 * itself. placed_against is what the decorations were last drawn at. */
	if (!c->settle.placed_against_valid)
		return; /* never drawn: there is no "where they are" yet */

	struct wlr_box initial = c->settle.placed_against;
	struct wlr_box target = c->animation.current;

	/* Two reasons to run. The obvious one is that the box moved, so the
	 * decorations have somewhere to travel to. The other is FR-021: a
	 * decoration whose pixels were left stretched by the drift threshold, the
	 * per-gesture cap or the paint budget is owed a repaint at its true size,
	 * and the end of the settle is what spends it. With animations on, the
	 * geometry has already eased all the way to the target and only the second
	 * reason applies. */
	bool moves = !wlr_box_equal(&initial, &target);
	bool stale = false;
	Decoration *sd;
	wl_list_for_each(sd, &c->decorations, link) {
		/* settle_finished means a forced repaint is already owed and will be
		 * spent by client_draw_decorations() later in this same frame, so the
		 * pixels are stale only until then. Counting it here armed a second,
		 * pointless settle immediately after every first one - measured, and
		 * it cost a full duration of frames to repaint nothing. */
		if (sd->paint_stale && !sd->settle_finished) {
			stale = true;
			break;
		}
	}

	/*
	 * This box has already been armed for. Do not restart the clock.
	 *
	 * The guard is load-bearing, not defensive, and it took two measured
	 * failures to get right. The animations=0 caller sits inside
	 * client_apply_clip(), which runs on every frame that has
	 * need_output_flush raised - and a running settle raises it itself.
	 *
	 *   Without the `running` half: each frame re-armed from the current
	 *   interpolated position toward the same target, so the decorations
	 *   approached it asymptotically and the settle never finished. Measured
	 *   at roughly 60 arm lines a second, all naming the same target.
	 *
	 *   Without the second half: the frame that finishes a settle arms one
	 *   more time. The arm runs before client_draw_decorations() has refreshed
	 *   placed_against, so `initial` is the second-to-last interpolated box and
	 *   `moves` is true over a one-pixel residue. Measured: a whole extra
	 *   duration of frames to travel 1px.
	 *
	 * A decoration still owed a repaint is the exception, because that debt is
	 * what the end of a settle pays and refusing to arm would leave it
	 * stretched for good.
	 *
	 * E-05's "a new motion beginning mid-settle restarts from the current
	 * interpolated value" is about a new *destination*. Same destination, same
	 * motion.
	 */
	if (c->settle.target_valid && wlr_box_equal(&c->settle.target, &target) &&
		(c->settle.running || !stale))
		return;

	if (!moves && !stale) {
		c->settle.running = false;
		c->settle.waiting = false;
		return;
	}

	c->settle.initial = initial;
	c->settle.target = target;
	c->settle.target_valid = true;
	c->settle.delay = config.deco_settle_delay;
	c->settle.duration = config.deco_settle_duration;
	c->settle.curve = DECOSETTLE;
	c->settle.time_started = get_now_in_ms();
	c->settle.waiting = c->settle.delay > 0;
	c->settle.running = true;

	/* Which of the three motion-end paths fired, named rather than inferred.
	 * D-09 exists because two of them are easy to forget, and a gate that
	 * counts these lines can tell one from another. */
	wlr_log(WLR_DEBUG,
			"deco-settle: armed via %s on '%s' from %d,%d %dx%d to %d,%d %dx%d "
			"delay=%d duration=%d moves=%d stale=%d",
			why, client_get_title(c), initial.x, initial.y, initial.width,
			initial.height, target.x, target.y, target.width, target.height,
			c->settle.delay, c->settle.duration, moves ? 1 : 0, stale ? 1 : 0);
}

/*
 * Advance the settle by one frame. Returns true while it is still running,
 * which client_draw_frame() OR-s into need_more_frames.
 *
 * Raising need_output_flush is what actually moves anything: the decorations
 * are placed by client_draw_decorations(), which only runs from the draw chain
 * below that gate.
 */
/* End of gesture: hand every decoration the one repaint the drift threshold and
 * the per-gesture cap have been refusing. decoration_draw() spends it, resets
 * the cap, and clears the flag. */
static void client_settle_close_gesture(Client *c) {
	Decoration *d;
	wl_list_for_each(d, &c->decorations, link) { d->settle_finished = true; }
}

static bool client_apply_decoration_settle(Client *c) {
	if (!c)
		return false;

	/*
	 * A drag is ONE gesture however many resize() calls it is made of.
	 *
	 * Each drag step arms a settle, and on an unloaded machine the steps
	 * arrive faster than the settle finishes, so the settle simply never
	 * completes until the drag stops. Under load they do not: settles complete
	 * between steps, each completion closed a gesture, and the cap started
	 * again from zero. Measured under a loaded gate run: 8 repaints across one
	 * 60-step drag against the cap of 5, where the same drag on an idle machine
	 * gives 4. FR-023 says five "regardless of that gesture's duration", and a
	 * slow drag is exactly the case the cap exists for.
	 *
	 * So while this client is the drag target, a completing settle stops
	 * running but does not close the gesture. The gesture closes on the falling
	 * edge of the grab, below, or at the next settle completion once the grab
	 * is gone - whichever comes first. In the real compositor both happen: the
	 * button-release path at mango.c:2704 clears grabc and then calls
	 * apply_window_snap(), which resizes and arms one last time.
	 */
	bool grabbed = (c == grabc);
	bool grab_released = c->settle.was_grabbed && !grabbed;
	c->settle.was_grabbed = grabbed;

	if (grab_released && !c->iskilling && c->decorations.next &&
		!wl_list_empty(&c->decorations)) {
		client_settle_close_gesture(c);
		c->need_output_flush = true;
	}

	if (!c->settle.running)
		return false;

	if (c->iskilling || !c->decorations.next ||
		wl_list_empty(&c->decorations)) {
		/* Nothing to trail. Drop the animation rather than burn frames on an
		 * interpolation nobody reads. */
		c->settle.running = false;
		c->settle.waiting = false;
		return false;
	}

	c->settle.waiting =
		client_settle_progress(c, c->settle.delay, c->settle.duration) ==
		SETTLE_WAITING;

	if (!client_settle_still_running(c)) {
		c->settle.running = false;
		c->settle.waiting = false;
		/* Mid-drag this is the end of one step, not the end of the gesture; see
		 * the note above. Otherwise the gesture is over, and whatever the drift
		 * threshold and the cap refused during it, the decoration gets its
		 * correct pixels on this frame. */
		if (!grabbed)
			client_settle_close_gesture(c);
	}

	/* Raised whether or not this was the last frame: the last one still has to
	 * reach client_apply_clip(), which is where the closing repaint happens. */
	c->need_output_flush = true;
	return true;
}

#endif // MANGO_DECO_SETTLE_H
