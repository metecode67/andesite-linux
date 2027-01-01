"""Text Editor advertises the common source types GIO reports for code files."""
import configparser
from pathlib import Path
import unittest

import gi
gi.require_version("Gio", "2.0")
from gi.repository import Gio  # noqa: E402

TOP = Path(__file__).resolve().parents[2]
DESKTOP = TOP / "src/shell/apps/org.andesite.TextEditor.desktop"

# What GIO reports for these files, and what the Text Editor can open.
SAMPLES = {
    "notes.txt": "text/plain",
    "main.c": "text/x-csrc",
    "main.h": "text/x-chdr",
    "main.cpp": "text/x-c++src",
    "main.hpp": "text/x-c++hdr",
    "script.py": "text/x-python",
    "main.py3": "text/x-python3",
    "run.sh": "application/x-shellscript",
    "README.md": "text/markdown",
    "config.json": "application/json",
    "style.css": "text/css",
    "app.log": "text/x-log",
    "Makefile": "text/x-makefile",
    "doc.xml": "application/xml",
    "data.csv": "text/csv",
    "config.toml": "application/toml",
    "config.yaml": "application/yaml",
    "page.html": "text/html",
    "Main.java": "text/x-java",
    "app.js": "text/javascript",
    "Program.cs": "text/x-csharp",
    "Main.kt": "text/x-kotlin",
    "main.go": "text/x-go",
    "main.rs": "text/rust",
    "script.lua": "text/x-lua",
    "tool.rb": "application/x-ruby",
    "code.php": "application/x-php",
    "query.sql": "application/sql",
    "main.m": "text/x-objcsrc",
    "script.pl": "application/x-perl",
    "Main.scala": "text/x-scala",
    "main.hs": "text/x-haskell",
    "main.erl": "text/x-erlang",
    "main.ex": "text/x-elixir",
    "doc.tex": "text/x-tex",
    "fix.patch": "text/x-patch",
    "main.f90": "text/x-fortran",
    "main.ml": "text/x-ocaml",
    "main.dart": "application/vnd.dart",
}
# Existing GIO alias for application/xml; the sample above reports the canonical type.
EXTRA_REQUIRED = {"text/xml"}


def advertised():
    desktop = configparser.ConfigParser(interpolation=None)
    desktop.read(DESKTOP)
    value = desktop["Desktop Entry"]["MimeType"]
    return value, {item for item in value.strip(";").split(";") if item}


def gio_mime(filename):
    result = Gio.content_type_guess(filename, None)
    content_type = result[0] if isinstance(result, tuple) else result
    return Gio.content_type_get_mime_type(content_type)


def gio_recognizes(mime):
    content_type = Gio.content_type_from_mime_type(mime)
    if not content_type:
        return False
    description = Gio.content_type_get_description(content_type)
    # GLib describes an unregistered type with the type itself ("<type> type").
    return mime not in description and content_type not in description


class TextEditorMimeTypes(unittest.TestCase):
    def test_required_mime_types_are_advertised(self):
        value, types = advertised()
        self.assertTrue(value.endswith(";"), "MimeType must end with a semicolon")
        required = set(SAMPLES.values()) | EXTRA_REQUIRED
        self.assertTrue(required <= types,
                        f"Text Editor does not advertise: {sorted(required - types)}")
        for filename, expected in SAMPLES.items():
            with self.subTest(filename=filename):
                reported = gio_mime(filename)
                self.assertEqual(reported, expected)
                self.assertIn(reported, types,
                              f"GIO reports {filename} as {reported}, which Text Editor does not advertise")

    def test_every_advertised_type_is_recognized_by_gio(self):
        _, types = advertised()
        unknown = sorted(mime for mime in types if not gio_recognizes(mime))
        self.assertFalse(unknown, f"advertised MIME types not recognized by GIO: {unknown}")


if __name__ == "__main__":
    unittest.main()
