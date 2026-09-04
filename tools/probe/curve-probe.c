/* T082: does find_animation_curve_at() return a positive value for negative t?
 *
 * The decoration settle delay hangs on this. If a negative elapsed fraction
 * eased to 0 the delay could be folded into the progress value; if it eases to
 * a small positive number instead, the delay must gate before the easing call
 * or every delayed transition starts with a visible jump.
 *
 * The two functions under test are spliced out of src/animation/common.h at
 * build time, byte for byte, by tools/probe/build-curve-probe.sh. This probe
 * exercises the shipped code, not a re-implementation of it.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define BAKED_POINTS_COUNT 256

struct dvec2 {
	double x, y;
};

enum { MOVE, OPEN, TAG, CLOSE, FOCUS, OPAFADEIN, OPAFADEOUT, DECOSETTLE };

/* Only the fields the spliced code reads. Defaults copied from
 * src/config/parse_config.h:4198 and its siblings. */
static struct {
	double animation_curve_move[4];
	double animation_curve_open[4];
	double animation_curve_tag[4];
	double animation_curve_close[4];
	double animation_curve_focus[4];
	double animation_curve_opafadein[4];
	double animation_curve_opafadeout[4];
	double deco_settle_curve[4];
} config;

static struct dvec2 *baked_points_move, *baked_points_open, *baked_points_tag,
	*baked_points_close, *baked_points_focus, *baked_points_opafadein,
	*baked_points_opafadeout, *baked_points_decosettle;

#include "curve-spliced.inc"

int main(void) {
	double def[4] = {0.46, 1.0, 0.29, 0.99};
	for (int i = 0; i < 4; i++) {
		config.animation_curve_move[i] = def[i];
		config.animation_curve_open[i] = def[i];
		config.animation_curve_tag[i] = def[i];
		config.animation_curve_close[i] = def[i];
		config.animation_curve_focus[i] = def[i];
		config.animation_curve_opafadein[i] = def[i];
		config.animation_curve_opafadeout[i] = def[i];
		config.deco_settle_curve[i] = def[i];
	}
	init_baked_points();

	printf("baked_points_move[0] = (%.10f, %.10f)\n", baked_points_move[0].x,
		   baked_points_move[0].y);
	printf("baked_points_move[1] = (%.10f, %.10f)\n", baked_points_move[1].x,
		   baked_points_move[1].y);

	const double ts[] = {-1.0, -0.5, -0.01, -1e-9, 0.0, 1e-9, 0.5, 1.0, 2.0};
	int fail = 0;
	for (size_t i = 0; i < sizeof(ts) / sizeof(ts[0]); i++) {
		double y = find_animation_curve_at(ts[i], MOVE);
		printf("find_animation_curve_at(%12.9f, MOVE) = %.12f\n", ts[i], y);
		if (ts[i] < 0.0 && y == 0.0)
			fail = 1;
	}

	double neg = find_animation_curve_at(-1.0, MOVE);
	if (neg > 0.0)
		printf("RESULT: negative t yields POSITIVE %.12f "
			   "(delay must gate before easing)\n", neg);
	else
		printf("RESULT: negative t yields %.12f — NOT positive\n", neg);
	return fail;
}
