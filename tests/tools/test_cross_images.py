import io
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/cross"))
import images


class ImageTest(unittest.TestCase):
    def fixture(self):
        h = bytearray(256)
        h[:6] = b"\x7fELF\x02\x01"
        h[8:11] = b"AI\x02"
        h[18:20] = b"\x3e\x00"
        struct.pack_into("<Q", h, 40, 64)
        struct.pack_into("<HH", h, 58, 64, 1)
        h[70:74] = b"hsqs"  # the runtime itself can contain the magic
        h[128:132] = b"hsqs"
        return h

    def test_payload_boundary(self):
        self.assertEqual(images.offset(io.BytesIO(self.fixture())), 128)

    def test_invalid_images_never_execute(self):
        for field in [0, 8, 10, 18, 40, 58, 60, 128]:
            h = self.fixture()
            h[field] ^= 1
            with self.subTest(field=field), self.assertRaises(ValueError):
                images.offset(io.BytesIO(h))
        with self.assertRaises(ValueError):
            images.offset(io.BytesIO(self.fixture()[:160]))

    def test_no_privileged_open(self):
        with patch("images.os.geteuid", return_value=0), self.assertRaises(PermissionError):
            images.run_image(Path("example.AppImage"))

    def test_private_apprun_keeps_its_own_executable_path(self):
        with tempfile.TemporaryDirectory() as tmp:
            entry = Path(tmp) / "AppRun"
            header = self.fixture()
            struct.pack_into("<Q", header, 32, 64)
            struct.pack_into("<HH", header, 54, 56, 1)
            struct.pack_into("<I", header, 64, 3)
            entry.write_bytes(header)
            self.assertFalse(images.bind_entry(entry, "/test/loader"))
            entry.with_name("AppRun.env").touch()
            self.assertTrue(images.bind_entry(entry, "/test/loader"))
            updated = entry.read_bytes()
            self.assertEqual(struct.unpack_from("<Q", updated, 72)[0], len(header))
            self.assertEqual(updated[len(header):], b"/test/loader\0")

    def test_extraction_uses_open_file_and_rejects_external_entry(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            loader = root / "current/files/usr/lib" / images.ARCH / images.LOADER
            loader.parent.mkdir(parents=True)
            loader.touch()
            app = root / "sample.AppImage"
            app.write_bytes(self.fixture())
            targets = []

            def extract(argv, **kwargs):
                self.assertEqual(argv[0], "/usr/bin/unsquashfs")
                self.assertEqual(argv[argv.index("-offset") + 1], "128")
                self.assertTrue(Path(argv[-1]).samefile(app))
                folder = Path(argv[-2])
                folder.mkdir()
                (folder / "AppRun").symlink_to(app)
                targets.append(folder)

            with patch("images.directory", return_value=root), patch("images.os.geteuid", return_value=1000), \
                    patch("images.subprocess.run", side_effect=extract):
                with self.assertRaisesRegex(ValueError, "outside"):
                    images.run_image(app)
            self.assertFalse(targets[0].exists())


if __name__ == "__main__":
    unittest.main()
