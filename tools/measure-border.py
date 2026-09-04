#!/usr/bin/env python3
"""Measure drawn border widths and content origin from a compositor capture.

Turns the border phase gates into numbers instead of eyeballed screenshots.
Given a capture and the border colour a window was drawn with, it reports the
drawn width of each edge, the content bounding box, and whether each corner is
rounded or a square mitre.

    tools/measure-border.py shot.png --color ff0000
    top=3 right=3 bottom=3 left=3 content=3,3 size=1274x714 corners=square,square,square,square

Exit status is 0 when a window was found, 1 when none was, so it composes
directly into a gate CHECK line.
"""
import argparse
import sys

from PIL import Image


def parse_color(s):
    s = s.removeprefix("#").removeprefix("0x").removeprefix("0X")
    if len(s) == 8:  # RGBA, drop alpha
        s = s[:6]
    if len(s) != 6:
        raise ValueError(f"colour must be RRGGBB or RRGGBBAA, got {s!r}")
    return tuple(int(s[i:i + 2], 16) for i in (0, 2, 4))


def near(p, c, tol):
    return abs(p[0] - c[0]) <= tol and abs(p[1] - c[1]) <= tol and abs(p[2] - c[2]) <= tol


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("image")
    ap.add_argument("--color", required=True, help="border colour, RRGGBB or RRGGBBAA")
    ap.add_argument("--tol", type=int, default=8, help="per-channel tolerance")
    ap.add_argument("--radius", type=int, default=0,
                    help="expected corner radius; reported against measured")
    ap.add_argument("--box", metavar="X,Y,W,H",
                    help="the window's own geometry. Without it the window box is "
                         "inferred from the bounding box of the border colour, which "
                         "is only correct when all four edges are painted. Pass it "
                         "for any configuration where an edge may be zero.")
    args = ap.parse_args()

    col = parse_color(args.color)
    im = Image.open(args.image).convert("RGB")
    w, h = im.size
    px = im.load()

    # Bounding box of every pixel matching the border colour.
    xs, ys = [], []
    for y in range(h):
        for x in range(w):
            if near(px[x, y], col, args.tol):
                xs.append(x)
                ys.append(y)
    if not xs:
        print(f"no pixels matching {args.color} in {args.image}", file=sys.stderr)
        return 1

    if args.box:
        try:
            bx, by, bw, bh = (int(v) for v in args.box.split(","))
        except ValueError:
            print(f"--box wants X,Y,W,H, got {args.box!r}", file=sys.stderr)
            return 2
        x0, y0, x1, y1 = bx, by, bx + bw - 1, by + bh - 1
    else:
        x0, x1, y0, y1 = min(xs), max(xs), min(ys), max(ys)

    # Walk inward from each edge of that box, along the box's own centre lines,
    # so a rounded corner never shortens the measurement.
    cx, cy = (x0 + x1) // 2, (y0 + y1) // 2

    def run(sx, sy, dx, dy):
        n, x, y = 0, sx, sy
        while 0 <= x < w and 0 <= y < h and near(px[x, y], col, args.tol):
            n += 1
            x += dx
            y += dy
        return n

    # A run that spans the whole box means this scanline never left the border
    # colour, which happens when the edge is unpainted and the scan is passing
    # along a different edge's stripe. That edge is 0, not the box's full span.
    box_w, box_h = x1 - x0 + 1, y1 - y0 + 1
    top = run(cx, y0, 0, 1)
    bottom = run(cx, y1, 0, -1)
    left = run(x0, cy, 1, 0)
    right = run(x1, cy, -1, 0)
    if top >= box_h:
        top = 0
    if bottom >= box_h:
        bottom = 0
    if left >= box_w:
        left = 0
    if right >= box_w:
        right = 0

    # A corner is square when the border colour reaches the box corner itself.
    # Where both adjoining edges are unpainted there is no corner to describe,
    # and calling that "round" would read as a positive finding.
    corners = []
    for (x, y, a, b) in ((x0, y0, top, left), (x1, y0, top, right),
                         (x1, y1, bottom, right), (x0, y1, bottom, left)):
        if a == 0 and b == 0:
            corners.append("none")
        else:
            corners.append("square" if near(px[x, y], col, args.tol) else "round")

    print(f"box={x0},{y0}+{x1 - x0 + 1}x{y1 - y0 + 1} "
          f"top={top} right={right} bottom={bottom} left={left} "
          f"content={x0 + left},{y0 + top} "
          f"size={(x1 - x0 + 1) - left - right}x{(y1 - y0 + 1) - top - bottom} "
          f"corners={','.join(corners)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
