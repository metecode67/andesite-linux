#!/usr/bin/env python3
"""Tests of andesite-appimage, with small images made here. Needs squashfs-tools and a C library's loader to pretend with."""
import hashlib
import errno
import json
import os
import shutil
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

TOP = Path(__file__).resolve().parents[2]
sys.dont_write_bytecode = True
sys.path.insert(0, str(TOP / "src/debian"))
import appimage  # noqa: E402

ENTRY = """[Desktop Entry]
Type=Application
Name=Sea Chart
Name[tr]=Deniz Haritası
Comment=Find the way
Exec=chart --quiet "two words" %F
TryExec=chart
Icon=chart
Categories=Utility;
MimeType=text/plain;
Actions=new;
DBusActivatable=true
X-AppImage-Version=2.1

[Desktop Action new]
Name=New
Exec=chart --new
"""


def elf(image=b"AI\2", machine=62, update=b"", interpreter=b""):
    """A program with one segment and the sections of an AppImage."""
    strings = b"\0.shstrtab\0.upd_info\0"
    data = interpreter + b"\0" + strings + update + b"\0"
    at = 64 + 56
    shoff = at + len(data)
    head = b"\x7fELF\2\1\1\0" + image.ljust(8, b"\0") + struct.pack("<HHIQQQIHHHHHH", 2, machine, 1, 0, 64, shoff, 0, 64, 56, 1 if interpreter else 0, 64, 3, 1)
    segment = struct.pack("<IIQQQQQQ", 3, 4, at, 0, 0, len(interpreter) + 1, 0, 1)
    section = lambda name, offset, size: struct.pack("<IIQQQQIIQQ", name, 1, 0, 0, offset, size, 0, 0, 1, 0)
    begin = at + len(interpreter) + 1
    return head + segment + data + section(0, 0, 0) + section(1, begin, len(strings)) + section(11, begin + len(strings), len(update) + 1)


class AppImages(unittest.TestCase):
    def setUp(self):
        t = tempfile.TemporaryDirectory(prefix="andesite appimage.")
        self.addCleanup(t.cleanup)
        self.t = Path(t.name)
        self.env = dict(os.environ, XDG_DATA_HOME=str(self.t / "data"), XDG_CACHE_HOME=str(self.t / "cache"), HOME=str(self.t))
        for k, v in dict(DATA=self.t / "data", CACHE=self.t / "cache", APPS=self.t / "data/andesite/appimages", ENTRIES=self.t / "data/applications").items():
            p = mock.patch.object(appimage, k, v)
            p.start()
            self.addCleanup(p.stop)
        self.image = self.make("Chart.AppImage")

    def make(self, name, entry=ENTRY, files=(), links=(("chart.png", "usr/share/chart.png"), (".DirIcon", "chart.png")), **kw):
        d = self.t / f"{name}.d"
        (d / "usr/share").mkdir(parents=True, exist_ok=True)
        (d / "AppRun").write_text('#!/bin/sh\necho "$APPDIR" "$@" "[$APPIMAGE]"\n')
        (d / "AppRun").chmod(0o755)
        (d / "usr/share/chart.png").write_bytes(b"\x89PNG icon")
        if entry:
            (d / "chart.desktop").write_text(entry)
        for path, text in files:
            (d / path).write_text(text)
        for path, target in links:
            (d / path).unlink(missing_ok=True)
            (d / path).symlink_to(target)
        sq = self.t / f"{name}.sq"
        sq.unlink(missing_ok=True)
        subprocess.run(["mksquashfs", str(d), str(sq), "-quiet", "-no-progress", "-all-root"], check=True, stdout=subprocess.DEVNULL)
        out = self.t / name
        out.write_bytes(elf(**kw) + sq.read_bytes())
        return out

    def run_tool(self, *args, ok=True):
        r = subprocess.run([sys.executable, "-I", str(TOP / "src/debian/appimage.py"), *map(str, args)], env=self.env, capture_output=True, text=True)
        self.assertEqual(r.returncode == 0, ok, r.stdout + r.stderr)
        return r.stdout + r.stderr

    def test_describe(self):
        elf_, about = appimage.peek(self.image)
        self.assertEqual((about["id"], about["name"], about["version"], about["summary"]), ("sea-chart", "Sea Chart", "2.1", "Find the way"))
        self.assertEqual(Path(about["icon"]).read_bytes(), b"\x89PNG icon")
        self.assertFalse(appimage.APPS.exists())

    def test_add_start_remove(self):
        before = {p for p in self.t.rglob("*")}
        self.assertEqual(appimage.add(self.image), "sea-chart")
        text = (appimage.ENTRIES / "appimage-sea-chart.desktop").read_text()
        run = appimage.APPS / "sea-chart/run"
        self.assertIn(f'Exec="{run}" --quiet "two words" %F\n', text)
        self.assertIn(f'Exec="{run}" --new\n', text)
        self.assertIn("Name[tr]=Deniz Haritası\n", text)
        for gone in ("TryExec", "DBusActivatable"):
            self.assertNotIn(gone, text)
        out = subprocess.run([str(run), "a b"], capture_output=True, text=True, env=dict(self.env, APPIMAGE="old")).stdout
        self.assertEqual(out, f"{appimage.APPS}/sea-chart/app a b []\n")
        self.assertIn("appimage-sea-chart\tappimage-sea-chart.desktop\tSea Chart\tFind the way\tUtility;\t", self.run_tool("--porcelain", "list"))
        # the same file starts at once, also after it was moved; another one asks
        moved = self.image.rename(self.t / "moved")
        self.assertIn(" x []", self.run_tool("open", moved, "x"))
        self.assertIsNone(appimage.installed_from(self.make("Other", ENTRY + "#\n")))
        self.run_tool("remove", "sea-chart")
        left = {p for p in self.t.rglob("*") if "ache" not in str(p) and "ther" not in p.name and "Other" not in str(p)} - before
        self.assertEqual({p.name for p in left}, {"data", "andesite", "appimages", "applications", "moved"} | ({"mimeinfo.cache"} if left & {appimage.ENTRIES / "mimeinfo.cache"} else set()))
        self.run_tool("remove", "sea-chart", ok=False)
        self.run_tool("remove", "../../x", ok=False)

    def test_windows_programs(self):
        file, tools = self.t / "Setup.exe", self.t / "tools"
        file.write_bytes(b"MZ and more")
        tools.mkdir()
        for name in ("andesite-software", "wine"):
            (tools / name).write_text(f'#!/bin/sh\necho {name} "$@"\n')
            (tools / name).chmod(0o755)
            with mock.patch.dict(self.env, PATH=f"{tools}:/bin:/usr/bin") if name == "wine" else mock.patch.dict(self.env, PATH=str(tools)):
                if name == "andesite-software":  # Wine is not here yet
                    (tools / "sh").symlink_to("/bin/sh")
                    self.assertEqual(self.run_tool("open", file), "andesite-software --details debian-wine\n")
                else:
                    self.assertEqual(self.run_tool("open", file, "/S"), f"wine start /unix {file} /S\n")

    def test_starter_for_electron(self):
        """What a .deb file's program gets: nothing more than its own words, unless the session found no 3D."""
        for value, more in ((None, ""), ("", ""), ("0", ""), ("False", ""), ("no", ""), ("1", "|--ozone-platform=x11|--disable-gpu"), ("true", "|--ozone-platform=x11|--disable-gpu")):
            env = {k: v for k, v in self.env.items() if k != "LIBGL_ALWAYS_SOFTWARE"} | ({} if value is None else {"LIBGL_ALWAYS_SOFTWARE": value})
            out = subprocess.run(["sh", str(TOP / "packages/quarry-debian/andesite-electron"), "printf", "%s|", "a b", "", "$HOME"], env=env, capture_output=True, text=True).stdout
            with self.subTest(value):
                self.assertEqual(out, "a b||$HOME|" + "".join(f"{x}|" for x in more.split("|")[1:]))

    def test_electron_without_3d(self):
        """Its own way out can end without a window. Nothing changes for other programs, or where there is 3D."""
        run, env = appimage.APPS / "sea-chart/run", dict(self.env, LIBGL_ALWAYS_SOFTWARE="1")
        start = lambda env: subprocess.run([str(run), "x y"], capture_output=True, text=True, env=env).stdout.partition("/app ")[2]
        self.env.pop("LIBGL_ALWAYS_SOFTWARE", None)
        appimage.add(self.image)
        self.assertEqual(start(env), "x y []\n")
        appimage.add(self.make("Electron", files=[("chrome_100_percent.pak", "1")]))
        self.assertEqual(start(env), "--disable-gpu x y []\n")
        self.assertEqual(start(self.env), "x y []\n")

    def test_newer_one_replaces(self):
        appimage.add(self.image)
        appimage.add(self.make("New", ENTRY.replace("2.1", "3.0"), [("usr/new", "1")]))
        self.assertEqual(appimage.known()["sea-chart"]["version"], "3.0")
        self.assertTrue((appimage.APPS / "sea-chart/app/usr/new").exists())
        self.assertEqual(sorted(p.name for p in appimage.APPS.iterdir()), ["sea-chart"])

    def test_failed_replacement_keeps_the_installed_one(self):
        """The disk may be full, or the computer go off, at the very moment when one takes the place of the other."""
        i = appimage.add(self.image)
        new, other = self.make("New", ENTRY.replace("2.1", "3.0")), self.make("Other", ENTRY.replace("Sea Chart", "Other"))
        home, rename = appimage.APPS / i, os.rename

        def check():
            self.assertEqual(appimage.known()[i]["version"], "2.1")
            self.assertTrue((home / "run").is_file())
            self.assertEqual([p.name for p in appimage.APPS.glob(".*")], [])

        def fail(error):
            def f(src, dst):
                if dst == home and Path(src).name != "old":
                    raise error
                return rename(src, dst)
            return f

        full, cannot = OSError(errno.ENOSPC, "No space left on device"), OSError(errno.EINVAL, "no such call")
        with mock.patch.object(appimage, "exchange", side_effect=full), self.assertRaises(OSError):
            appimage.add(new)
        check()
        # a file system that cannot exchange two directories
        with mock.patch.object(appimage, "exchange", side_effect=cannot), mock.patch.object(os, "rename", fail(full)), self.assertRaises(OSError):
            appimage.add(new)
        check()
        # and the computer goes off there: the next change brings it back
        os.mkdir(appimage.APPS / ".new-x")
        rename(home, appimage.APPS / ".new-x/old")
        appimage.add(other)
        check()
        with mock.patch.object(appimage, "exchange", side_effect=cannot):
            appimage.add(new)
        self.assertEqual(appimage.known()[i]["version"], "3.0")
        self.assertEqual(sorted(p.name for p in appimage.APPS.iterdir()), ["other", i])
        # one whose removal was interrupted does not come back
        with mock.patch.object(shutil, "rmtree"):
            appimage.remove("other")
        appimage.add(new)
        self.assertEqual([p.name for p in appimage.APPS.iterdir()], [i])

    def test_interrupted(self):
        appimage.add(self.image)
        bad = self.make("Bad", ENTRY.replace("2.1", "3.0"))
        bad.write_bytes(bad.read_bytes()[:900])
        with self.assertRaises(ValueError):
            appimage.add(bad)
        with mock.patch.object(appimage, "describe", side_effect=KeyboardInterrupt), self.assertRaises(KeyboardInterrupt):
            appimage.add(self.make("Good"))
        self.assertEqual([p.name for p in appimage.APPS.iterdir()], ["sea-chart"])
        self.assertEqual(appimage.known()["sea-chart"]["version"], "2.1")
        (appimage.APPS / ".new-old").mkdir()  # power cut
        appimage.add(self.image)
        self.assertEqual([p.name for p in appimage.APPS.iterdir()], ["sea-chart"])

    def test_icon_outside_is_not_read(self):
        secret = self.t / "secret"
        secret.write_text("secret")
        about = appimage.peek(self.make("Out", links=(("chart.png", str(secret)), (".DirIcon", "../../../../../../.." + str(secret)))))[1]
        self.assertEqual(about["icon"], "")
        with self.assertRaises(ValueError):
            appimage.peek(self.make("Out2", entry="", links=(("x.desktop", str(secret)),)))

    def test_other_files(self):
        for name, data, why in (("text", b"hello" * 99, "not a program"), ("arm", elf(machine=183), "another kind"), ("one", elf(image=b"AI\1"), "old format"),
                                ("empty", elf(), "damaged")):
            (self.t / name).write_bytes(data)
            with self.subTest(name), self.assertRaisesRegex(ValueError, why):
                appimage.peek(self.t / name)
        (self.t / "tool").write_bytes(elf(image=b"", interpreter=b"/lib64/ld-linux-x86-64.so.2"))
        about = dict(x.split("\t") for x in self.run_tool("--porcelain", "info", self.t / "tool").splitlines())
        self.assertEqual((about["kind"], about["problem"]), ("program", "" if os.path.exists("/lib64/ld-linux-x86-64.so.2") else "runtime"))
        self.run_tool("add", self.t / "tool", ok=False)

    def test_32_bit_programs(self):
        path = b"/lib/ld-linux.so.2\0"
        head = b"\x7fELF\1\1\1".ljust(16, b"\0") + struct.pack("<HHIIIIIHHHHHH", 2, 3, 1, 0, 52, 0, 0, 52, 32, 1, 40, 0, 0)
        (self.t / "old").write_bytes(head + struct.pack("<IIIIIIII", 3, 84, 0, 0, len(path), 0, 4, 1) + path)
        about = dict(x.split("\t") for x in self.run_tool("--porcelain", "info", self.t / "old").splitlines())
        self.assertEqual((about["kind"], about["problem"]), ("program", "" if os.path.exists("/lib/ld-linux.so.2") else "runtime32"))

    def test_updates(self):
        image = self.make("Up", update=b"gh-releases-zsync|sea|chart|latest|Chart-*.AppImage.zsync")
        appimage.add(image)
        new = self.make("Chart-3.AppImage", ENTRY.replace("2.1", "3.0"))
        digest = hashlib.sha256(new.read_bytes()).hexdigest()
        release = lambda d, url="https://github.com/sea/chart/releases/download/3/Chart-3.AppImage": mock.patch.object(
            appimage, "urlopen", lambda *a, **k: mock.MagicMock(__enter__=lambda s: mock.Mock(read=lambda n: json.dumps({"assets": [
                {"name": "notes.txt"}, {"name": "Chart-3.AppImage", "digest": f"sha256:{d}", "browser_download_url": url, "size": 1}]}).encode())))
        curl = mock.patch.object(appimage.subprocess, "run", self.fake_curl(new))
        with release("0" * 64), curl, self.assertRaisesRegex(ValueError, "damaged"):
            appimage.update("sea-chart")
        with release(digest, "https://elsewhere.example/x"), curl, self.assertRaisesRegex(ValueError, "not where"):
            appimage.update("sea-chart")
        self.assertEqual(appimage.known()["sea-chart"]["version"], "2.1")
        with release(digest), curl:
            self.assertTrue(appimage.update("sea-chart"))
            self.assertEqual(appimage.known()["sea-chart"]["version"], "3.0")
            appimage.newer(appimage.known()["sea-chart"] | {"update": "gh-releases-zsync|sea|chart|latest|Chart-*.AppImage.zsync"})
        with self.assertRaisesRegex(ValueError, "does not say"):
            appimage.newer({"update": "guess"})

    def fake_curl(self, new):
        real = subprocess.run

        def run(argv, **kw):
            if argv[0] != "curl":
                return real(argv, **kw)
            Path(argv[argv.index("-o") + 1]).write_bytes(new.read_bytes())
        return run


if __name__ == "__main__":
    unittest.main()
