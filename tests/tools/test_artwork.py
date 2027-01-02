#!/usr/bin/env python3
"""Exercise the artwork generators and the recipe's installed files."""
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib


TOP = Path(__file__).resolve().parents[2]
PACKAGE = TOP / "packages/andesite-artwork"
RECIPE = PACKAGE / "recipe.sh"
GRUB_BACKGROUND = TOP / "docs/logo/grub-1920x1080.png"

PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"
SMALL_SIZE = (96, 64)
CURSOR_SIZES = (24, 32, 48, 64)

# The cursor theme's canonical names and the links the generator creates.
CURSOR_ALIASES = {
    "default": "left_ptr arrow top_left_arrow context-menu help question_arrow copy alias dnd-ask",
    "pointer": "hand1 hand2 pointing_hand",
    "text": "xterm ibeam vertical-text",
    "crosshair": "cross tcross cell plus",
    "move": "all-scroll fleur size_all all-resize dnd-move",
    "grab": "openhand",
    "grabbing": "closedhand",
    "ew-resize": "e-resize w-resize col-resize sb_h_double_arrow h_double_arrow left_side right_side size_hor",
    "ns-resize": "n-resize s-resize row-resize sb_v_double_arrow v_double_arrow top_side bottom_side size_ver",
    "nwse-resize": "nw-resize se-resize top_left_corner bottom_right_corner size_fdiag",
    "nesw-resize": "ne-resize sw-resize top_right_corner bottom_left_corner size_bdiag",
    "not-allowed": "no-drop crossed_circle forbidden dnd-no-drop",
    "wait": "watch",
    "progress": "left_ptr_watch half-busy",
    "zoom-in": "",
    "zoom-out": "",
}
SYMBOL_BUTTONS = ("iconify", "max", "max_toggled", "close", "menu")
LIGHT_BUTTONS = ("iconify", "max", "max_toggled", "close")
THEMES = ("dark", "light", "dock-dark", "dock-light")


def png_metadata(path):
    """Check PNG chunks and return width, height and compressed image bytes."""
    data = Path(path).read_bytes()
    if not data.startswith(PNG_SIGNATURE):
        raise ValueError(f"{path}: not a PNG file")
    pos = len(PNG_SIGNATURE)
    width = height = depth = color = interlace = None
    compressed = bytearray()
    seen_end = False
    while pos < len(data):
        if pos + 8 > len(data):
            raise ValueError(f"{path}: truncated PNG chunk header")
        length, kind = struct.unpack_from(">I4s", data, pos)
        pos += 8
        if length > len(data) - pos - 4:
            raise ValueError(f"{path}: truncated {kind!r} chunk")
        payload = data[pos:pos + length]
        pos += length
        expected_crc = struct.unpack_from(">I", data, pos)[0]
        pos += 4
        if zlib.crc32(kind + payload) & 0xffffffff != expected_crc:
            raise ValueError(f"{path}: bad CRC in {kind!r} chunk")
        if kind == b"IHDR":
            if length != 13:
                raise ValueError(f"{path}: bad IHDR length")
            width, height, depth, color, compression, filtering, interlace = struct.unpack(">IIBBBBB", payload)
            if compression != 0 or filtering != 0 or interlace != 0 or depth != 8:
                raise ValueError(f"{path}: unsupported PNG format")
            if color not in (0, 2, 6):
                raise ValueError(f"{path}: unsupported PNG colour type {color}")
        elif kind == b"IDAT":
            compressed.extend(payload)
        elif kind == b"IEND":
            seen_end = True
            break
        elif kind[:1].isupper():
            raise ValueError(f"{path}: unknown critical chunk {kind!r}")
    if width is None or not seen_end or not compressed:
        raise ValueError(f"{path}: incomplete PNG")
    return width, height, bytes(compressed)


def read_png(path):
    """Return (width, height, channels, unfiltered pixels) for an 8-bit PNG."""
    width, height, _ = png_metadata(path)
    data = Path(path).read_bytes()
    pos = len(PNG_SIGNATURE)
    color = None
    idat = bytearray()
    while pos < len(data):
        length, kind = struct.unpack_from(">I4s", data, pos)
        payload = data[pos + 8:pos + 8 + length]
        pos += 12 + length
        if kind == b"IHDR":
            color = payload[9]
        elif kind == b"IDAT":
            idat.extend(payload)
        elif kind == b"IEND":
            break
    channels = {0: 1, 2: 3, 6: 4}[color]
    stride = width * channels
    try:
        raw = zlib.decompress(bytes(idat))
    except zlib.error as error:
        raise ValueError(f"{path}: invalid compressed image: {error}") from error
    if len(raw) != height * (stride + 1):
        raise ValueError(f"{path}: wrong image size")
    pixels = bytearray(height * stride)
    previous = bytearray(stride)
    offset = 0
    for y in range(height):
        filter_type = raw[offset]
        offset += 1
        row = bytearray(raw[offset:offset + stride])
        offset += stride
        if filter_type == 0:
            pass
        elif filter_type == 1:
            for i in range(channels, stride):
                row[i] = (row[i] + row[i - channels]) & 0xff
        elif filter_type == 2:
            for i in range(stride):
                row[i] = (row[i] + previous[i]) & 0xff
        elif filter_type == 3:
            for i in range(stride):
                left = row[i - channels] if i >= channels else 0
                row[i] = (row[i] + ((left + previous[i]) >> 1)) & 0xff
        elif filter_type == 4:
            for i in range(stride):
                a = row[i - channels] if i >= channels else 0
                b = previous[i]
                c = previous[i - channels] if i >= channels else 0
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                predictor = a if pa <= pb and pa <= pc else b if pb <= pc else c
                row[i] = (row[i] + predictor) & 0xff
        else:
            raise ValueError(f"{path}: bad PNG filter {filter_type}")
        pixels[y * stride:(y + 1) * stride] = row
        previous = row
    return width, height, channels, bytes(pixels)


def validate_png(path, size=None, nonblank=True):
    width, height, channels, pixels = read_png(path)
    if size is not None and (width, height) != size:
        raise ValueError(f"{path}: {width}x{height}, expected {size[0]}x{size[1]}")
    if not pixels:
        raise ValueError(f"{path}: empty image")
    if nonblank and min(pixels) == max(pixels):
        raise ValueError(f"{path}: image is blank")
    return width, height, channels, pixels


def images_equal(first, second):
    if Path(first).read_bytes() == Path(second).read_bytes():
        return True
    return read_png(first) == read_png(second)


def write_blank_png(path, width, height):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(
            ">I", zlib.crc32(kind + payload) & 0xffffffff)
    row = b"\x00" + bytes([0, 0, 0]) * width
    Path(path).write_bytes(
        PNG_SIGNATURE
        + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(row * height))
        + chunk(b"IEND", b""))


def check_cursor(path, frames):
    data = Path(path).read_bytes()
    if len(data) < 16:
        raise ValueError(f"{path}: truncated Xcursor header")
    magic, header_size, version, ntoc = struct.unpack_from("<4sIII", data)
    if magic != b"Xcur" or header_size != 16 or version != 0x10000:
        raise ValueError(f"{path}: bad Xcursor header")
    expected_toc = 4 * frames
    if ntoc != expected_toc:
        raise ValueError(f"{path}: {ntoc} images, expected {expected_toc}")
    pos = 16
    toc = []
    for _ in range(ntoc):
        if pos + 12 > len(data):
            raise ValueError(f"{path}: truncated Xcursor table")
        kind, subtype, offset = struct.unpack_from("<III", data, pos)
        pos += 12
        toc.append((kind, subtype, offset))
    if [entry[1] for entry in toc] != [size for size in CURSOR_SIZES for _ in range(frames)]:
        raise ValueError(f"{path}: wrong image sizes")
    end = pos
    for kind, subtype, offset in toc:
        if kind != 0xfffd0002:
            raise ValueError(f"{path}: wrong image type")
        if offset != end or offset + 36 > len(data):
            raise ValueError(f"{path}: bad image offset")
        length, ctype, size, version, width, height, xhot, yhot, delay = struct.unpack_from("<9I", data, offset)
        if (length, ctype, size, version, width, height, delay) != (36, 0xfffd0002, subtype, 1, subtype, subtype, 60):
            raise ValueError(f"{path}: bad image header")
        if xhot > width or yhot > height:
            raise ValueError(f"{path}: hotspot outside the image")
        pixels = data[offset + 36:offset + 36 + width * height * 4]
        if len(pixels) != width * height * 4 or not any(pixels):
            raise ValueError(f"{path}: empty cursor image")
        end = offset + 36 + len(pixels)
    if end != len(data):
        raise ValueError(f"{path}: trailing Xcursor data")


def check_cursor_directory(directory):
    expected_files = set(CURSOR_ALIASES)
    expected_links = {alias: target for target, aliases in CURSOR_ALIASES.items() for alias in aliases.split()}
    directory = Path(directory)
    entries = {entry.name: entry for entry in directory.iterdir()}
    if set(entries) != expected_files | set(expected_links):
        raise ValueError(f"{directory}: unexpected cursor entries {sorted(set(entries) ^ (expected_files | set(expected_links)))}")
    for name in sorted(expected_files):
        entry = entries[name]
        if entry.is_symlink() or not entry.is_file():
            raise ValueError(f"{directory / name}: not a regular cursor file")
        check_cursor(entry, 12 if name in ("wait", "progress") else 1)
    for alias, target in sorted(expected_links.items()):
        entry = entries[alias]
        if not entry.is_symlink() or os.readlink(entry) != target:
            raise ValueError(f"{directory / alias}: wrong symlink target")
        if not entry.resolve(strict=True).is_file():
            raise ValueError(f"{directory / alias}: broken cursor link")


def expected_buttons(lights):
    names = LIGHT_BUTTONS if lights else SYMBOL_BUTTONS
    result = set()
    for name in names:
        for state in ("active", "inactive"):
            if lights:
                result.add(f"{name}-{state}.png")
                result.add(f"{name}_hover-{state}.png")
            else:
                result.add(f"{name}-{state}.png")
    return result


def expected_install_tree(out):
    out = Path(out)
    expected = {}
    for name in ("default-dark.png", "default-light.png", "dock-dark.png", "dock-light.png"):
        expected[f"usr/share/backgrounds/andesite/{name}"] = ("file", (out / name).read_bytes())
    expected["usr/share/andesite/greeter/background.png"] = ("file", (out / "background.png").read_bytes())
    for name, aliases in CURSOR_ALIASES.items():
        expected[f"usr/share/icons/Andesite/cursors/{name}"] = ("file", (out / "cursors" / name).read_bytes())
        for alias in aliases.split():
            expected[f"usr/share/icons/Andesite/cursors/{alias}"] = ("link", name)
    expected["usr/share/icons/Andesite/index.theme"] = (
        "file", b"[Icon Theme]\nName=Andesite\nComment=Andesite cursors\n")
    expected["usr/share/icons/default/index.theme"] = (
        "file", b"[Icon Theme]\nName=Default\nInherits=Andesite\n")
    for theme in THEMES:
        for png in sorted((out / theme).glob("*.png")):
            expected[f"usr/share/themes/Andesite-{theme}/labwc/{png.name}"] = ("file", png.read_bytes())
        expected[f"usr/share/themes/Andesite-{theme}/labwc/themerc"] = (
            "file", b"# Andesite, see themerc-override\n")
    return expected


def install_tree_issues(pkg, out):
    actual = {}
    for path in Path(pkg).rglob("*"):
        if path.is_dir() and not path.is_symlink():
            continue
        rel = path.relative_to(pkg).as_posix()
        if path.is_symlink():
            actual[rel] = ("link", os.readlink(path))
        else:
            actual[rel] = ("file", path.read_bytes())
    expected = expected_install_tree(out)
    issues = []
    for rel in sorted(set(expected) | set(actual)):
        if rel not in actual:
            issues.append(f"missing {rel}")
        elif rel not in expected:
            issues.append(f"unexpected {rel}")
        elif actual[rel] != expected[rel]:
            issues.append(f"wrong content at {rel}")
    return issues


@unittest.skipUnless(shutil.which("pkgconf") and shutil.which(os.environ.get("CC", "cc")),
                     "needs pkgconf and a C compiler")
class Artwork(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        package = subprocess.run(["pkgconf", "--cflags", "--libs", "cairo"],
                                 capture_output=True, text=True, timeout=10)
        if package.returncode:
            raise unittest.SkipTest("cairo development files are not installed")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-artwork.")
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.root = Path(cls.tmp.name)
        cc = shlex.split(os.environ.get("CC", "cc"))
        flags = shlex.split(package.stdout)
        cls.binaries = {}
        bindir = cls.root / "bin"
        bindir.mkdir()
        for name in ("columns", "dunes", "buttons", "cursors"):
            binary = bindir / name
            result = subprocess.run(
                [*cc, "-O2", "-Wall", "-Wextra", "-o", str(binary),
                 str(PACKAGE / f"{name}.c"), *flags, "-lm"],
                capture_output=True, text=True, timeout=60)
            if result.returncode:
                raise AssertionError(f"cannot compile {name}.c:\n{result.stderr}")
            cls.binaries[name] = binary
        cls.small_src = cls.root / "small-src"
        cls.small_out = generate_out(cls.small_src / "out", cls.binaries, SMALL_SIZE)

    def run_tool(self, name, *args, status=0):
        result = subprocess.run([str(self.binaries[name]), *map(str, args)],
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, status, result.stdout + result.stderr)
        self.assertNotIn("Traceback", result.stderr)
        return result

    def run_package(self, pkg, recipe=RECIPE, src=None):
        pkg = Path(pkg)
        pkg.mkdir(parents=True)
        if recipe != RECIPE:
            recipe = Path(recipe)
        src = src or self.small_src
        script = f'. "{recipe}"\npackage\n'
        return subprocess.run(["bash", "-ec", script],
                              env=dict(os.environ, SRC=str(src), PKG=str(pkg), RECIPE=str(recipe.parent)),
                              cwd=pkg.parent, capture_output=True, text=True, timeout=30)

    def test_small_outputs_are_valid_and_distinct(self):
        out = self.small_out
        for name in ("default-dark.png", "default-light.png", "background.png",
                     "dock-dark.png", "dock-light.png"):
            validate_png(out / name, SMALL_SIZE)
        self.assertNotEqual((out / "default-dark.png").read_bytes(), (out / "default-light.png").read_bytes())
        self.assertNotEqual((out / "default-dark.png").read_bytes(), (out / "background.png").read_bytes())
        self.assertNotEqual((out / "dock-dark.png").read_bytes(), (out / "dock-light.png").read_bytes())
        for theme, lights in (("dark", False), ("light", False), ("dock-dark", True), ("dock-light", True)):
            files = {path.name for path in (out / theme).glob("*.png")}
            self.assertEqual(files, expected_buttons(lights), theme)
            for path in (out / theme).glob("*.png"):
                validate_png(path, (64, 64))
        check_cursor_directory(out / "cursors")
        for name in ("iconify-active.png", "close-inactive.png"):
            self.assertNotEqual((out / "dark" / name).read_bytes(), (out / "light" / name).read_bytes())

    def test_background_matches_grub_logo(self):
        with tempfile.TemporaryDirectory(dir=self.root) as tmp:
            generated = Path(tmp) / "background.png"
            self.run_tool("columns", 1920, 1080, generated, "dim")
            width, height, compressed = png_metadata(generated)
            self.assertEqual((width, height), (1920, 1080))
            self.assertGreater(len(compressed), 10000)
            self.assertEqual(png_metadata(GRUB_BACKGROUND)[:2], (1920, 1080))
            self.assertTrue(images_equal(generated, GRUB_BACKGROUND),
                            "background.png does not match docs/logo/grub-1920x1080.png")

    def test_recipe_build_commands_match_generators(self):
        build = RECIPE.read_text().split("build() {", 1)[1].split("package() {", 1)[0]
        commands = [line.strip() for line in build.splitlines() if line.strip().startswith("./")]
        self.assertEqual(commands, [
            "./columns 2560 1440 default-dark.png",
            "./columns 2560 1440 default-light.png light",
            "./columns 1920 1080 background.png dim",
            "./cursors.bin cursors",
            "./dunes 2560 1440 dock-dark.png",
            "./dunes 2560 1440 dock-light.png light",
            "./buttons dark e3e8f0 7f899a",
            "./buttons light 1b2027 7a8494",
            "./buttons dock-dark ececee 55555a lights",
            "./buttons dock-light 1d1d1f c9c9ce lights",
        ])
        self.assertIn('mkdir -p "$SRC/out/cursors"', build)
        self.assertIn("mkdir dark light dock-dark dock-light", build)

    def test_recipe_installs_expected_files(self):
        with tempfile.TemporaryDirectory(dir=self.root) as tmp:
            pkg = Path(tmp) / "pkg"
            result = self.run_package(pkg)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(install_tree_issues(pkg, self.small_out), [])
            for path in pkg.rglob("*.png"):
                validate_png(path, SMALL_SIZE if path.name in (
                    "default-dark.png", "default-light.png", "dock-dark.png", "dock-light.png",
                    "background.png") else (64, 64))
            check_cursor_directory(pkg / "usr/share/icons/Andesite/cursors")

    def test_mutated_install_rule_is_detected(self):
        original = RECIPE.read_text()
        mutated = original.replace("/usr/share/andesite/greeter", "/usr/share/andesite/boot")
        self.assertNotEqual(original, mutated)
        with tempfile.TemporaryDirectory(dir=self.root) as tmp:
            root = Path(tmp)
            recipe = root / "recipe.sh"
            recipe.write_text(mutated)
            pkg = root / "pkg"
            result = self.run_package(pkg, recipe=recipe)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            issues = install_tree_issues(pkg, self.small_out)
            self.assertTrue(any("usr/share/andesite/greeter/background.png" in issue for issue in issues), issues)
            self.assertTrue(any("usr/share/andesite/boot/background.png" in issue for issue in issues), issues)

    def test_mutated_png_output_is_rejected(self):
        good = (self.small_out / "default-dark.png").read_bytes()
        with tempfile.TemporaryDirectory(dir=self.root) as tmp:
            root = Path(tmp)
            truncated = root / "truncated.png"
            truncated.write_bytes(good[:len(good) // 2])
            with self.assertRaises(ValueError):
                validate_png(truncated, SMALL_SIZE)
            blank = root / "blank.png"
            write_blank_png(blank, *SMALL_SIZE)
            with self.assertRaises(ValueError):
                validate_png(blank, SMALL_SIZE)
            wrong_size = root / "wrong-size.png"
            write_blank_png(wrong_size, 8, 8)
            with self.assertRaises(ValueError):
                validate_png(wrong_size, SMALL_SIZE)

    def test_bad_arguments_and_missing_output_fail(self):
        with tempfile.TemporaryDirectory(dir=self.root) as tmp:
            root = Path(tmp)
            self.run_tool("columns", status=2)
            self.run_tool("columns", 64, 64, root / "x.png", "bogus", status=2)
            self.run_tool("dunes", 64, 64, root / "x.png", "bogus", status=2)
            self.run_tool("buttons", "dark", "ffffff", status=2)
            self.run_tool("cursors", status=2)
            missing = root / "missing"
            for name, args in (
                ("columns", (64, 64, missing / "x.png")),
                ("dunes", (64, 64, missing / "x.png")),
                ("buttons", (missing, "ffffff", "000000")),
                ("cursors", (missing,)),
            ):
                with self.subTest(tool=name):
                    result = self.run_tool(name, *args, status=1)
                    self.assertTrue(result.stderr.strip())


def run_generator(binaries, name, *args):
    result = subprocess.run([str(binaries[name]), *map(str, args)],
                            capture_output=True, text=True, timeout=60)
    if result.returncode:
        raise AssertionError(f"{name} failed ({result.returncode}):\n{result.stdout}{result.stderr}")
    return result


def generate_out(out, binaries, size):
    out = Path(out)
    out.mkdir(parents=True)
    width, height = size
    run_generator(binaries, "columns", width, height, out / "default-dark.png")
    run_generator(binaries, "columns", width, height, out / "default-light.png", "light")
    run_generator(binaries, "columns", width, height, out / "background.png", "dim")
    run_generator(binaries, "dunes", width, height, out / "dock-dark.png")
    run_generator(binaries, "dunes", width, height, out / "dock-light.png", "light")
    (out / "cursors").mkdir()
    run_generator(binaries, "cursors", out / "cursors")
    for theme in THEMES:
        (out / theme).mkdir()
    run_generator(binaries, "buttons", out / "dark", "e3e8f0", "7f899a")
    run_generator(binaries, "buttons", out / "light", "1b2027", "7a8494")
    run_generator(binaries, "buttons", out / "dock-dark", "ececee", "55555a", "lights")
    run_generator(binaries, "buttons", out / "dock-light", "1d1d1f", "c9c9ce", "lights")
    return out


if __name__ == "__main__":
    unittest.main()
