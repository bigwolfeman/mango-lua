#!/usr/bin/env python3
"""Render `mmsg get all-clients` JSON as one stable line per window.

Geometry read from the compositor rather than inferred from pixels. A reflow
shows up here as a changed x or y, which is what the per-state border gate
needs to prove.
"""
import json
import sys


def main():
    try:
        d = json.load(sys.stdin)
    except (json.JSONDecodeError, ValueError):
        return 0
    for c in sorted(d.get("clients", []), key=lambda c: (c["x"], c["y"])):
        print("  client {t} xwl={x} focus={f} geom={cx},{cy}+{w}x{h}".format(
            t=c.get("title", "?"),
            x=int(c.get("is_xwayland", False)),
            f=int(c.get("is_focused", False)),
            cx=c["x"], cy=c["y"], w=c["width"], h=c["height"]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
