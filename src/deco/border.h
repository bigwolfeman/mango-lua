/* Per-state border widths, the transparent reserved band, and the corner rule.
 *
 * config_border_reserved() in config/parse_config.h answers "how much space
 * does a window give up to its border". That answer must not depend on focus:
 * it is the maximum across all three states, which is what makes FR-004 and
 * SC-002 hold: moving focus cannot reflow a window. This file answers the
 * other half, "how much of that space is painted right now", which does
 * depend on state. The difference between the two is a transparent band on
 * the outside of the ring, so the ring always hugs the client's content.
 *
 * See specs/001-scriptable-decorations/contracts/config-keys.md section 1. */

enum border_state {
	BORDER_STATE_NORMAL,
	BORDER_STATE_FOCUS,
	BORDER_STATE_URGENT,
};

/* Which of the three width sets a client draws with.
 *
 * This mirrors get_border_color() in fetch/client.h branch for branch, so a
 * width and a colour can never disagree about what state a window is in.
 * get_border_color() has four further branches, for scratchpad, global,
 * overlay and maximised windows. Every one of them also requires
 * c == selmon->sel, so
 * they all land on the focused width and need no case here. */
static inline enum border_state client_border_state(Client *c) {
	if (!c || !selmon || c->mon != selmon)
		return BORDER_STATE_NORMAL;
	if (c->isurgent)
		return BORDER_STATE_URGENT;
	if (c == selmon->sel)
		return BORDER_STATE_FOCUS;
	return BORDER_STATE_NORMAL;
}

static inline struct client_bw
config_border_state_width(enum border_state state) {
	switch (state) {
	case BORDER_STATE_FOCUS:
		return config.focusborderpx;
	case BORDER_STATE_URGENT:
		return config.urgentborderpx;
	case BORDER_STATE_NORMAL:
	default:
		return config.borderpx;
	}
}

/* Width painted per edge for this client, right now.
 *
 * Clamped against c->bw rather than read straight from the config, because
 * c->bw is where every "this window has no border at all" decision has
 * already landed: isnoborder, the smartgaps fake_no_border case, and the
 * overview card. Clamping keeps those decisions in one place and guarantees
 * drawn <= reserved, which every subtraction below depends on. */
static inline struct client_bw client_border_drawn(Client *c) {
	struct client_bw reserved = c ? c->bw : client_bw_uniform(0);
	struct client_bw state = config_border_state_width(client_border_state(c));
	return (struct client_bw){
		.top = MANGO_MIN(state.top, reserved.top),
		.right = MANGO_MIN(state.right, reserved.right),
		.bottom = MANGO_MIN(state.bottom, reserved.bottom),
		.left = MANGO_MIN(state.left, reserved.left),
	};
}

/* A corner is rounded only where its two adjoining edges are painted at the
 * same width; where they differ it renders as a square mitre. Equal includes
 * equal at zero, so a borderless window keeps the rounded content it has
 * today, and a uniform width rounds all four corners exactly as before.
 *
 * Callers compose this with the monitor-edge suppression in
 * set_client_corner_location(), which squares a corner whose window hangs
 * past a screen edge by at least border_radius, whatever this returns. */
static inline struct fx_corner_radii border_corner_radii(struct client_bw drawn,
														 int32_t radius) {
	return corner_radii_new(drawn.top == drawn.left ? radius : 0,
							drawn.top == drawn.right ? radius : 0,
							drawn.bottom == drawn.right ? radius : 0,
							drawn.bottom == drawn.left ? radius : 0);
}

static inline bool client_bw_eq(struct client_bw a, struct client_bw b) {
	return a.top == b.top && a.right == b.right && a.bottom == b.bottom &&
		   a.left == b.left;
}

/* True when the border on screen was laid out for a state the client is no
 * longer in. Only the drawn width varies with state, and a state change marks
 * nothing dirty by itself, so this is what turns a focus or urgency change
 * into a repaint. */
static inline bool client_border_needs_relayout(Client *c) {
	return c && !client_bw_eq(client_border_drawn(c), c->drawn_bw);
}

/* The painted ring, in coordinates local to the client's scene node. */
struct border_band {
	struct client_bw drawn; /* painted thickness, per edge */
	struct client_bw gap;	/* reserved minus drawn: transparent, per edge */
	int32_t width, height;	/* outer size of the ring, before edge trimming */
	struct ivec2 trim;		/* off-screen amount, from the ring's own edges */
};

/* Fold the reserved widths, the drawn widths and the off-screen offsets into
 * one description of the ring.
 *
 * `offsets` counts how far the client hangs past each monitor edge, in the
 * order compute_edge_offsets() fills it: x left, y top, width right, height
 * bottom. Those pixels are eaten by the transparent band before they eat any
 * of the ring, which is why trim measures from the ring and not the client.
 *
 * With drawn == reserved every field reduces to the plain client geometry:
 * gap is zero, width and height are geom's, and trim is offsets. That is the
 * case every pre-existing config takes, and it is why SC-003 still holds. */
static inline struct border_band
client_border_band(Client *c, struct ivec2 offsets, struct wlr_box geom) {
	struct client_bw reserved = c ? c->bw : client_bw_uniform(0);
	struct client_bw drawn = client_border_drawn(c);
	struct border_band band = {
		.drawn = drawn,
		.gap = {.top = reserved.top - drawn.top,
				.right = reserved.right - drawn.right,
				.bottom = reserved.bottom - drawn.bottom,
				.left = reserved.left - drawn.left},
	};

	band.width = GEZERO(geom.width - band.gap.left - band.gap.right);
	band.height = GEZERO(geom.height - band.gap.top - band.gap.bottom);
	band.trim = (struct ivec2){
		.x = GEZERO(offsets.x - band.gap.left),
		.y = GEZERO(offsets.y - band.gap.top),
		.width = GEZERO(offsets.width - band.gap.right),
		.height = GEZERO(offsets.height - band.gap.bottom),
	};
	return band;
}
