"""Foreign info estimates selected archive conversions without doing any of them."""
import contextlib
import io
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

from test_debian import deb
from archive import Catalogue
import command
import worker


class InfoEstimates(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="quarry-info.")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.path = self.root / "catalogue.db"
        self.installed = self.root / "installed"
        cat = Catalogue(self.path, readonly=False)

        def add(name, version="1.0-1", size=100, disk=10, depends=""):
            record = {"Package": name, "Architecture": "amd64", "Version": version,
                      "Description": "Fixture", "Filename": f"pool/{name}.deb",
                      "Section": "utils", "Size": str(size), "Installed-Size": str(disk),
                      "SHA256": "0" * 64, "Depends": depends}
            cat.add(io.StringIO("".join(f"{k}: {v}\n" for k, v in record.items()) + "\n"),
                    "https://example.invalid", "main", "main")

        add("client", size=120, disk=12,
            depends="library (>= 2.0), current-lib, newer-installed, fontconfig")
        add("library", "2.0-1", size=300, disk=30)
        add("current-lib", size=500, disk=50)
        add("newer-installed", size=600, disk=60)
        add("fontconfig", size=700, disk=70)
        add("epoch-client", depends="epoch-lib (>= 2:1.0-1)")
        add("epoch-lib", "2:1.0-1", size=200, disk=20)
        add("backward-client", depends="backward-lib (>= 2:1.0-1)")
        add("backward-lib", "2:1.0-1", size=250, disk=25)
        add("missing-client", depends="not-in-catalogue")
        cat.set_meta("title", "Fixture")
        cat.finish()
        cat.db.close()
        self.mark_installed("library", "1.0-1")
        self.mark_installed("current-lib", "1.0-1")
        self.mark_installed("newer-installed", "1.1-1")
        self.mark_installed("epoch-lib", "1:1.0-1")
        self.mark_installed("backward-lib", "1:9.0-1")
        self.mark_installed("local-client", "9.0-1")
        self.local = deb(self.root / "local-client.deb",
                         {"Package": "local-client", "Architecture": "amd64", "Version": "1.0-1",
                          "Installed-Size": "8", "Depends": "library (>= 2.0)"},
                         {"usr/share/example/fixture": b"sample, never executed"})

    def mark_installed(self, name, version):
        info = self.installed / f"debian-{name}/info"
        info.parent.mkdir(parents=True, exist_ok=True)
        info.write_text(f"debversion = {version}\n")

    def info(self, name, *, comparison="1\n", rc=0, porcelain=True):
        out, err = io.StringIO(), io.StringIO()
        args = ["quarry-debian", *(["--porcelain"] if porcelain else []), "info", str(name)]
        # The only subprocess allowed by this test is the version comparison,
        # intercepted here. No real Quarry command, network or install runs.
        result = subprocess.CompletedProcess([], rc, stdout=comparison, stderr="")
        with patch.object(command, "CATALOGUE", self.path), patch.object(command, "INSTALLED", self.installed), \
                patch.object(sys, "argv", args), patch.object(worker.subprocess, "run", return_value=result) as run, \
                contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            command.main()
        self.assertEqual(err.getvalue(), "")
        for call in run.call_args_list:
            self.assertEqual(call.args[0][:2], ["quarry", "vercmp"])
            self.assertEqual(call.kwargs, {"capture_output": True, "text": True})
        facts = dict(line.split("\t", 1) for line in out.getvalue().splitlines()) if porcelain else out.getvalue()
        return facts, [c.args[0] for c in run.call_args_list]

    def test_new_client_counts_installed_older_dependency(self):
        facts, calls = self.info("debian-client")
        self.assertEqual((facts["packages"], facts["download"], facts["disk"], facts["problem"]),
                         ("2", "420", str(42 * 1024), ""))
        self.assertEqual(calls, [["quarry", "vercmp", "2.0-1", "1.0-1"]])
        self.assertEqual(facts["installed"], "")

    def test_plain_info_and_explicit_local_file(self):
        plain, calls = self.info("debian-client", porcelain=False)
        self.assertIn("Packages:   2\n", plain)
        self.assertEqual(calls, [["quarry", "vercmp", "2.0-1", "1.0-1"]])
        facts, calls = self.info(self.local)
        # An explicitly supplied file is still included even if the version
        # is older than the installed one; it does not count as a download.
        self.assertEqual((facts["packages"], facts["download"], facts["disk"]),
                         ("2", "300", str(38 * 1024)))
        self.assertEqual(facts["installed"], "9.0-1")
        self.assertEqual(calls, [["quarry", "vercmp", "2.0-1", "1.0-1"]])

    def test_same_newer_missing_native_and_problem_cases_unchanged(self):
        for name in ("current-lib", "newer-installed"):
            with self.subTest(name=name):
                facts, calls = self.info(name)
                self.assertEqual((facts["packages"], facts["download"], facts["disk"], facts["problem"]),
                                 ("0", "0", "0", ""))
                self.assertEqual(calls, [])
        for name in ("fontconfig", "missing-client"):
            with self.subTest(name=name):
                facts, calls = self.info(name)
                self.assertEqual((facts["packages"], facts["download"], facts["disk"]), ("0", "0", "0"))
                self.assertTrue(facts["problem"])
                self.assertEqual(calls, [])

    def test_normalized_equal_or_lower_version_is_not_converted(self):
        for name, comparison, expected in (
            ("epoch-client", "0\n", ["quarry", "vercmp", "1.0-1", "1.0-1"]),
            ("backward-client", "-1\n", ["quarry", "vercmp", "1.0-1", "9.0-1"]),
        ):
            with self.subTest(name=name):
                facts, calls = self.info(name, comparison=comparison)
                self.assertEqual((facts["packages"], facts["download"], facts["disk"]),
                                 ("1", "100", str(10 * 1024)))
                self.assertEqual(calls, [expected])

    def test_failed_comparator_counts_conservatively_like_worker(self):
        facts, calls = self.info("epoch-client", comparison="", rc=1)
        self.assertEqual((facts["packages"], facts["download"], facts["disk"]),
                         ("2", "300", str(30 * 1024)))
        self.assertEqual(calls, [["quarry", "vercmp", "1.0-1", "1.0-1"]])

    def test_32bit_named_only_info_rejects_native_names_before_fallback(self):
        # The optional 32-bit catalogue is not present yet. A local archive
        # can still be described, but not as an installable native substitute.
        cat = Catalogue(self.path)
        self.assertFalse(cat.has_i386())
        cat.db.close()
        for name in ("bash", "fontconfig"):
            with self.subTest(name=name):
                path = deb(self.root / f"{name}-i386.deb",
                           {"Package": name, "Architecture": "i386", "Version": "1.0-1",
                            "Installed-Size": "8"}, {})
                facts, calls = self.info(path)
                self.assertEqual(facts["name"], "debian-i386-" + name)
                self.assertEqual((facts["packages"], facts["download"], facts["disk"]), ("0", "0", "0"))
                self.assertEqual(facts["problem"], f"Andesite has its own {name}")
                self.assertEqual(calls, [])
        # A genuine 32-bit package still gets a named-only estimate when its
        # optional catalogue has not been fetched; dependency size is unknown.
        path = deb(self.root / "libsample-i386.deb",
                   {"Package": "libsample", "Architecture": "i386", "Version": "1.0-1",
                    "Installed-Size": "8", "Depends": "unlisted-library"}, {})
        facts, calls = self.info(path)
        self.assertEqual(facts["name"], "debian-i386-libsample")
        self.assertEqual((facts["packages"], facts["download"], facts["disk"], facts["problem"]),
                         ("1", "0", str(8 * 1024), ""))
        self.assertEqual(calls, [])

    def test_worker_eligibility_and_warning_unchanged(self):
        work = object.__new__(worker.Work)
        work.installed = {"present": {"debversion": ["1:1.0-1"]}}
        with patch.object(worker.subprocess, "run") as run:
            self.assertTrue(work.outdated("absent", {"version": "1.0-1"}))
            self.assertFalse(work.outdated("present", {"version": "1:1.0-1"}))
            self.assertFalse(work.outdated("present", {"version": "1:0.9-1"}))
            run.assert_not_called()
        for rc, comparison, expected, warn in ((0, "0\n", False, True), (0, "-1\n", False, True),
                                               (0, "1\n", True, False), (1, "", True, False)):
            with self.subTest(rc=rc, comparison=comparison):
                err = io.StringIO()
                result = subprocess.CompletedProcess([], rc, stdout=comparison, stderr="")
                with patch.object(worker.subprocess, "run", return_value=result) as run, contextlib.redirect_stderr(err):
                    self.assertEqual(work.outdated("present", {"version": "2:1.0-1"}), expected)
                run.assert_called_once_with(["quarry", "vercmp", "1.0-1", "1.0-1"], capture_output=True, text=True)
                self.assertEqual(bool(err.getvalue()), warn)
                if warn:
                    self.assertIn("does not look newer than 1:1.0-1 to Quarry", err.getvalue())


if __name__ == "__main__":
    unittest.main()
