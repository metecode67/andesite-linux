#!/usr/bin/env python3
"""Check the committed splash images and the font glyphs they draw boot text with."""
import io
import struct
import unittest
import zlib
from pathlib import Path

try:
    from PIL import Image
except ImportError:
    Image = None

TOP = Path(__file__).resolve().parents[2]
SPLASH = TOP / "src/splash"
ASSETS = SPLASH / "assets"
LOGO = TOP / "docs/logo"
BACKGROUND = ASSETS / "background.jpg"
LOGO_PNG = ASSETS / "logo.png"
FONT = ASSETS / "font.ttf"

# Text drawn by packages/andesite-init, packages/andesite-initramfs and splash.c.
DRAWN_TEXT = (
    "Passphrase for the disk",
    "Checking the disk",
    "step 5 of 5",
    "The disk was repaired. Restarting.",
    "Copying the system to memory",
    "Unmounting file systems...",
    "That was not right. Please try again.",
    "Press Enter when you are done",
    "Passphrase",
)

JPEG_SOF = {0xC0, 0xC1, 0xC2, 0xC3, 0xC5, 0xC6, 0xC7, 0xC9, 0xCA, 0xCB, 0xCD, 0xCE, 0xCF}


def jpeg_header(data):
    """Return (precision, width, height, components) from the first JPEG SOF."""
    if not data.startswith(b"\xff\xd8"):
        raise ValueError("not a JPEG: missing SOI")
    if not data.endswith(b"\xff\xd9"):
        raise ValueError("not a complete JPEG: missing trailing EOI")
    pos = 2
    while pos < len(data) - 2:
        if data[pos] != 0xFF:
            raise ValueError(f"invalid JPEG marker at offset {pos}")
        while pos < len(data) and data[pos] == 0xFF:
            pos += 1
        if pos >= len(data):
            break
        marker = data[pos]
        pos += 1
        if marker == 0xD9:
            break
        if marker in (0x00, 0x01) or 0xD0 <= marker <= 0xD7:
            continue
        if pos + 2 > len(data):
            raise ValueError(f"truncated JPEG segment 0x{marker:02x}")
        length = struct.unpack_from(">H", data, pos)[0]
        if length < 2 or pos + length > len(data):
            raise ValueError(f"invalid JPEG segment length for 0x{marker:02x}")
        if marker in JPEG_SOF:
            if length < 8:
                raise ValueError("truncated JPEG SOF segment")
            precision = data[pos + 2]
            height, width = struct.unpack_from(">HH", data, pos + 3)
            components = data[pos + 7]
            return precision, width, height, components
        pos += length
    raise ValueError("JPEG has no SOF segment")


def png_header(data):
    """Validate PNG chunk structure and CRCs; return the IHDR fields."""
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        raise ValueError("not a PNG: wrong signature")
    pos = 8
    ihdr = None
    seen_idat = False
    seen_iend = False
    while pos < len(data):
        if pos + 12 > len(data):
            raise ValueError("truncated PNG chunk header")
        length = struct.unpack_from(">I", data, pos)[0]
        kind = data[pos + 4:pos + 8]
        end = pos + 12 + length
        if end > len(data):
            raise ValueError(f"truncated PNG {kind!r} chunk")
        body = data[pos + 8:pos + 8 + length]
        crc = struct.unpack_from(">I", data, pos + 8 + length)[0]
        if zlib.crc32(kind + body) & 0xFFFFFFFF != crc:
            raise ValueError(f"bad CRC in PNG {kind!r} chunk")
        if ihdr is None:
            if kind != b"IHDR" or length != 13:
                raise ValueError("PNG does not start with a 13-byte IHDR")
            ihdr = struct.unpack(">IIBBBBB", body)
        elif kind == b"IHDR":
            raise ValueError("duplicate PNG IHDR chunk")
        if kind == b"IDAT":
            seen_idat = True
        if kind == b"IEND":
            if length != 0:
                raise ValueError("PNG IEND chunk is not empty")
            seen_iend = True
            pos = end
            break
        pos = end
    if ihdr is None:
        raise ValueError("PNG has no IHDR")
    if not seen_idat:
        raise ValueError("PNG has no IDAT")
    if not seen_iend:
        raise ValueError("PNG has no IEND")
    if pos != len(data):
        raise ValueError("bytes after PNG IEND")
    return ihdr


def sfnt_tables(data):
    """Return the tables of a TrueType (sfnt) file keyed by tag."""
    if len(data) < 12:
        raise ValueError("font file is too short")
    version, count = struct.unpack_from(">IH", data, 0)
    if version != 0x00010000:
        raise ValueError(f"not a TrueType font (sfnt version 0x{version:08x})")
    if count == 0 or 12 + 16 * count > len(data):
        raise ValueError("invalid sfnt table directory")
    tables = {}
    for i in range(count):
        tag, _checksum, offset, length = struct.unpack_from(">4sIII", data, 12 + 16 * i)
        if offset + length > len(data):
            raise ValueError(f"font table {tag!r} extends past end of file")
        if tag in tables:
            raise ValueError(f"duplicate font table {tag!r}")
        tables[tag] = data[offset:offset + length]
    for tag in (b"head", b"hhea", b"maxp", b"cmap", b"loca", b"glyf", b"name"):
        if tag not in tables:
            raise ValueError(f"font lacks the {tag!r} table")
    return tables


def font_names(name):
    """Return name strings in the font's name table keyed by name ID."""
    if len(name) < 6:
        raise ValueError("truncated font name table")
    _format, count, string_offset = struct.unpack_from(">HHH", name, 0)
    if 6 + 12 * count > len(name) or string_offset > len(name):
        raise ValueError("invalid font name table")
    names = {}
    for i in range(count):
        platform, encoding, _language, name_id, length, offset = struct.unpack_from(
            ">HHHHHH", name, 6 + 12 * i)
        start = string_offset + offset
        if start + length > len(name):
            raise ValueError("font name string extends past table")
        raw = name[start:start + length]
        if platform == 0 or (platform == 3 and encoding in (0, 1, 10)):
            try:
                text = raw.decode("utf-16-be")
            except UnicodeDecodeError:
                continue
        elif platform == 1 and encoding == 0:
            text = raw.decode("mac_roman")
        else:
            continue
        names.setdefault(name_id, []).append(text)
    return names


def cmap_format4(data, offset):
    fmt, length, _language, seg_count_x2 = struct.unpack_from(">HHHH", data, offset)
    if fmt != 4 or offset + length > len(data):
        raise ValueError("invalid cmap format 4 subtable")
    segments = seg_count_x2 // 2
    if segments == 0:
        return {}
    pos = offset + 14
    end_codes = struct.unpack_from(f">{segments}H", data, pos)
    pos += 2 * segments + 2  # endCode array and reservedPad
    start_codes = struct.unpack_from(f">{segments}H", data, pos)
    pos += 2 * segments
    deltas = struct.unpack_from(f">{segments}h", data, pos)
    pos += 2 * segments
    range_offsets_at = pos
    range_offsets = struct.unpack_from(f">{segments}H", data, pos)
    if range_offsets_at + 2 * segments > offset + length:
        raise ValueError("truncated cmap format 4 subtable")
    mapping = {}
    for i in range(segments):
        start, end = start_codes[i], end_codes[i]
        if start > end:
            raise ValueError("invalid cmap format 4 segment")
        for cp in range(start, end + 1):
            if cp == 0xFFFF:
                continue
            if range_offsets[i] == 0:
                gid = (cp + deltas[i]) & 0xFFFF
            else:
                at = range_offsets_at + 2 * i + range_offsets[i] + 2 * (cp - start)
                if at + 2 > offset + length:
                    raise ValueError("cmap format 4 glyph index out of bounds")
                gid = struct.unpack_from(">H", data, at)[0]
                if gid:
                    gid = (gid + deltas[i]) & 0xFFFF
            if gid:
                mapping[cp] = gid
    return mapping


def cmap_format12(data, offset):
    fmt, _reserved, length, _language, groups = struct.unpack_from(">HHIII", data, offset)
    if fmt != 12 or offset + length > len(data) or 16 + 12 * groups > length:
        raise ValueError("invalid cmap format 12 subtable")
    mapping = {}
    for i in range(groups):
        start, end, start_gid = struct.unpack_from(">III", data, offset + 16 + 12 * i)
        if start > end or end > 0x10FFFF:
            raise ValueError("invalid cmap format 12 group")
        for cp in range(start, end + 1):
            gid = start_gid + cp - start
            if gid:
                mapping[cp] = gid
    return mapping


def unicode_cmap(cmap):
    """Return a Unicode codepoint -> glyph ID map from the font's cmap table."""
    if len(cmap) < 4:
        raise ValueError("truncated cmap table")
    version, count = struct.unpack_from(">HH", cmap, 0)
    if version != 0 or 4 + 8 * count > len(cmap):
        raise ValueError("invalid cmap table")
    mapping = {}
    parsed = 0
    for i in range(count):
        platform, encoding, offset = struct.unpack_from(">HHI", cmap, 4 + 8 * i)
        if platform != 0 and not (platform == 3 and encoding in (1, 10)):
            continue
        if offset + 2 > len(cmap):
            raise ValueError("cmap subtable offset past end of table")
        fmt = struct.unpack_from(">H", cmap, offset)[0]
        if fmt == 4:
            mapping.update(cmap_format4(cmap, offset))
            parsed += 1
        elif fmt == 12:
            mapping.update(cmap_format12(cmap, offset))
            parsed += 1
        elif fmt != 14:  # 14 is variation sequences, not a standalone character map
            raise ValueError(f"unsupported Unicode cmap format {fmt}")
    if not parsed:
        raise ValueError("font has no supported Unicode cmap subtable")
    return mapping


def glyph_is_empty(tables, glyph_id):
    """Whether a glyph has no outline; spaces legitimately map to an empty glyph."""
    head = tables[b"head"]
    maxp = tables[b"maxp"]
    if len(head) < 54 or len(maxp) < 6:
        raise ValueError("truncated head or maxp table")
    if struct.unpack_from(">I", head, 12)[0] != 0x5F0F3CF5:
        raise ValueError("bad head magic number")
    glyph_count = struct.unpack_from(">H", maxp, 4)[0]
    if glyph_id >= glyph_count:
        raise ValueError(f"cmap glyph ID {glyph_id} past maxp glyph count {glyph_count}")
    loca = tables[b"loca"]
    loca_format = struct.unpack_from(">h", head, 50)[0]
    if loca_format == 0:
        if (glyph_count + 1) * 2 > len(loca):
            raise ValueError("truncated short loca table")
        offsets = [v * 2 for v in struct.unpack_from(f">{glyph_count + 1}H", loca, 0)]
    elif loca_format == 1:
        if (glyph_count + 1) * 4 > len(loca):
            raise ValueError("truncated long loca table")
        offsets = list(struct.unpack_from(f">{glyph_count + 1}I", loca, 0))
    else:
        raise ValueError(f"unknown loca format {loca_format}")
    glyf = tables[b"glyf"]
    start, end = offsets[glyph_id], offsets[glyph_id + 1]
    if end < start or end > len(glyf):
        raise ValueError("glyph extends past glyf table")
    if start == end:
        return True
    if end - start < 2:
        raise ValueError("truncated glyf entry")
    return struct.unpack_from(">h", glyf, start)[0] == 0


class SplashAssets(unittest.TestCase):
    def test_background_is_1920x1080_rgb_jpeg(self):
        data = BACKGROUND.read_bytes()
        precision, width, height, components = jpeg_header(data)
        self.assertEqual((precision, width, height, components), (8, 1920, 1080, 3))

    def test_logo_is_256x226_rgba_png(self):
        width, height, depth, color, compression, filtering, interlace = png_header(
            LOGO_PNG.read_bytes())
        self.assertEqual((width, height), (256, 226))
        self.assertEqual((depth, color), (8, 6))  # 8-bit RGBA
        self.assertEqual((compression, filtering, interlace), (0, 0, 0))

    def test_font_is_inter_4001_with_all_drawn_glyphs(self):
        tables = sfnt_tables(FONT.read_bytes())
        names = font_names(tables[b"name"])
        self.assertTrue(any("Inter" in name for name in names.get(1, []) + names.get(4, [])),
                        f"unexpected font family: {names}")
        self.assertTrue(any("4.001" in name for name in names.get(5, [])),
                        f"unexpected font version: {names}")
        cmap = unicode_cmap(tables[b"cmap"])
        for char in sorted(set("".join(DRAWN_TEXT))):
            cp = ord(char)
            with self.subTest(char=char):
                self.assertIn(cp, cmap, f"font has no cmap entry for U+{cp:04X} {char!r}")
                gid = cmap[cp]
                self.assertNotEqual(gid, 0, f"U+{cp:04X} {char!r} maps to .notdef")
                if not char.isspace():
                    self.assertFalse(glyph_is_empty(tables, gid),
                                     f"U+{cp:04X} {char!r} has an empty outline")

    @unittest.skipUnless(Image is not None, "Pillow is not installed")
    def test_images_are_exact_derivations_of_docs_logos(self):
        with Image.open(BACKGROUND) as image:
            self.assertEqual((image.format, image.size, image.mode), ("JPEG", (1920, 1080), "RGB"))
        with Image.open(LOGO / "grub-1920x1080.png") as source:
            derived = io.BytesIO()
            source.convert("RGB").save(derived, format="JPEG", quality=92, optimize=True)
        self.assertEqual(BACKGROUND.read_bytes(), derived.getvalue(),
                         "background.jpg differs from docs/logo/grub-1920x1080.png; "
                         "regenerate with src/splash/make-assets.py")

        with Image.open(LOGO_PNG) as image:
            self.assertEqual((image.format, image.size, image.mode), ("PNG", (256, 226), "RGBA"))
        with Image.open(LOGO / "andesite-512.png") as source:
            image = source.convert("RGBA")
            image = image.crop(image.getbbox())
            image.thumbnail((256, 256), Image.LANCZOS)
            derived = io.BytesIO()
            image.save(derived, format="PNG", optimize=True)
        self.assertEqual(LOGO_PNG.read_bytes(), derived.getvalue(),
                         "logo.png differs from docs/logo/andesite-512.png; "
                         "regenerate with src/splash/make-assets.py")


if __name__ == "__main__":
    unittest.main()
