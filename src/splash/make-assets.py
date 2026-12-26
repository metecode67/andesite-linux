#!/usr/bin/env python3
"""Make the pictures and the font of the splash from docs/logo and the Inter
variable font. Needs Pillow and fontTools; the results are committed.
  make-assets.py InterVariable.ttf"""
import os
import sys
from PIL import Image
from fontTools import subset
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

here = os.path.dirname(os.path.realpath(__file__))
logo = os.path.join(here, "../../docs/logo")
out = os.path.join(here, "assets")
Image.open(os.path.join(logo, "grub-1920x1080.png")).convert("RGB").save(
    os.path.join(out, "background.jpg"), quality=92, optimize=True)
im = Image.open(os.path.join(logo, "andesite-512.png")).convert("RGBA")
im = im.crop(im.getbbox())
im.thumbnail((256, 256), Image.LANCZOS)
im.save(os.path.join(out, "logo.png"), optimize=True)

font = instancer.instantiateVariableFont(TTFont(sys.argv[1]), {"wght": 400, "opsz": 14})
opt = subset.Options()
opt.layout_features = ["kern"]
opt.hinting = False
s = subset.Subsetter(opt)
s.populate(unicodes=[*range(0x20, 0x180), *range(0x370, 0x400), *range(0x400, 0x460), 0x2013, 0x2014, 0x2018,
                     0x2019, 0x201C, 0x201D, 0x2022, 0x2026, 0x25CF])
s.subset(font)
font.save(os.path.join(out, "font.ttf"))
