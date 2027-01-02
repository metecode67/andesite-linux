"""Foreign search returns up to the cap of eligible, not hidden native, names."""
import contextlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "src/debian"))
from archive import I386, Catalogue
import command
from resolve import NATIVE


class NativeSearch(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="quarry-search.")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.path = self.root / "catalogue.db"
        cat = Catalogue(self.path, readonly=False)
        self.names = [f"sample-foreign-application-{n:02d}" for n in range(65)]
        self.hidden = ["bash", "dbus", "hicolor-icon-theme"]
        self.assertTrue(all(n in NATIVE for n in self.hidden))

        def add(name, version="1.0-1", summary="Needle Blue", part="main"):
            record = {"Package": name, "Architecture": "amd64", "Version": version,
                      "Description": summary, "Filename": f"pool/{name}.deb",
                      "Section": "utils", "Size": "1", "SHA256": "0" * 64}
            cat.add(io.StringIO("".join(f"{k}: {v}\n" for k, v in record.items()) + "\n"),
                    "https://example.invalid", part, part)

        for name in self.hidden:
            add(name)
        for i, name in enumerate(self.names):
            add(name, summary="Needle Blue" if i % 2 == 0 else "Needle Green")
        add("needle-tool", version="1.0-9")
        add("needle-tool", version="2:1.0-1", summary="Needle Blue Newer", part="security")
        add("literal-finder", summary="A literal %_ query can't be wider")
        add("literal-control", summary="A literal query can be wider")
        cat.set_meta("title", "Fixture")
        cat.finish()
        cat.db.close()
        info = self.root / "installed/debian-needle-tool/info"
        info.parent.mkdir(parents=True)
        info.write_text("debversion = 1.0-9\n")

    def search(self, *words, porcelain=True):
        out = io.StringIO()
        args = ["quarry-debian", *(["--porcelain"] if porcelain else []), "search", *words]
        with patch.object(command, "CATALOGUE", self.path), patch.object(command, "INSTALLED", self.root / "installed"), \
                patch.object(sys, "argv", args), contextlib.redirect_stdout(out):
            command.main()
        return out.getvalue()

    def test_cli_cap_applies_after_native_filter_and_keeps_latest(self):
        rows = [line.split("\t") for line in self.search("NEEDLE").splitlines()]
        self.assertEqual(len(rows), 60)
        self.assertEqual([r[1] for r in rows], ["debian-needle-tool"] + ["debian-" + n for n in self.names[:59]])
        self.assertEqual(rows[0], ["package", "debian-needle-tool", "2:1.0-1", "1.0-9", "utils", "Needle Blue Newer"])
        self.assertEqual(len({r[1] for r in rows}), 60)
        self.assertFalse(any(r[1].removeprefix("debian-") in NATIVE for r in rows))

    def test_plain_and_porcelain_multiword_search_agree(self):
        names = ["needle-tool", *self.names[::2]]
        rows = [line.split("\t") for line in self.search("needle", "BLUE").splitlines()]
        self.assertEqual([r[1] for r in rows], ["debian-" + n for n in names])
        plain = self.search("needle", "BLUE", porcelain=False)
        self.assertEqual([line.split()[0] for line in plain.splitlines() if not line.startswith(" ")],
                         ["debian-" + n for n in names])
        self.assertIn("debian-needle-tool 2:1.0-1 [installed]\n    Needle Blue Newer\n", plain)

    def test_literal_search_terms_still_match_literally(self):
        for words in (("%_",), ("can't",), ("literal", "%_")):
            with self.subTest(words=words):
                rows = self.search(*words).splitlines()
                self.assertEqual(len(rows), 1)
                self.assertTrue(rows[0].startswith("package\tdebian-literal-finder\t"))
        self.assertEqual(self.search("no-match"), "")

    def test_empty_word_and_missing_argument_behavior(self):
        # An explicitly empty word still matches every record, with the same
        # name ordering and cap, except that hidden names no longer take slots.
        rows = [r.split("\t")[1] for r in self.search("").splitlines()]
        names = sorted(["needle-tool", "literal-finder", "literal-control", *self.names], key=lambda n: (len(n), n))
        self.assertEqual(rows, ["debian-" + n for n in names[:60]])
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as e:
            self.search()
        self.assertEqual(e.exception.code, 2)

    def test_32bit_native_names_do_not_take_slots_but_real_variants_remain(self):
        # A catalogue that has fetched the optional 32-bit index contains
        # prefixed names, including packages the resolver treats as native.
        cat = Catalogue(self.path, readonly=False)

        def add32(name, version="1.0-1", part="main i386"):
            record = {"Package": name, "Architecture": "i386", "Version": version,
                      "Description": "Needle Blue", "Filename": f"pool/{name}.deb",
                      "Section": "utils", "Size": "1", "SHA256": "0" * 64}
            cat.add(io.StringIO("".join(f"{k}: {v}\n" for k, v in record.items()) + "\n"),
                    "https://example.invalid", "main", part, i386=True)

        hidden32 = ["bash", "dbus", "fontconfig"]
        self.assertTrue(all(n in NATIVE for n in hidden32))
        for name in hidden32:
            add32(name)
        # An exact native-name exclusion must not hide a real 32-bit library
        # or another package whose name merely starts like a native one.
        real32 = [I386 + "libsample", I386 + "bash-extension"]
        add32("libsample", "1.0-9")
        add32("libsample", "2:1.0-1", "security i386")
        add32("bash-extension")
        cat.finish()
        self.assertEqual(set(r["name"] for r in cat.search([I386])),
                         {I386 + n for n in hidden32} | set(real32))
        cat.db.close()

        rows = [line.split("\t") for line in self.search("needle").splitlines()]
        eligible = ["needle-tool", *self.names, *real32]
        eligible.sort(key=lambda name: ("needle" not in name, len(name), name))
        self.assertEqual([r[1] for r in rows], ["debian-" + n for n in eligible[:60]])
        self.assertEqual(len(rows), 60)
        rows32 = [line.split("\t") for line in self.search(I386).splitlines()]
        self.assertEqual([r[1] for r in rows32], ["debian-" + n for n in sorted(real32, key=lambda n: (len(n), n))])
        self.assertEqual(next(r[2] for r in rows32 if r[1] == "debian-" + I386 + "libsample"), "2:1.0-1")
        plain = self.search(I386, porcelain=False)
        self.assertEqual([line.split()[0] for line in plain.splitlines() if not line.startswith(" ")],
                         [r[1] for r in rows32])

    def test_catalogue_default_limit_and_exclusion(self):
        cat = Catalogue(self.path)
        self.addCleanup(cat.db.close)
        # Generic catalogue queries without exclusion keep the old behavior.
        self.assertEqual([r["name"] for r in cat.search(["needle"], limit=4)],
                         ["needle-tool", "bash", "dbus", "hicolor-icon-theme"])
        self.assertEqual([r["name"] for r in cat.search(["needle"], limit=4, exclude=self.hidden)],
                         ["needle-tool", *self.names[:3]])
        self.assertEqual(cat.search(["needle"], limit=0, exclude=self.hidden), [])


if __name__ == "__main__":
    unittest.main()
