#!/usr/bin/env python3
"""Pixel checks on a screenshot (sappctl shot, PNG) for test_video.sh.

  px.py FILE X Y                 prints the pixel as "r g b"
  px.py FILE X Y RRGGBB [TOL]    exit 0 when every channel is within TOL (default 40) of RRGGBB
  px.py FILE same OTHER X Y W H  exit 0 when the box differs between FILE and OTHER
"""
import sys
from PIL import Image


def load(path):
    return Image.open(path).convert("RGB")


def main():
    a = sys.argv[1:]
    if len(a) >= 2 and a[1] == "same":
        im1, im2 = load(a[0]), load(a[2])
        x, y, w, h = (int(v) for v in a[3:7])
        box = (x, y, x + w, y + h)
        differ = list(im1.crop(box).getdata()) != list(im2.crop(box).getdata())
        print("differ" if differ else "same")
        return 0 if differ else 1
    im = load(a[0])
    x, y = int(a[1]), int(a[2])
    r, g, b = im.getpixel((x, y))
    print(r, g, b, "size=%dx%d" % im.size)
    if len(a) < 4:
        return 0
    want = int(a[3], 16)
    tol = int(a[4]) if len(a) > 4 else 40
    wr, wg, wb = want >> 16, (want >> 8) & 255, want & 255
    return 0 if abs(r - wr) <= tol and abs(g - wg) <= tol and abs(b - wb) <= tol else 1


sys.exit(main())
