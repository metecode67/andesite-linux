#!/usr/bin/env python3
"""Writes the application icons: one tile, one light, one line weight for all of them.

Run it after a change and commit the SVG files; the build uses only those.
"""
import pathlib

OUT = pathlib.Path(__file__).parent / "hicolor/scalable/apps"
EMBER, LIGHT, MID, DARK = "#f0883e", "#eef2f8", "#a9b4c6", "#2c333f"

SLATE = ("#5c6880", "#3a4356")
TILES = {
    "ember": ("#f59a55", "#d9691f"), "slate": SLATE, "night": ("#343c4a", "#1b2028"), "teal": ("#45aab0", "#1f7c83"),
    "blue": ("#5f9ade", "#2f66b0"), "paper": ("#f4f6fa", "#cdd5e1"), "green": ("#79b868", "#437f35"), "purple": ("#a07fd0", "#6d47a3"),
}


def tile(color, glyph):
    top, low = TILES[color]
    return f'''<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">
  <defs>
    <linearGradient id="t" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="{top}"/><stop offset="1" stop-color="{low}"/></linearGradient>
  </defs>
  <rect x="10" y="14" width="108" height="106" rx="26" fill="#000000" fill-opacity="0.28"/>
  <rect x="10" y="10" width="108" height="106" rx="26" fill="url(#t)"/>
  <path d="M36 11H92A25 25 0 0 1 117 36" fill="none" stroke="#ffffff" stroke-opacity="0.35" stroke-width="2"/>
  <path d="M11 36A25 25 0 0 1 36 11H92" fill="none" stroke="#ffffff" stroke-opacity="0.35" stroke-width="2"/>
{glyph}
</svg>
'''


def hexagon(cx, cy, r, squash=1.0):
    pts = [(1, 0), (.5, .866), (-.5, .866), (-1, 0), (-.5, -.866), (.5, -.866)]
    return " ".join(f"{cx + r * x:.1f},{cy + r * squash * y:.1f}" for x, y in pts)


def column(cx, top, r, height, lid, sides=("#8893a6", "#6b768a", "#4d576a")):
    q, s = r / 2, r * .45
    return (f'<path d="M{cx-r} {top}V{top+height}L{cx-q} {top+height+s:.1f}V{top+s:.1f}Z" fill="{sides[0]}"/>'
            f'<path d="M{cx-q} {top+s:.1f}V{top+height+s:.1f}H{cx+q}V{top+s:.1f}Z" fill="{sides[1]}"/>'
            f'<path d="M{cx+q} {top+s:.1f}V{top+height+s:.1f}L{cx+r} {top+height}V{top}Z" fill="{sides[2]}"/>'
            f'<polygon points="{cx+r},{top} {cx+q},{top+s:.1f} {cx-q},{top+s:.1f} {cx-r},{top} {cx-q},{top-s:.1f} {cx+q},{top-s:.1f}" fill="{lid}"/>')


ICONS = {
    "org.andesite.Files": tile("blue", f'''  <path d="M32 44a6 6 0 0 1 6-6h17l8 9h27a6 6 0 0 1 6 6v6H32z" fill="#cfe0f6"/>
  <path d="M28 58a5 5 0 0 1 5-5h62a5 5 0 0 1 5 5.500l-3.200 27a6 6 0 0 1-6 5.500H37.200a6 6 0 0 1-6-5.500z" fill="#ffffff"/>
  <rect x="54" y="72" width="20" height="6" rx="3" fill="#5f9ade"/>'''),
    "org.andesite.Terminal": tile("night", f'''  <path d="M36 46l18 17-18 17" fill="none" stroke="{EMBER}" stroke-width="9" stroke-linecap="round" stroke-linejoin="round"/>
  <path d="M64 82h26" stroke="{LIGHT}" stroke-width="9" stroke-linecap="round"/>'''),
    "org.andesite.Browser": tile("teal", '''  <circle cx="64" cy="63" r="32" fill="#ffffff"/>
  <ellipse cx="64" cy="63" rx="13.500" ry="32" fill="none" stroke="#1f7c83" stroke-width="5"/>
  <path d="M33 63h62M38 47h52M38 79h52" stroke="#1f7c83" stroke-width="5" fill="none"/>
  <circle cx="64" cy="63" r="32" fill="none" stroke="#ffffff" stroke-width="6"/>'''),
    "org.andesite.Software": tile("ember", '''  <path d="M35 53h58l-4.500 35a7 7 0 0 1-7 6h-35a7 7 0 0 1-7-6z" fill="#ffffff"/>
  <path d="M50 58V46a14 14 0 0 1 28 0v12" fill="none" stroke="#ffffff" stroke-width="7" stroke-linecap="round"/>
  <path d="M64 63v17M55.500 73l8.500 8.500 8.500-8.500" fill="none" stroke="#d9691f" stroke-width="6.500" stroke-linecap="round" stroke-linejoin="round"/>'''),
    "org.andesite.Settings": tile("slate", f'''  <path d="M34 46h60M34 64h60M34 82h60" stroke="{MID}" stroke-width="7" stroke-linecap="round"/>
  <circle cx="78" cy="46" r="10" fill="#ffffff"/><circle cx="50" cy="64" r="10" fill="{EMBER}"/><circle cx="70" cy="82" r="10" fill="#ffffff"/>'''),
    "org.andesite.TextEditor": tile("paper", f'''  <path d="M34 42h44M34 57h34M34 72h22" stroke="#8893a6" stroke-width="6.500" stroke-linecap="round"/>
  <path d="M60 89l3-14 30-30a6 6 0 0 1 8.500 0l2.500 2.500a6 6 0 0 1 0 8.500L74 86z" fill="{EMBER}"/>
  <path d="M60 89l3-14 11 11z" fill="{DARK}"/>'''),
    "org.andesite.Calculator": tile("night", f'''  <rect x="34" y="32" width="60" height="18" rx="6" fill="{LIGHT}"/>
  ''' + "".join(f'<rect x="{34 + 22 * c}" y="{57 + 19 * r}" width="16" height="13" rx="4.500" fill="{EMBER if c == 2 else MID}"/>' for r in range(2) for c in range(3))),
    "org.andesite.ImageViewer": tile("purple", f'''  <rect x="30" y="36" width="68" height="54" rx="9" fill="#ffffff"/>
  <circle cx="79" cy="53" r="7" fill="{EMBER}"/>
  <path d="M36 84l17-23a4 4 0 0 1 6.400 0l9 12 5-6a4 4 0 0 1 6.200 0L92 84z" fill="#6d47a3"/>'''),
    "org.andesite.Monitor": tile("green", '''  <rect x="30" y="37" width="68" height="52" rx="9" fill="#ffffff"/>
  <path d="M37 66h12l7-16 11 28 8-19 4 7h12" fill="none" stroke="#437f35" stroke-width="5.500" stroke-linecap="round" stroke-linejoin="round"/>'''),
    "org.andesite.Installer": tile("slate", f'''  <path d="M34 70h60v14a8 8 0 0 1-8 8H42a8 8 0 0 1-8-8z" fill="{MID}"/><circle cx="82" cy="81" r="4" fill="{DARK}"/>
  <path d="M64 32v29M51 50l13 13 13-13" fill="none" stroke="{EMBER}" stroke-width="9" stroke-linecap="round" stroke-linejoin="round"/>'''),
    "org.andesite.Welcome": tile("night", "  " + column(64, 44, 15, 34, EMBER) + column(41, 64, 15, 18, LIGHT) + column(87, 57, 15, 25, LIGHT)),
}

# All programs, in the dock.
ICONS["org.andesite.Launcher"] = tile("slate", "  " + "".join(
    f'<rect x="{34 + 22 * c}" y="{33 + 22 * r}" width="16" height="16" rx="5" fill="{color}"/>'
    for r, row in enumerate(((EMBER, "#ffffff", "#5fb8bd"), ("#ffffff", "#8bc77b", "#ffffff"), ("#7fb0ea", "#ffffff", "#b697e2"))) for c, color in enumerate(row)))

# The Start button: the logo alone, simplified for small sizes.
ICONS["org.andesite.Start"] = f'''<?xml version="1.0" encoding="UTF-8"?>
<svg xmlns="http://www.w3.org/2000/svg" width="128" height="128" viewBox="0 0 128 128">
  {column(64, 28, 27, 40, EMBER, ("#8b96aa", "#667187", "#485265"))}
  {column(28, 66, 24, 26, "#d8dfea", ("#8b96aa", "#667187", "#485265"))}
  {column(100, 54, 24, 38, "#d8dfea", ("#8b96aa", "#667187", "#485265"))}
  {column(64, 86, 24, 18, "#b4bfd0", ("#8b96aa", "#667187", "#485265"))}
</svg>
'''

OUT.mkdir(parents=True, exist_ok=True)
for name, svg in ICONS.items():
    (OUT / f"{name}.svg").write_text(svg)
