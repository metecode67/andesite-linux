"""desktop-open sends local HTML files to the browser, regardless of extension case."""
from itertools import product
import os
from pathlib import Path
import subprocess
import tempfile
import unittest
from urllib.parse import quote


TILING = Path(__file__).resolve().parents[2] / "packages/desktop-tiling"


class DesktopOpen(unittest.TestCase):
    def test_html_paths_are_encoded_and_missing_files_fail(self):
        with tempfile.TemporaryDirectory(prefix="tiling-open.") as temp:
            root = Path(temp)
            bindir = root / "bin"
            bindir.mkdir()
            browser_log, notify_log = root / "browser.log", root / "notify.log"
            editor_log = root / "editor.log"
            wrapper = bindir / "desktop-open"
            wrapper.write_text(f'#!/bin/sh\nexec sh "{TILING / "bin/desktop-open"}" "$@"\n')
            wrapper.chmod(0o755)
            browser = bindir / "andesite-browser"
            browser.write_text('#!/bin/sh\nfor a; do printf "%s\\n" "$a" >>"$BROWSER_LOG"; done\n')
            browser.chmod(0o755)
            notify = bindir / "notify-send"
            notify.write_text('#!/bin/sh\nfor a; do printf "%s\\n" "$a" >>"$NOTIFY_LOG"; done\n')
            notify.chmod(0o755)
            # A regression used to open uppercase HTML through the editor.
            # Record that branch too; never start a real terminal or editor.
            for program in ("foot", "fixture-editor"):
                stub = bindir / program
                stub.write_text('#!/bin/sh\nfor a; do printf "%s\\n" "$a" >>"$EDITOR_LOG"; done\n')
                stub.chmod(0o755)
            env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}", BROWSER="andesite-browser",
                       BROWSER_LOG=str(browser_log), NOTIFY_LOG=str(notify_log),
                       EDITOR="fixture-editor", EDITOR_LOG=str(editor_log))
            names = ["plain.html", "hello world.html", "a#b?c%d é.html"]
            for suffix in ("htm", "html"):
                names.extend("download." + "".join(parts)
                             for parts in product(*[(c, c.upper()) for c in suffix]))
            paths = [root / name for name in names]
            for path in paths:
                path.write_text("<!doctype html>\n")
            result = subprocess.run([str(wrapper), *map(str, paths)],
                                    env=env, text=True, capture_output=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            expected = [f"file://{quote(str(path), safe='/-._~')}" for path in paths]
            with self.subTest("existing HTML file variants"):
                self.assertEqual(browser_log.read_text().splitlines(), expected)
                self.assertFalse(editor_log.exists(), "the text editor was launched for HTML")

            browser_log.unlink()
            if editor_log.exists():
                editor_log.unlink()
            for suffix in ("html", "HTML", "HtM"):
                with self.subTest(missing_suffix=suffix):
                    missing = root / f"missing.{suffix}"
                    result = subprocess.run([str(wrapper), str(missing)],
                                            env=env, text=True, capture_output=True, timeout=30)
                    self.assertNotEqual(result.returncode, 0, result.stdout + result.stderr)
                    self.assertIn("no such file", result.stderr)
                    self.assertFalse(browser_log.exists())
                    self.assertFalse(editor_log.exists())
                    self.assertIn(f"Cannot open {missing}", notify_log.read_text())


if __name__ == "__main__":
    unittest.main()
