"""Files name sorting handles missing display names and renamed entries."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
FILES = TOP / "src/shell/files"

HARNESS = r"""
#include "name-sort.h"
#include <stdio.h>
#include <string.h>

static GFileInfo *info(const char *name)
{
    GFileInfo *i = g_file_info_new();
    if (name)
        g_file_info_set_display_name(i, name);
    return i;
}

static int expected_compare(GFileInfo *a, GFileInfo *b)
{
    const char *x = g_file_info_get_display_name(a);
    const char *y = g_file_info_get_display_name(b);
    g_autofree char *kx = g_utf8_collate_key_for_filename(x, -1);
    g_autofree char *ky = g_utf8_collate_key_for_filename(y, -1);
    g_autofree char *fx = g_utf8_casefold(x, -1);
    g_autofree char *fy = g_utf8_casefold(y, -1);
    g_autofree char *cx = g_utf8_collate_key_for_filename(fx, -1);
    g_autofree char *cy = g_utf8_collate_key_for_filename(fy, -1);
    int c = strcmp(cx, cy);
    return c ? c : strcmp(kx, ky);
}

static int test_missing_display_name(void)
{
    GFileInfo *missing = info(NULL);
    GFileInfo *named = info("alpha");
    int ab = files_name_compare(missing, named, NULL);
    int ba = files_name_compare(named, missing, NULL);
    if (ab == 0 || ab != -ba) {
        fprintf(stderr, "missing display name compare is inconsistent: %d / %d\n", ab, ba);
        g_object_unref(missing);
        g_object_unref(named);
        return 1;
    }

    /* Adding the attribute later must not keep the cached empty-name keys. */
    g_file_info_set_display_name(missing, "zebra");
    int got = files_name_compare(missing, named, NULL);
    int want = expected_compare(missing, named);
    g_object_unref(missing);
    g_object_unref(named);
    if (got != want || got <= 0) {
        fprintf(stderr, "added display name compared as %d, want %d\n", got, want);
        return 2;
    }
    return 0;
}

static int test_rename_folded_key(void)
{
    GFileInfo *x = info("zebra"), *y = info("alpha");
    if (files_name_compare(x, y, NULL) <= 0) {
        fprintf(stderr, "initial zebra/alpha order is wrong\n");
        g_object_unref(x);
        g_object_unref(y);
        return 1;
    }
    g_file_info_set_display_name(x, "aardvark");
    int got = files_name_compare(x, y, NULL);
    int want = expected_compare(x, y);
    g_object_unref(x);
    g_object_unref(y);
    if (got != want || got >= 0) {
        fprintf(stderr, "renamed zebra->aardvark compared as %d, want %d\n", got, want);
        return 2;
    }
    return 0;
}

static int test_rename_case_key(void)
{
    GFileInfo *x = info("ReadMe"), *y = info("readme");
    int before = expected_compare(x, y);
    if (before == 0 || files_name_compare(x, y, NULL) != before) {
        fprintf(stderr, "initial ReadMe/readme tie-break is wrong\n");
        g_object_unref(x);
        g_object_unref(y);
        return 1;
    }
    g_file_info_set_display_name(x, "readme");
    int got = files_name_compare(x, y, NULL);
    g_object_unref(x);
    g_object_unref(y);
    if (got != 0) {
        fprintf(stderr, "renamed ReadMe->readme compared as %d, want 0\n", got);
        return 2;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 64;
    if (strcmp(argv[1], "missing") == 0)
        return test_missing_display_name();
    if (strcmp(argv[1], "rename") == 0)
        return test_rename_folded_key();
    if (strcmp(argv[1], "case") == 0)
        return test_rename_case_key();
    return 64;
}
"""


class FilesNameSort(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-files-name-sort.")
        root = Path(cls.tmp.name)
        source = root / "harness.c"
        source.write_text(HARNESS)
        cls.binary = root / "name-sort-harness"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-I", str(FILES),
             "-o", str(cls.binary), str(source), str(FILES / "name-sort.c"), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Files name-sort harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_mode(self, mode):
        env = dict(os.environ, G_DEBUG="fatal-criticals")
        result = subprocess.run([str(self.binary), mode], env=env,
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_missing_display_name_does_not_emit_a_critical(self):
        self.run_mode("missing")

    def test_rename_invalidates_folded_key(self):
        self.run_mode("rename")

    def test_rename_invalidates_case_key(self):
        self.run_mode("case")


if __name__ == "__main__":
    unittest.main()
