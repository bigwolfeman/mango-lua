#!/usr/bin/env python3
"""Splice the decorations and the drag driver that the motion probe needs.

There is no Lua binding yet (T062-T069) and no pointer in the headless
backend, so a probe that wants to watch a decoration trail a window has to
attach one from C and drive the drag from C. This is the same shape as
tools/probe/deco-splice.py, which the canvas probes use; it is a separate file
because it wants different decorations and a different dispatch.

Every window gets two decorations, deliberately differing in exactly one
field so a single drag measures both halves of FR-023:

    trail   anchor=top     extent=24  standoff=4  #ff0000  stretch=none
    stretch anchor=bottom  extent=24  standoff=4  #00ff80  stretch=both

Both are DECO_BELOW, both span the window's width, and neither ever overlaps
the other, so the two colours can be counted independently in one capture.

Three dispatches are added:

    decodrag,N     shrink the focused window to a quarter of its size over N
                   steps with `grabc` set, which is the third motion-end path
                   from D-09 and the one no keybind can otherwise reach in a
                   headless session. The whole drag runs inside one dispatch,
                   so the frame loop only catches up afterwards: the fast drag.
    decodragstep   one step of a slow drag. Leaves `grabc` set, so the caller
                   paces the steps from the shell and the frame loop runs
                   normally between them. That is what lets a settle finish
                   mid-gesture, the case FR-023's "regardless of that gesture's
                   duration" is about.
    decodragend    clear `grabc` and resize once more, which is what the real
                   button release does: mango.c:2704 clears grabc, then
                   apply_window_snap() resizes.
    decostate,0    log the client's settle state and each decoration's placed
                   box, so a gate can read a position without a screenshot.
    decomove,0     move the focused floating window by a fixed offset through
                   the ordinary resize() path, which ends either at the
                   animation completion block or in the animations=0 branch
                   depending on the config.

Usage: settle-splice.py <repo root>

Exits non-zero, having written nothing, if any anchor is missing or appears
more than once.
"""
import pathlib
import sys

ANCHOR_INCLUDE = '#include "deco/settle.h"\n'

PAINT = ANCHOR_INCLUDE + '''
/* tools/probe/settle-splice.py: spliced in, reverted by the calling probe. */
static void probe_paint_trail(cairo_t *cr, int w, int h, void *user) {
\t(void)user;
\tcairo_set_source_rgba(cr, 1.0, 0.0, 0.0, 1.0); /* ff0000 */
\tcairo_rectangle(cr, 0, 0, w, h);
\tcairo_fill(cr);
}
static void probe_paint_stretch(cairo_t *cr, int w, int h, void *user) {
\t(void)user;
\tcairo_set_source_rgba(cr, 0.0, 1.0, 0.501960784, 1.0); /* 00ff80 */
\tcairo_rectangle(cr, 0, 0, w, h);
\tcairo_fill(cr);
}
'''

ANCHOR_MAP = "\tresize(c, c->geom, 0);\n\tprintstatus(IPC_WATCH_ARRANGGE);"

ATTACH = '''\tresize(c, c->geom, 0);
\t/* tools/probe/settle-splice.py: spliced in, reverted by the calling probe. */
\t{
\t\tDecorationSpec probe_trail = {.anchor = DECO_TOP,
\t\t\t\t\t\t\t\t\t  .layer = DECO_BELOW,
\t\t\t\t\t\t\t\t\t  .extent = 24,
\t\t\t\t\t\t\t\t\t  .standoff = 4,
\t\t\t\t\t\t\t\t\t  .stretch = STRETCH_NONE,
\t\t\t\t\t\t\t\t\t  .paint_fn = probe_paint_trail};
\t\tDecorationSpec probe_stretch = {.anchor = DECO_BOTTOM,
\t\t\t\t\t\t\t\t\t\t.layer = DECO_BELOW,
\t\t\t\t\t\t\t\t\t\t.extent = 24,
\t\t\t\t\t\t\t\t\t\t.standoff = 4,
\t\t\t\t\t\t\t\t\t\t.stretch = STRETCH_BOTH,
\t\t\t\t\t\t\t\t\t\t.paint_fn = probe_paint_stretch};
\t\tif (!decoration_attach(c, &probe_trail))
\t\t\twlr_log(WLR_ERROR, "settle-probe: trail attach failed");
\t\tif (!decoration_attach(c, &probe_stretch))
\t\t\twlr_log(WLR_ERROR, "settle-probe: stretch attach failed");
\t}
\tprintstatus(IPC_WATCH_ARRANGGE);'''

ANCHOR_DECL = "static void client_draw_border(Client *c, struct ivec2 offsets);\n"

DECL = (ANCHOR_DECL
        + "static void probe_deco_drag(const Arg *arg);\n"
        + "static void probe_deco_drag_step(const Arg *arg);\n"
        + "static void probe_deco_drag_end(const Arg *arg);\n"
        + "static void probe_deco_state(const Arg *arg);\n"
        + "static void probe_deco_move(const Arg *arg);\n")

ANCHOR_DISPATCH = '\t} else if (strcmp(func_name, "smartmovewin") == 0) {'

DISPATCH = '''\t} else if (strcmp(func_name, "decodrag") == 0) {
\t\t/* tools/probe/settle-splice.py */
\t\tfunc = probe_deco_drag;
\t\t(*arg).i = atoi(arg_value);
\t} else if (strcmp(func_name, "decodragstep") == 0) {
\t\t/* tools/probe/settle-splice.py */
\t\tfunc = probe_deco_drag_step;
\t} else if (strcmp(func_name, "decodragend") == 0) {
\t\t/* tools/probe/settle-splice.py */
\t\tfunc = probe_deco_drag_end;
\t} else if (strcmp(func_name, "decostate") == 0) {
\t\t/* tools/probe/settle-splice.py */
\t\tfunc = probe_deco_state;
\t} else if (strcmp(func_name, "decomove") == 0) {
\t\t/* tools/probe/settle-splice.py */
\t\tfunc = probe_deco_move;
\t\t(*arg).i = atoi(arg_value);
''' + ANCHOR_DISPATCH

# The bodies go beside the decoration include, where Decoration, resize(),
# grabc and selmon are all in scope.
BODIES = '''
/* tools/probe/settle-splice.py: drive the third motion-end path.
 *
 * A real drag is a pointer motion under CurResize, and the headless backend
 * has no pointer. What matters for D-09 is not the input device but the branch
 * `resize()` takes when c == grabc, so this sets grabc the way moveresize()
 * would and walks the geometry down in arg->i steps. Every step lands in that
 * branch, exactly as it would under a pointer.
 */
static void probe_deco_drag(const Arg *arg) {
\tif (!selmon || !selmon->sel) {
\t\twlr_log(WLR_ERROR, "settle-probe: drag with no focused client");
\t\treturn;
\t}
\tClient *c = selmon->sel;
\tint32_t steps = arg && arg->i > 0 ? arg->i : 20;

\tif (!c->isfloating)
\t\tsetfloating(c, 1);

\tstruct wlr_box from = c->geom;
\tstruct wlr_box to = from;
\tto.width = from.width / 4;
\tto.height = from.height / 4;

\tgrabc = c;
\twlr_log(WLR_DEBUG, "settle-probe: drag start %dx%d -> %dx%d in %d steps",
\t\t\tfrom.width, from.height, to.width, to.height, steps);
\tstruct wlr_box g = from;
\tfor (int32_t i = 1; i <= steps; i++) {
\t\tg = from;
\t\tg.width = from.width + (to.width - from.width) * i / steps;
\t\tg.height = from.height + (to.height - from.height) * i / steps;
\t\tresize(c, g, 1);
\t}

\t/* The button-release path (mango.c:2704) clears grabc and only then resizes,
\t * through apply_window_snap(). Model that, or the probe ends its drag in a
\t * state a pointer never produces. */
\tgrabc = NULL;
\tresize(c, g, 0);
\twlr_log(WLR_DEBUG, "settle-probe: drag end");
}

/* tools/probe/settle-splice.py: one step of a drag paced from the shell.
 *
 * grabc stays set on the way out, so the frame loop runs between steps exactly
 * as it does under a real pointer. A settle can therefore finish in the middle
 * of the gesture, which is the case that broke the per-gesture repaint cap. */
static struct wlr_box probe_drag_origin;
static void probe_deco_drag_step(const Arg *arg) {
\t(void)arg;
\tif (!selmon || !selmon->sel) {
\t\twlr_log(WLR_ERROR, "settle-probe: drag step with no focused client");
\t\treturn;
\t}
\tClient *c = selmon->sel;
\tif (!c->isfloating)
\t\tsetfloating(c, 1);
\tif (c != grabc) {
\t\tprobe_drag_origin = c->geom;
\t\tgrabc = c;
\t\twlr_log(WLR_DEBUG, "settle-probe: drag start %dx%d -> %dx%d paced",
\t\t\t\tprobe_drag_origin.width, probe_drag_origin.height,
\t\t\t\tprobe_drag_origin.width / 4, probe_drag_origin.height / 4);
\t}

\t/* Three eightieths of the original size per step: twenty steps land on a
\t * quarter, the same total shrink the one-shot drag does. Floored, so a long
\t * pace cannot invert the box. */
\tstruct wlr_box g = c->geom;
\tg.width = MANGO_MAX(probe_drag_origin.width / 4,
\t\t\t\t\t\tg.width - probe_drag_origin.width * 3 / 80);
\tg.height = MANGO_MAX(probe_drag_origin.height / 4,
\t\t\t\t\t\t g.height - probe_drag_origin.height * 3 / 80);
\tresize(c, g, 1);
}

/* tools/probe/settle-splice.py: the button release. */
static void probe_deco_drag_end(const Arg *arg) {
\t(void)arg;
\tClient *c = grabc;
\tif (!c) {
\t\twlr_log(WLR_ERROR, "settle-probe: drag end with no grab");
\t\treturn;
\t}
\tgrabc = NULL;
\tresize(c, c->geom, 0);
\twlr_log(WLR_DEBUG, "settle-probe: drag end");
}

/* tools/probe/settle-splice.py: an ordinary geometry change, through the path
 * every keybind uses. Ends at the animation completion block with animations
 * on, and in the animations=0 branch of client_apply_clip() with them off. */
static void probe_deco_move(const Arg *arg) {
\tif (!selmon || !selmon->sel) {
\t\twlr_log(WLR_ERROR, "settle-probe: move with no focused client");
\t\treturn;
\t}
\tClient *c = selmon->sel;
\tint32_t d = arg && arg->i ? arg->i : 200;
\tif (!c->isfloating)
\t\tsetfloating(c, 1);
\tstruct wlr_box g = c->geom;
\tg.x += d;
\tg.y += d;
\tresize(c, g, 0);
}

/* tools/probe/settle-splice.py: report, rather than infer, where things are.
 * Positions are in the client's scene-tree space, which is what
 * decoration_draw() writes. */
static void probe_deco_state(const Arg *arg) {
\t(void)arg;
\tClient *c;
\twl_list_for_each(c, &clients, link) {
\t\tif (!c->decorations.next)
\t\t\tcontinue;
\t\twlr_log(WLR_ERROR,
\t\t\t\t"settle-state: '%s' geom=%d,%d+%dx%d cur=%d,%d+%dx%d "
\t\t\t\t"running=%d waiting=%d",
\t\t\t\tclient_get_title(c), c->geom.x, c->geom.y, c->geom.width,
\t\t\t\tc->geom.height, c->animation.current.x, c->animation.current.y,
\t\t\t\tc->animation.current.width, c->animation.current.height,
\t\t\t\tc->settle.running ? 1 : 0, c->settle.waiting ? 1 : 0);
\t\tDecoration *d;
\t\twl_list_for_each(d, &c->decorations, link) {
\t\t\twlr_log(WLR_ERROR,
\t\t\t\t\t"settle-state:   %s deco placed=%d,%d+%dx%d "
\t\t\t\t\t"painted=%dx%d redraws=%u",
\t\t\t\t\tdeco_anchor_name(d->anchor), d->placed.x, d->placed.y,
\t\t\t\t\td->placed.width, d->placed.height, (int)d->last_paint_w,
\t\t\t\t\t(int)d->last_paint_h, d->redraws_this_gesture);
\t\t}
\t}
}
'''


FILES = {
    "src/mango.c": (
        (ANCHOR_INCLUDE, PAINT + BODIES),
        (ANCHOR_MAP, ATTACH),
        (ANCHOR_DECL, DECL),
    ),
    "src/config/parse_config.h": (
        (ANCHOR_DISPATCH, DISPATCH),
    ),
}


def main():
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    root = pathlib.Path(sys.argv[1])

    staged = {}
    for name, splices in FILES.items():
        path = root / name
        text = path.read_text()
        for old, new in splices:
            found = text.count(old)
            if found != 1:
                print("settle-splice: anchor missing or ambiguous (%d) in %s: %r"
                      % (found, name, old[:50]), file=sys.stderr)
                return 1
            text = text.replace(old, new, 1)
        staged[path] = text

    for path, text in staged.items():
        path.write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
