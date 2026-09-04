#!/usr/bin/env python3
"""Splice a C-driven decoration into mapnotify, for probes that need one.

There is no Lua binding yet (T062-T069), so any probe that wants a decoration
on screen has to attach one from C. Two probes need exactly the same one, so
the splice lives here rather than in either of them:

    tools/probe/deco-canvas.sh     what it draws and where
    tools/probe/deco-lifetime.sh   what it frees, under ASan

Every window gets two decorations:

    below   anchor=top      extent=24  standoff=4    #ff0000  layer=below
    hidden  anchor=overlay             standoff=-40  #ff007f  layer=below
    above   anchor=overlay             standoff=-40  #00ff80  layer=above

`hidden` and `above` occupy exactly the same rectangle and differ only in
their layer, which is what turns "the trees straddle scene_surface" into a
measurement: `above` covers the window's content, `hidden` is covered by it.

It edits src/mango.c and src/config/parse_config.h. The caller backs up both.

It also adds a `decoprobe` dispatch. `mmsg dispatch decoprobe,0` runs the
compositor's own hit test at the centre of the focused window and logs what it
found, which is how a probe measures rather than argues that an overlay
decoration lying over a window does not swallow the pointer.

Usage: deco-splice.py <repo root>

Exits non-zero, having written nothing, if any anchor is missing or appears
more than once. The caller restores the file from its own backup.
"""
import pathlib
import sys

ANCHOR_INCLUDE = '#include "deco/decoration.h"\n'

PAINT = ANCHOR_INCLUDE + '''
/* tools/probe/deco-splice.py: spliced in, reverted by the calling probe. */
static int probe_below_alt;
static void probe_paint_below(cairo_t *cr, int w, int h, void *user) {
\t(void)user;
\tif (probe_below_alt)
\t\tcairo_set_source_rgba(cr, 1.0, 0.549019608, 0.0, 1.0); /* ff8c00 */
\telse
\t\tcairo_set_source_rgba(cr, 1.0, 0.0, 0.0, 1.0); /* ff0000 */
\tcairo_rectangle(cr, 0, 0, w, h);
\tcairo_fill(cr);
}
static void probe_paint_above(cairo_t *cr, int w, int h, void *user) {
\t(void)user;
\tcairo_set_source_rgba(cr, 0.0, 1.0, 0.501960784, 1.0);
\tcairo_rectangle(cr, 0, 0, w, h);
\tcairo_fill(cr);
}
static void probe_paint_hidden(cairo_t *cr, int w, int h, void *user) {
\t(void)user;
\tcairo_set_source_rgba(cr, 1.0, 0.0, 0.498039216, 1.0);
\tcairo_rectangle(cr, 0, 0, w, h);
\tcairo_fill(cr);
}
'''

ANCHOR_MAP = "\tresize(c, c->geom, 0);\n\tprintstatus(IPC_WATCH_ARRANGGE);"

ATTACH = '''\tresize(c, c->geom, 0);
\t/* tools/probe/deco-splice.py: spliced in, reverted by the calling probe. */
\t{
\t\tDecorationSpec probe_below = {.anchor = DECO_TOP,
\t\t\t\t\t\t\t\t\t  .layer = DECO_BELOW,
\t\t\t\t\t\t\t\t\t  .extent = 24,
\t\t\t\t\t\t\t\t\t  .standoff = 4,
\t\t\t\t\t\t\t\t\t  .paint_fn = probe_paint_below};
\t\tDecorationSpec probe_above = {.anchor = DECO_OVERLAY,
\t\t\t\t\t\t\t\t\t  .layer = DECO_ABOVE,
\t\t\t\t\t\t\t\t\t  .extent = 1,
\t\t\t\t\t\t\t\t\t  .standoff = -40,
\t\t\t\t\t\t\t\t\t  .paint_fn = probe_paint_above};
\t\tDecorationSpec probe_hidden = {.anchor = DECO_OVERLAY,
\t\t\t\t\t\t\t\t\t   .layer = DECO_BELOW,
\t\t\t\t\t\t\t\t\t   .extent = 1,
\t\t\t\t\t\t\t\t\t   .standoff = -40,
\t\t\t\t\t\t\t\t\t   .paint_fn = probe_paint_hidden};
\t\tif (!decoration_attach(c, &probe_below))
\t\t\twlr_log(WLR_ERROR, "deco-probe: below attach failed");
\t\tif (!decoration_attach(c, &probe_hidden))
\t\t\twlr_log(WLR_ERROR, "deco-probe: hidden attach failed");
\t\tif (!decoration_attach(c, &probe_above))
\t\t\twlr_log(WLR_ERROR, "deco-probe: above attach failed");
\t}
\tprintstatus(IPC_WATCH_ARRANGGE);'''

# The hit test needs three more splices: a forward declaration early enough for
# parse_func_name() to name it, the dispatch branch, and the body, which goes
# beside the decoration include where selmon and xytonode are both in scope.
ANCHOR_DECL = "static void client_draw_border(Client *c, struct ivec2 offsets);\n"

DECL = (ANCHOR_DECL + "static void probe_hit_test(const Arg *arg);\n"
        + "static void probe_flip(const Arg *arg);\n")

ANCHOR_DISPATCH = '\t} else if (strcmp(func_name, "smartmovewin") == 0) {'

DISPATCH = '''\t} else if (strcmp(func_name, "decoprobe") == 0) {
\t\t/* tools/probe/deco-splice.py */
\t\tfunc = probe_hit_test;
\t} else if (strcmp(func_name, "decoflip") == 0) {
\t\t/* tools/probe/deco-splice.py */
\t\tfunc = probe_flip;
\t\t(*arg).i = atoi(arg_value);
''' + ANCHOR_DISPATCH

HIT_TEST = '''
/* tools/probe/deco-splice.py: what does the compositor's own hit test find at
 * the centre of the focused window, with an overlay decoration lying over it?
 * "surface=yes client=same" means the decoration refused input and the click
 * reached the window. "surface=no" means it did not. */
static void probe_hit_test(const Arg *arg) {
\t(void)arg;
\tif (!selmon || !selmon->sel) {
\t\twlr_log(WLR_ERROR, "deco-probe: hit-test no focused client");
\t\treturn;
\t}
\tClient *pc = selmon->sel;
\tdouble px = pc->animation.current.x + pc->animation.current.width / 2.0;
\tdouble py = pc->animation.current.y + pc->animation.current.height / 2.0;
\tstruct wlr_surface *ps = NULL;
\tClient *phit = NULL;
\txytonode(px, py, &ps, &phit, NULL, NULL, NULL, NULL);
\twlr_log(WLR_ERROR, "deco-probe: hit-test at %.0f,%.0f surface=%s client=%s",
\t\t\tpx, py, ps ? "yes" : "no",
\t\t\tphit == pc ? "same" : (phit ? "other" : "none"));
}

/* tools/probe/deco-splice.py: swap the below decoration's colour, and with
 * arg->i also call decoration_redraw() on every decoration. Running it both
 * ways is what separates "canvases repaint when dirtied" from "canvases
 * repaint every frame anyway", which is the whole claim of T048. */
static void probe_flip(const Arg *arg) {
\tprobe_below_alt = !probe_below_alt;
\tif (!arg || !arg->i)
\t\treturn;
\tClient *pc;
\twl_list_for_each(pc, &clients, link) {
\t\tDecoration *pd;
\t\tif (!pc->decorations.next)
\t\t\tcontinue;
\t\twl_list_for_each(pd, &pc->decorations, link) {
\t\t\tdecoration_redraw(pd);
\t\t}
\t}
}
'''


FILES = {
    "src/mango.c": (
        (ANCHOR_INCLUDE, PAINT + HIT_TEST),
        (ANCHOR_MAP, ATTACH),
        (ANCHOR_DECL, DECL),
    ),
    # parse_func_name() lives here, not in mango.c.
    "src/config/parse_config.h": (
        (ANCHOR_DISPATCH, DISPATCH),
    ),
}


def main():
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    root = pathlib.Path(sys.argv[1])

    # Every file is checked before any file is written, so a stale anchor
    # leaves a clean tree rather than half a splice.
    staged = {}
    for name, splices in FILES.items():
        path = root / name
        text = path.read_text()
        for old, new in splices:
            found = text.count(old)
            if found != 1:
                print("deco-splice: anchor missing or ambiguous (%d) in %s: %r"
                      % (found, name, old[:50]), file=sys.stderr)
                return 1
            text = text.replace(old, new, 1)
        staged[path] = text

    for path, text in staged.items():
        path.write_text(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
