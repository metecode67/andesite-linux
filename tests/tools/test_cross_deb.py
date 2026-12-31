import gzip
import hashlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/cross"))
from deb import check_release, data_member, download, resolve, compare
from test_cross_store import payload
from store import Store
from packages import change


class DebianTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.path = Path(temp.name) / "test"

    def test_signature_failure_stops_before_parsing(self):
        self.path.write_text("Origin: Debian\n")
        with patch("deb.subprocess.run", side_effect=subprocess.CalledProcessError(1, "gpgv")):
            with self.assertRaises(subprocess.CalledProcessError):
                check_release(self.path, "keys", "Debian", "trixie", "stable", 120)

    def test_no_valid_signer(self):
        with patch("deb.subprocess.run", return_value=subprocess.CompletedProcess([], 0, b"")):
            with self.assertRaises(ValueError):
                check_release(self.path, "keys", "Debian", "trixie", "stable", 120)

    def test_bad_hash_size_and_transport(self):
        for size, digest in [(1, "0" * 64), (2, hashlib.sha256(b"x").hexdigest()),
                             (1, ""), (1, None)]:
            response = io.BytesIO(b"x")
            response.geturl = lambda: "https://example.org/a"
            with self.subTest(digest=digest), patch("deb.urlopen", return_value=response), self.assertRaises(ValueError):
                download("https://example.org/a", self.path, size, digest)
        with self.assertRaises(ValueError):
            download("http://example.org/a", self.path, 1024, "0" * 64)

    @patch("packages.os.geteuid", return_value=1000)
    def test_service_dependency_cannot_be_promoted_to_application(self, _uid):
        store = Store(self.path.parent / "private")
        data = {p: {"Version": "1", "SHA256": p} for p in ("app", "svc", "libc6")}
        data["app"]["Depends"] = "svc"

        def fake_fetch(work, pkg, rec):
            name = "usr/lib/systemd/system/test.service" if pkg == "svc" else "bin/" + pkg
            path = work / pkg
            path.write_bytes(payload((name, b"test")).read())
            return path

        with patch("packages.fetch", side_effect=fake_fetch), patch(
                "packages.data_member", side_effect=lambda path: path.open("rb")):
            with self.assertRaisesRegex(ValueError, "system service"):
                change(store, "install", "svc", data)
            original = change(store, "install", "app", data)
            with self.assertRaisesRegex(ValueError, "system service"):
                change(store, "install", "svc", data)
            self.assertEqual(store.read(), original)
            change(store, "remove", "app")
            self.assertFalse(store.path.exists())

    def test_only_data_member(self):
        def member(name, data):
            return (f"{name:<16}{0:<12}{0:<6}{0:<6}{0:<8}{len(data):<10}\x60\n".encode()
                    + data + b"\n" * (len(data) % 2))
        archive = payload(("bin/p", b"yes")).read()
        self.path.write_bytes(b"!<arch>\n" + member("debian-binary", b"2.0\n")
                              + member("control.tar.gz", b"bad script")
                              + member("data.tar.gz", gzip.compress(archive)))
        with data_member(self.path) as stream:
            self.assertEqual(gzip.decompress(stream.read()), archive)

    def test_dependency_closure(self):
        index = {
            "app": {"Version": "1", "Depends": "missing | lib:any (>= 1.1), lib",
                    "Pre-Depends": "first"},
            "lib": {"Version": "1.10", "Depends": "app"},
            "first": {"Version": "1"},
        }
        self.assertEqual(set(resolve(index, ["app"])), set(index))
        index["lib"]["Version"] = "1.1~rc1"
        with self.assertRaises(ValueError):
            resolve(index, ["app"])
        with self.assertRaises(ValueError):
            resolve({"systemd": {"Version": "1"}}, ["systemd"])

    def test_version_order(self):
        for a, b in [("1~beta", "1"), ("1.9", "1.10"), ("9", "1:1"),
                     ("1:2-4", "1:2-10"), ("2.1-1", "2.1-1+b1")]:
            self.assertLess(compare(a, b), 0)
        self.assertEqual(compare("1.00", "1.0-0"), 0)

    def test_mandatory_package_satisfies_later_alternative(self):
        index = {"office": {"Version": "1", "Depends": "core, addon"},
                 "addon": {"Version": "1", "Depends": "headless | core (= 1)"},
                 "core": {"Version": "1"}, "headless": {"Version": "1"}}
        self.assertNotIn("headless", resolve(index, ["office"]))

    @patch("packages.os.geteuid", return_value=1000)
    def test_real_tree_update_and_offline_removal(self, _uid):
        store = Store(self.path.parent / "private")
        data = {p: {"Version": "1", "SHA256": p} for p in ("one", "two", "libc6")}

        def fake_fetch(work, pkg, rec):
            path = work / pkg
            path.write_bytes(payload(("bin/" + pkg, rec["Version"].encode())).read())
            return path

        with patch("packages.fetch", side_effect=fake_fetch), patch(
                "packages.data_member", side_effect=lambda path: path.open("rb")):
            change(store, "install", "one", data)
            change(store, "install", "two", data)
            data["one"] = {"Version": "2", "SHA256": "changed"}
            change(store, "update", "one", data)
            files = store.current / "files/bin"
            self.assertEqual((files / "one").read_bytes(), b"2")
            data["one"]["Version"] = "1"
            with self.assertRaisesRegex(ValueError, "downgrade"):
                change(store, "update", "one", data)
        change(store, "remove", "one")
        self.assertFalse((files / "one").exists())
        self.assertTrue((files / "libc6").exists())
        change(store, "remove", "two")
        self.assertFalse(store.path.exists())

    def test_root_is_refused_before_network_access(self):
        with patch("packages.os.geteuid", return_value=0), self.assertRaises(PermissionError):
            change(Store(self.path), "install", "htop")


if __name__ == "__main__":
    unittest.main()
