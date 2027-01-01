#!/usr/bin/env python3
"""Make the pictures and the font of the splash from docs/logo and the Inter
variable font. Needs Pillow and fontTools; the results are committed.
  make-assets.py InterVariable.ttf"""
import os
import sys
import tempfile

from PIL import Image
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

USAGE = "usage: make-assets.py FONT_FILE\n"
OUTPUTS = ("background.jpg", "logo.png", "font.ttf")


def main(argv):
    if len(argv) != 2:
        sys.stderr.write(USAGE)
        return 2
    font_path = argv[1]
    here = os.path.dirname(os.path.realpath(__file__))
    logo = os.path.join(here, "../../docs/logo")
    out = os.path.join(here, "assets")

    with tempfile.TemporaryDirectory(prefix=".make-assets-", dir=out) as tmp:
        background = os.path.join(tmp, "background.jpg")
        Image.open(os.path.join(logo, "grub-1920x1080.png")).convert("RGB").save(
            background, quality=92, optimize=True)

        logo_path = os.path.join(tmp, "logo.png")
        im = Image.open(os.path.join(logo, "andesite-512.png")).convert("RGBA")
        im = im.crop(im.getbbox())
        im.thumbnail((256, 256), Image.LANCZOS)
        im.save(logo_path, optimize=True)

        font_out = os.path.join(tmp, "font.ttf")
        # Keep the input font's head.modified instead of rewriting it to the
        # current time, so the same inputs produce the same font bytes.
        font = instancer.instantiateVariableFont(
            TTFont(font_path, recalcTimestamp=False), {"wght": 400, "opsz": 14})
        opt = subset.Options()
        opt.layout_features = ["kern"]
        opt.hinting = False
        s = subset.Subsetter(opt)
        s.populate(unicodes=[*range(0x20, 0x180), *range(0x370, 0x400), *range(0x400, 0x460), 0x2013, 0x2014, 0x2018,
                             0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x25CF])
        s.subset(font)
        font.save(font_out)

        for name in OUTPUTS:
            os.chmod(os.path.join(tmp, name), 0o644)
        # Nothing in the committed asset directory changes until every output
        # has been generated successfully.
        for name in OUTPUTS:
            os.replace(os.path.join(tmp, name), os.path.join(out, name))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
