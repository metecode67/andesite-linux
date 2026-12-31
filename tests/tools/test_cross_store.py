import io
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/cross"))
from store import Store, unpack


def payload(*items):
    data = io.BytesIO()
    with tarfile.open(fileobj=data, mode="w") as archive:
        for name, value in items:
            member = tarfile.TarInfo(name)
            member.mode = 0o6755
            if isinstance(value, str):
                member.type = tarfile.SYMTYPE
                member.linkname = value
            elif isinstance(value, bytes):
                member.size = len(value)
            else:
                member.type = value[0]
                member.linkname = value[1]
            archive.addfile(member, io.BytesIO(value) if isinstance(value, bytes) else None)
    data.seek(0)
    return data


class StoreTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.home = Path(scratch.name)
        self.root = self.home / "files"
        self.root.mkdir()
        self.store = Store(self.home / "test")

    def test_host_paths_and_special_files(self):
        for item in [("../bad", b""), ("/etc/bad", b""), ("bin/bad", "../../bad"),
                     ("bad", (tarfile.FIFOTYPE, "")), ("bad", (tarfile.LNKTYPE, "../bad"))]:
            with self.subTest(item=item), self.assertRaises(ValueError):
                unpack(payload(item), self.root)
        self.assertFalse((self.home / "bad").exists())

    def test_no_write_through_links_or_duplicates(self):
        unpack(payload(("lib/file", b"ok"), ("usr/lib", "/lib")), self.root)
        self.assertEqual((self.root / "usr/lib/file").read_bytes(), b"ok")
        self.assertEqual((self.root / "lib/file").stat().st_mode & 0o7777, 0o755)
        for name in ("usr/lib/other", "lib/file", "lib/file/nested"):
            with self.assertRaises(ValueError):
                unpack(payload((name, b"overwrite")), self.root)
        self.assertEqual((self.root / "lib/file").read_bytes(), b"ok")

    def test_upgrade_interrupt_and_removal(self):
        def install(root, previous):
            return unpack(payload(("bin/p", b"old")), root)

        self.store.change(install)
        active = self.store.path / "current/files/bin/p"

        def interrupted(root, previous):
            self.assertEqual(previous, ["bin/p"])
            unpack(payload(("bin/p", b"broken")), root)
            self.assertEqual(active.read_bytes(), b"old")
            raise KeyboardInterrupt()

        with self.assertRaises(KeyboardInterrupt):
            self.store.change(interrupted)
        self.assertEqual(active.read_bytes(), b"old")
        orphan = self.store.path / "gen-dead"
        orphan.mkdir()
        self.store.change(lambda root, old: unpack(payload(("bin/p", b"new")), root))
        self.assertFalse(orphan.exists())
        self.assertEqual(active.read_bytes(), b"new")
        self.store.change(lambda root, old: {})
        self.assertFalse(self.store.path.exists())

    def test_foreign_directory_untouched(self):
        self.store.path.mkdir()
        precious = self.store.path / "gen-other"
        precious.mkdir()
        with self.assertRaises(ValueError):
            self.store.change(lambda *_: {})
        self.assertTrue(precious.exists())

    def test_cross_package_collision_keeps_active_tree(self):
        def install(root, previous):
            return unpack(payload(("bin/cmd", b"old")), root)

        self.store.change(install)
        def conflict(root, previous):
            install(root, previous)
            return unpack(payload(("bin/cmd", b"collision")), root)
        with self.assertRaisesRegex(ValueError, "conflict"):
            self.store.change(conflict)
        self.assertEqual((self.store.current / "files/bin/cmd").read_bytes(), b"old")

    def test_hardlink_cannot_follow_symlink(self):
        unpack(payload(("lib/one", b"file"), ("lib/two", (tarfile.LNKTYPE, "lib/one")),
                       ("link", "lib/one")), self.root)
        self.assertTrue((self.root / "lib/one").samefile(self.root / "lib/two"))
        with self.assertRaises(ValueError):
            unpack(payload(("bin/three", (tarfile.LNKTYPE, "link"))), self.root)


if __name__ == "__main__":
    unittest.main()
