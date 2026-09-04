#!/usr/bin/env python3
"""Count pixels of one colour in a capture, or read one pixel.

    tools/pixel-count.py count SHOT.png ff0000   -> count=N box=X,Y+WxH
    tools/pixel-count.py at    SHOT.png 100 200  -> rrggbb

`count` reports a bounding box beside the count so a decoration that drew in
the wrong place reads differently from one that did not draw at all, and a
decoration that did not draw reports 0 rather than disappearing into a hash.

Tolerance is 8 per channel, which absorbs the compositor's colour management
without merging any two colours a gate scenario uses.

tools/probe/deco-canvas.sh carries an inline copy of the counting half that
predates this file. The two agree; when that probe is next touched it should
call this instead.
"""
import sys

from PIL import Image

TOLERANCE = 8


def load(path):
    return Image.open(path).convert("RGB")


def count(path, hexcolor):
    im = load(path)
    wr, wg, wb = (int(hexcolor[i:i + 2], 16) for i in (0, 2, 4))
    w, _ = im.size
    buf = im.tobytes()
    n = 0
    x1 = y1 = 1 << 30
    x2 = y2 = -1
    for i in range(0, len(buf), 3):
        if (abs(buf[i] - wr) <= TOLERANCE
                and abs(buf[i + 1] - wg) <= TOLERANCE
                and abs(buf[i + 2] - wb) <= TOLERANCE):
            px = (i // 3) % w
            py = (i // 3) // w
            n += 1
            x1 = min(x1, px)
            y1 = min(y1, py)
            x2 = max(x2, px)
            y2 = max(y2, py)
    box = "none" if x2 < 0 else "%d,%d+%dx%d" % (x1, y1, x2 - x1 + 1,
                                                 y2 - y1 + 1)
    print("count=%d box=%s" % (n, box))


def at(path, x, y):
    r, g, b = load(path).getpixel((x, y))
    print("%02x%02x%02x" % (r, g, b))


def main(argv):
    if len(argv) >= 4 and argv[1] == "count":
        count(argv[2], argv[3])
        return 0
    if len(argv) >= 5 and argv[1] == "at":
        at(argv[2], int(argv[3]), int(argv[4]))
        return 0
    sys.stderr.write(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
