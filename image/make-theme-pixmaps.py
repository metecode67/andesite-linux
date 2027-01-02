#!/usr/bin/env python3
"""Draw the pixmaps of the GRUB theme (packages/grub/theme). Needs Pillow; the
results are committed, so this only runs when the look changes."""
import argparse
import os

EMBER, SURFACE, LINE = (240, 136, 62), (28, 32, 39), (44, 51, 63)


def box(out, name, fill, border, r, bar=None):
    """Nine slices of a rounded box, as GRUB's styled boxes want them."""
    from PIL import Image, ImageDraw
    s, n = 4, 3 * r
    im = Image.new("RGBA", (n * s, n * s))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle((0, 0, n * s - 1, n * s - 1), r * s, fill=border)
    d.rounded_rectangle((s, s, n * s - 1 - s, n * s - 1 - s), (r - 1) * s, fill=fill)
    if bar:
        d.rounded_rectangle((0, 0, 3 * s, n * s - 1), 1 * s, fill=bar)
    im = im.resize((n, n), Image.LANCZOS)
    at = {"n": (1, 0), "s": (1, 2), "w": (0, 1), "e": (2, 1), "c": (1, 1),
          "nw": (0, 0), "ne": (2, 0), "sw": (0, 2), "se": (2, 2)}
    for k, (x, y) in at.items():
        im.crop((x * r, y * r, (x + 1) * r, (y + 1) * r)).save(os.path.join(out, f"{name}_{k}.png"))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", help="directory to write the pixmaps into")
    args = ap.parse_args(argv)
    try:
        import PIL  # noqa: F401
    except ImportError as error:
        ap.error(f"Pillow is required: {error}")
    if os.path.exists(args.out) and not os.path.isdir(args.out):
        ap.error(f"output path is not a directory: {args.out}")
    try:
        os.makedirs(args.out, exist_ok=True)
    except OSError as error:
        ap.error(f"cannot create output directory {args.out}: {error}")
    box(args.out, "menu", SURFACE + (225,), LINE + (255,), 10)
    box(args.out, "select", EMBER + (46,), EMBER + (150,), 6)
    box(args.out, "term", (20, 23, 28, 245), LINE + (255,), 10)


if __name__ == "__main__":
    main()
