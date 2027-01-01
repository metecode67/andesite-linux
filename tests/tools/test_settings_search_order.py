"""Check Settings' sidebar search orders title matches before keyword-only matches."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
INDEX = TOP / "src/shell/lib/settings-index.c"
MAIN = TOP / "src/shell/settings/main.c"

# The first result must be the first row whose title matches the query.
FIRST_RESULTS = {
    "keyboard": ("input", "Mouse and keyboard"),
    "password": ("users", "Change password"),
    "language": ("language", "Language"),
    "time": ("time", "Date and time"),
    "screen": ("look", "Screen reader"),
}

STUBS = r"""
#include <glib.h>
#include <stdio.h>
#include <string.h>

typedef struct { const char *text; } GtkSearchEntry;
typedef GtkSearchEntry GtkEditable;
typedef int GtkWidget;
typedef int GtkListBox;
typedef int GtkStack;
typedef unsigned long GType;

#define GTK_EDITABLE(x) ((GtkEditable *)(x))
#define GTK_WIDGET(x) ((GtkWidget *)(x))
#define GTK_TYPE_SCROLLED_WINDOW ((GType)0)

typedef struct { const char *page, *title; } FakeRow;
static FakeRow fake_rows[256];
static guint n_fake_rows;

typedef struct { GtkStack *side; GtkListBox *list, *results; GtkSearchEntry *search; } App;
static App app;

static const char *gtk_editable_get_text(GtkEditable *e) { return e->text; }
static GtkWidget *gtk_widget_get_ancestor(GtkWidget *w, GType type) { (void)type; return w; }
static void gtk_stack_set_visible_child(GtkStack *s, gpointer w) { (void)s; (void)w; }
static void gtk_list_box_remove_all(GtkListBox *l) { (void)l; n_fake_rows = 0; }
static void gtk_list_box_append(GtkListBox *l, GtkWidget *r) { (void)l; (void)r; }
static GtkWidget *side_row(const char *page, const char *title, const char *detail, const char *icon)
{
    (void)detail;
    (void)icon;
    if (n_fake_rows < G_N_ELEMENTS(fake_rows)) {
        fake_rows[n_fake_rows].page = page;
        fake_rows[n_fake_rows].title = title;
        n_fake_rows++;
    }
    return (GtkWidget *)0;
}
"""

HARNESS_MAIN = r"""
int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    GtkSearchEntry search = { .text = argv[1] };
    n_fake_rows = 0;
    on_search(&search, NULL);
    g_auto(GStrv) words = g_str_tokenize_and_fold(argv[1], NULL, NULL);
    for (guint i = 0; i < n_fake_rows; i++) {
        const char *page = fake_rows[i].page, *title = fake_rows[i].title;
        if (!page || !title)
            return 3;
        const AndesiteSettingsEntry *found = NULL;
        int index = -1;
        for (int pos = 0; (andesite_settings_index()[pos].page); pos++) {
            const AndesiteSettingsEntry *e = &andesite_settings_index()[pos];
            if (!strcmp(e->page, page) && !strcmp(e->title, title)) {
                found = e;
                index = pos;
                break;
            }
        }
        int score = found ? andesite_settings_match_score(found, words) : -1;
        printf("%s\t%s\t%d\t%d\n", page, title, score, index);
    }
    return 0;
}
"""


class SettingsSearchOrder(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "glib-2.0"]).returncode:
            raise unittest.SkipTest("needs GLib development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="settings-search-order.")
        root = Path(cls.tmp.name)
        (root / "private.h").write_text(
            "#pragma once\n#include <glib.h>\n"
            "typedef struct { const char *page, *title, *keywords, *icon; } AndesiteSettingsEntry;\n")
        shutil.copyfile(INDEX, root / "settings-index.c")
        source = MAIN.read_text()
        start = source.index("static const AndesiteSettingsEntry *entry_of(")
        end = source.index("static void show_page(", start)
        entry_of = source[start:end]
        start = source.find("static void add_matches(")
        if start < 0:
            start = source.index("static void on_search(")
        end = source.index("static void on_search_activate(", start)
        on_search = source[start:end]
        harness = root / "search-order.c"
        harness.write_text(STUBS + '\n#include "settings-index.c"\n' + entry_of + on_search + HARNESS_MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True))
        cls.binary = root / "search-order"
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror", "-I", str(root),
             str(harness), "-o", str(cls.binary), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Settings search harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def results(self, query):
        result = subprocess.run([str(self.binary), query], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        rows = []
        for line in result.stdout.splitlines():
            page, title, score, index = line.split("\t")
            rows.append((page, title, int(score), int(index)))
        return rows

    def test_first_result_is_a_title_match(self):
        for query, (page, title) in FIRST_RESULTS.items():
            with self.subTest(query=query):
                rows = self.results(query)
                self.assertTrue(rows, f"{query!r} returned no results")
                self.assertEqual(rows[0][:3], (page, title, 2),
                                 f"first result for {query!r} was {rows[0]!r}, all: {rows!r}")

    def test_both_groups_are_present_and_ordered(self):
        for query in FIRST_RESULTS:
            with self.subTest(query=query):
                rows = self.results(query)
                scores = [row[2] for row in rows]
                self.assertIn(2, scores, f"{query!r} lost its title matches")
                self.assertIn(1, scores, f"{query!r} lost its keyword-only matches")
                self.assertEqual(scores, sorted(scores, reverse=True),
                                 f"{query!r} did not put score 2 before score 1: {rows!r}")
                for score in (2, 1):
                    indices = [row[3] for row in rows if row[2] == score]
                    self.assertEqual(indices, sorted(indices),
                                     f"{query!r} changed index order within score {score}: {rows!r}")


if __name__ == "__main__":
    unittest.main()
