"""Check that Settings search finds the rows shown in the Settings pages."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
INDEX = TOP / "src/shell/lib/settings-index.c"

# Visible row titles and the page each one opens. These are read from the
# current Settings pages; a search for a row name must return its page in both
# Settings' sidebar and Start's unified search.
QUERIES = [
    ("power button", "power"),
    ("sounds", "notifications"),
    ("sounds of the system", "sound"),
    ("transparent bars", "look"),
    ("battery percentage", "taskbar"),
    ("night light schedule", "display"),
    ("turn on every evening", "display"),
    ("full name", "users"),
    ("delete account", "users"),
    ("Delete account…", "users"),
    ("Add account", "users"),
    ("log in automatically", "users"),
    ("picture size", "look"),
    ("position of the icons", "taskbar"),
    ("number of workspaces", "taskbar"),
    ("keyboard layouts", "input"),
    ("natural scrolling", "input"),
    ("tap to click", "input"),
    ("use while typing", "input"),
    ("delay before a held key repeats", "input"),
    ("repeat speed", "input"),
    ("faster when moved quickly", "input"),
    ("show on the lock screen", "notifications"),
    ("restart to finish the update", "updates"),
    ("look for updates", "updates"),
    ("install them", "updates"),
    ("set the clock from the internet", "time"),
    ("set date and time", "time"),
    ("addresses", "network"),
    ("wi-fi adapter", "network"),
    ("Wi‑Fi adapter", "network"),
    ("24-hour clock", "taskbar"),
    ("24-hour clock", "time"),
    ("24 - hour clock", "time"),
    ("installed apps", "apps"),
    ("language and region", "language"),
    ("use my keyboard layouts there too", "language"),
    ("model", "about"),
    ("processor", "about"),
    ("memory", "about"),
    ("kernel", "about"),
    ("firmware", "about"),
    ("graphics", "about"),
    ("removable drive", "storage"),
    ("start with the system", "services"),
    ("my devices", "bluetooth"),
    ("near you", "bluetooth"),
    ("Playing now", "sound"),
    ("Reading and motion", "look"),
]


class SettingsSearch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "glib-2.0"]).returncode:
            raise unittest.SkipTest("needs GLib development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="settings-search.")
        root = Path(cls.tmp.name)
        (root / "private.h").write_text(
            "#pragma once\n#include <glib.h>\n"
            "typedef struct { const char *page, *title, *keywords, *icon; } AndesiteSettingsEntry;\n")
        shutil.copyfile(INDEX, root / "settings-index.c")
        (root / "main.c").write_text(r'''
#include "settings-index.c"
#include <stdio.h>
int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++) {
        printf("%s", argv[i]);
        g_auto(GStrv) words = g_str_tokenize_and_fold(argv[i], NULL, NULL);
        for (const AndesiteSettingsEntry *e = andesite_settings_index(); e->page; e++) {
            int score = andesite_settings_match_score(e, words);
            if (andesite_settings_matches(e, argv[i]) != (score != 0))
                return 1;
            if (score)
                printf("\t%s\t%s\t%d", e->page, e->title, score);
        }
        putchar('\n');
    }
    return 0;
}
''')
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True))
        cls.binary = root / "settings-search"
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(root),
                        str(root / "main.c"), "-o", str(cls.binary), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_visible_settings_rows_are_searchable(self):
        queries = [query for query, _ in QUERIES]
        result = subprocess.run([str(self.binary), *queries], text=True, capture_output=True,
                                timeout=10, check=True)
        rows = {}
        for line in result.stdout.splitlines():
            parts = line.split("\t")
            rows[parts[0]] = [(parts[i], parts[i + 1]) for i in range(1, len(parts), 3)]
        for query, page in QUERIES:
            with self.subTest(query=query):
                self.assertIn(query, rows)
                self.assertIn(page, [p for p, _ in rows[query]],
                              f"{query!r} should find page {page!r}, got {rows[query]!r}")

    def test_title_matches_rank_above_keyword_matches(self):
        # Start ranks titles above keyword-only results. Punctuation/case must
        # not change the ranking, nor should punctuation alone match everything.
        result = subprocess.run([str(self.binary), "Delete account…", "24-HOUR CLOCK", "…"],
                                text=True, capture_output=True, timeout=10, check=True)
        lines = [line.split("\t") for line in result.stdout.splitlines()]
        rows = [[line[i:i + 3] for i in range(1, len(line), 3)] for line in lines]
        self.assertIn(["users", "Delete account", "2"], rows[0])
        self.assertIn(["users", "Accounts", "1"], rows[0])
        self.assertIn(["taskbar", "Clock", "1"], rows[1])
        self.assertEqual(lines[2], ["…"])


if __name__ == "__main__":
    unittest.main()
