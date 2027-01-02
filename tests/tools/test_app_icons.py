#!/usr/bin/env python3
"""Tests of desktop_apps() and the app-icon package builder in tools/lib/andesite.py."""
import hashlib
import io
from pathlib import Path
import struct
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zlib
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "tools/lib"))
import andesite as a  # noqa: E402


def digest(data):
    return hashlib.sha256(data).hexdigest()


def png(size, rgb):
    """A small genuine RGB PNG, reproducible without Pillow or GTK."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    header = struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)
    rows = (b"\0" + bytes(rgb) * size) * size
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b"")


def svg(rgb):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" width="32" height="32" viewBox="0 0 32 32">'
            f'<rect width="32" height="32" fill="#{bytes(rgb).hex()}"/></svg>').encode()


class DesktopApps(unittest.TestCase):
    def test_entries_and_filtering(self):
        with tempfile.TemporaryDirectory() as tmp:
            tree = Path(tmp)
            apps = tree / "usr/share/applications"
            apps.mkdir(parents=True)
            (apps / "b.desktop").write_text(
                "[Desktop Entry]\n"
                "Type = Application\n"
                "Name = Bravo\n"
                "Comment = Has\ttab\n"
                "Categories = Utility;Game;\n"
                "Icon = bravo\n"
                "\n"
                "[Desktop Action new]\n"
                "Name = Ignored action\n"
                "Type = Application\n")
            (apps / "a.desktop").write_text(
                "# a comment\n"
                "[Desktop Entry]\n"
                "Type=Application\n"
                "Name=First name\n"
                "Name=Second name\n"
                "NoDisplay=false\n"
                "Hidden=false\n"
                "Comment=First\n"
                "Categories=Graphics;\n"
                "Icon=alpha\n")
            for name, text in {
                "hidden.desktop": "Type=Application\nName=Hidden\nHidden=true\n",
                "nodisplay.desktop": "Type=Application\nName=No display\nNoDisplay=true\n",
                "link.desktop": "Type=Link\nName=Link\nURL=https://example.invalid/\n",
                "noname.desktop": "Type=Application\nComment=No name\n",
                "other.txt": "Type=Application\nName=Text\n",
            }.items():
                (apps / name).write_text("[Desktop Entry]\n" + text)
            (apps / "sub").mkdir()
            (apps / "sub/nested.desktop").write_text("[Desktop Entry]\nType=Application\nName=Nested\n")

            self.assertEqual(a.desktop_apps(tree), [
                "a.desktop\tFirst name\tFirst\tGraphics\talpha",
                "b.desktop\tBravo\tHas tab\tUtility;Game\tbravo",
            ])
            self.assertEqual(a.desktop_apps(tree / "missing"), [])

    def test_APP_ICONS_name(self):
        self.assertEqual(a.APP_ICONS, "andesite-app-icons")


class AppIcons(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(prefix="andesite-app-icons.")
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.repo = self.base / "repo"
        self.repo.mkdir()
        self.work = self.base / "work"
        self.work.mkdir()
        self.packages = self.base / "packages"
        self.packages.mkdir()
        self.conf = a.distro_conf()
        self.patch = mock.patch.multiple(a, REPO=self.repo, WORK=self.work, PACKAGES=self.packages)
        self.patch.start()
        self.addCleanup(self.patch.stop)
        self.warnings = []
        w = mock.patch.object(a, "warn", side_effect=self.warnings.append)
        w.start()
        self.addCleanup(w.stop)

    def qpk(self, filename, name, version, base, files):
        manifest = "".join(
            f"f\t0644\t{len(data)}\t{digest(data)}\t{path}\n"
            for path, data in sorted(files.items()))
        info = (f"name = {name}\nversion = {version}\narch = {self.conf['DISTRO_ARCH']}\n"
                f"base = {base}\nsummary = test\nurl = https://example.invalid/\nlicense = MIT\n")
        raw = io.BytesIO()
        with tarfile.open(fileobj=raw, mode="w", format=tarfile.GNU_FORMAT) as tar:
            for path, data in ((".PKGINFO", info.encode()), (".FILES", manifest.encode()), *sorted(files.items())):
                m = tarfile.TarInfo(path)
                m.size, m.mode = len(data), 0o644
                tar.addfile(m, io.BytesIO(data))
        path = self.repo / filename
        with path.open("wb") as out:
            subprocess.run(["zstd", "-qc"], input=raw.getvalue(), stdout=out, check=True)
        return path

    def index(self, packages):
        blocks = []
        for p in packages:
            lines = [f"name = {p['name']}", f"version = {p['version']}", "arch = x86_64",
                     f"base = {p.get('base', p['name'])}", f"file = {p['file']}"]
            for app in p.get("apps", ()):
                lines.append(f"app = {app}")
            if "recipehash" in p:
                lines.append(f"recipehash = {p['recipehash']}")
            blocks.append("\n".join(lines))
        (self.repo / a.DB).write_text("\n\n".join(blocks) + "\n")

    def build(self):
        return a.build_app_icons()

    def read_member(self, qpk, path):
        r = subprocess.run(["tar", "-I", "zstd -dq", "-xOf", str(qpk), path],
                           stdout=subprocess.PIPE, check=True)
        return r.stdout

    def test_builds_best_icons_for_apps_and_subpackages(self):
        paint_128 = png(128, (220, 20, 40))
        term_pixmap = png(16, (20, 40, 220))
        term_64 = png(64, (20, 40, 220))
        sib_64 = png(64, (20, 180, 70))
        sib_scalable = svg((20, 180, 70))
        source = self.qpk("app-1.0-1.x86_64.qpk", "app", "1.0-1", "app", {
            "usr/share/icons/hicolor/128x128/apps/paint.png": paint_128,
            "usr/share/icons/hicolor/64x64/apps/term.png": term_64,
            "usr/share/pixmaps/term.png": term_pixmap,
            "usr/share/doc/paint.svg": svg((150, 50, 50)),
            "usr/share/icons/hicolor/64x64/apps/paint.png": png(64, (230, 210, 20)),
        })
        self.qpk("app-sub-1.0-1.x86_64.qpk", "app-sub", "1.0-1", "app", {
            "usr/share/icons/hicolor/64x64/apps/sib.png": sib_64,
            "usr/share/icons/hicolor/scalable/apps/sib.svg": sib_scalable,
            "usr/share/icons/hicolor/64x64/apps/sibdecoy.png": png(64, (230, 210, 20)),
        })
        apps = (
            "paint.desktop\tPaint\tDraw\tGraphics;\tpaint",
            "term.desktop\tTerm\tTerminal\tUtility;\tterm",
            "sib.desktop\tSibling\tFrom subpackage\tUtility;\tsib",
            "missing.desktop\tMissing\tNo icon\t\tnoicon",
            "bad/name.desktop\tBad\tBad id\t\tsomething",
            "notfive",
        )
        self.index([
            {"name": "app", "version": "1.0-1", "base": "app", "file": source.name, "apps": apps},
            {"name": "app-sub", "version": "1.0-1", "base": "app", "file": "app-sub-1.0-1.x86_64.qpk"},
        ])
        self.assertTrue(self.build())
        self.assertIn("app: no icon noicon for missing.desktop", self.warnings)
        name = a.package_file(a.APP_ICONS, "1.0-1", self.conf["DISTRO_ARCH"])
        built = self.repo / name
        self.assertTrue(built.is_file())
        info = a.parse_info(a.read_meta(built, ".PKGINFO"))
        self.assertEqual(info["name"], [a.APP_ICONS])
        self.assertEqual(info["version"], ["1.0-1"])
        self.assertEqual(self.read_member(built, "usr/share/andesite/app-icons/paint.png"), paint_128)
        self.assertEqual(self.read_member(built, "usr/share/andesite/app-icons/term.png"), term_64)
        self.assertEqual(self.read_member(built, "usr/share/andesite/app-icons/sib.svg"), sib_scalable)
        self.assertNotIn("usr/share/andesite/app-icons/missing.png", a.read_meta(built, ".FILES"))
        # The recipe hash covers the chosen output names and manifest hashes.
        expected = digest(f"paint.png {digest(paint_128)}\nterm.png {digest(term_64)}\nsib.svg {digest(sib_scalable)}\n".encode())
        self.assertEqual(info["recipehash"], [expected])

        # A second run with the same contents and the old package in the index changes nothing.
        self.index([
            {"name": "app", "version": "1.0-1", "base": "app", "file": source.name, "apps": apps},
            {"name": "app-sub", "version": "1.0-1", "base": "app", "file": "app-sub-1.0-1.x86_64.qpk"},
            {"name": a.APP_ICONS, "version": "1.0-1", "base": a.APP_ICONS, "file": name,
             "recipehash": info["recipehash"][0]},
        ])
        old_bytes = built.read_bytes()
        self.assertFalse(self.build())
        self.assertEqual(built.read_bytes(), old_bytes)

        # Changing an icon's content makes a new release and removes the old package.
        self.qpk("app-1.0-1.x86_64.qpk", "app", "1.0-1", "app", {
            "usr/share/icons/hicolor/128x128/apps/paint.png": paint_128,
            "usr/share/icons/hicolor/64x64/apps/term.png": png(64, (100, 40, 220)),
            "usr/share/pixmaps/term.png": term_pixmap,
        })
        self.assertTrue(self.build())
        new_name = a.package_file(a.APP_ICONS, "1.0-2", self.conf["DISTRO_ARCH"])
        self.assertTrue((self.repo / new_name).is_file())
        self.assertFalse(built.exists())
        new_info = a.parse_info(a.read_meta(self.repo / new_name, ".PKGINFO"))
        self.assertEqual(new_info["version"], ["1.0-2"])
        self.assertEqual(self.read_member(self.repo / new_name, "usr/share/andesite/app-icons/term.png"), png(64, (100, 40, 220)))

    def test_explicit_icon_paths(self):
        # Icon values may be absolute filenames instead of theme names. The
        # exact archive member must win over another icon with the same stem.
        desktop_root = self.base / "desktop"
        desktop = desktop_root / "usr/share/applications"
        desktop.mkdir(parents=True)
        (desktop / "paint.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Paint\n"
            "Icon=/usr/share/pixmaps/paint.png\n")
        (desktop / "sibling.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Sibling\n"
            "Icon=/usr/share/icons/hicolor/scalable/apps/sibling.svg\n")
        apps = a.desktop_apps(desktop_root)
        src = self.qpk("app-1.0-1.x86_64.qpk", "app", "1.0-1", "app", {
            "usr/share/pixmaps/paint.png": png(16, (220, 20, 40)),
            "usr/share/icons/hicolor/128x128/apps/paint.png": png(128, (40, 20, 220)),
        })
        sib = self.qpk("app-sub-1.0-1.x86_64.qpk", "app-sub", "1.0-1", "app", {
            "usr/share/icons/hicolor/scalable/apps/sibling.svg": svg((20, 180, 70)),
        })
        self.index([
            {"name": "app", "version": "1.0-1", "base": "app", "file": src.name, "apps": apps},
            {"name": "app-sub", "version": "1.0-1", "base": "app", "file": sib.name},
        ])
        self.assertTrue(self.build())
        built = self.repo / a.package_file(a.APP_ICONS, "1.0-1", self.conf["DISTRO_ARCH"])
        self.assertEqual(self.read_member(built, "usr/share/andesite/app-icons/paint.png"),
                         png(16, (220, 20, 40)))
        self.assertEqual(self.read_member(built, "usr/share/andesite/app-icons/sibling.svg"),
                         svg((20, 180, 70)))

    def test_no_icons_builds_nothing(self):
        source = self.qpk("app-1.0-1.x86_64.qpk", "app", "1.0-1", "app", {
            "usr/share/pixmaps/other.png": png(16, (100, 100, 100)),
        })
        self.index([{"name": "app", "version": "1.0-1", "base": "app", "file": source.name,
                     "apps": ("paint.desktop\tPaint\tDraw\tGraphics;\tpaint",)}])
        self.assertFalse(self.build())
        self.assertEqual(list(self.repo.glob(f"{a.APP_ICONS}-*.qpk")), [])
        self.assertEqual(self.warnings, ["app: no icon paint for paint.desktop"])


if __name__ == "__main__":
    unittest.main()
