"""Files preference reads use cached values instead of parsing the key file again."""
from pathlib import Path
import os
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PREFS = TOP / "src/shell/files/prefs.c"

HARNESS = r"""
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include "prefs.h"

static int reads;

gint __real_g_key_file_get_integer(GKeyFile *, const char *, const char *, GError **);
gint __wrap_g_key_file_get_integer(GKeyFile *file, const char *group, const char *key, GError **error)
{
    reads++;
    return __real_g_key_file_get_integer(file, group, key, error);
}

#define CHECK_READS(want, code) do { \
    if (reads != (want)) { \
        fprintf(stderr, "expected %d key-file reads, got %d\n", (want), reads); \
        return (code); \
    } \
} while (0)

int main(int argc, char **argv)
{
    const char *mode = argc > 1 ? argv[1] : "normal";
    if (!strcmp(mode, "fallback")) {
        if (prefs_int("hidden", 42) != 42)
            return 40;
        if (prefs_int("count", 13) != 13)
            return 41;
        return 0;
    }
    g_autofree char *path = g_build_filename(g_get_user_config_dir(), "andesite", "files.ini", NULL);
    g_autofree char *dir = g_path_get_dirname(path);
    if (g_mkdir_with_parents(dir, 0700) != 0)
        return 10;
    gboolean malformed = !strcmp(mode, "malformed");
    if (strcmp(mode, "existing") &&
        !g_file_set_contents(path, malformed ? "[Files]\ncount=not-a-number\n" : "[Files]\nhidden=1\ncount=7\n", -1, NULL))
        return 11;

    if (malformed) {
        /* A malformed value is cached as absent and returns each caller's fallback. */
        if (prefs_int("count", 7) != 7)
            return 30;
        CHECK_READS(1, 31);
        if (prefs_int("count", 13) != 13)
            return 32;
        CHECK_READS(1, 33);
        for (int i = 0; i < 1000; i++)
            if (prefs_int("count", 7) != 7)
                return 34;
        CHECK_READS(1, 35);
        prefs_set_int("count", 5);
        CHECK_READS(1, 36);
        if (prefs_int("count", 99) != 5)
            return 37;
        CHECK_READS(1, 38);
        return 0;
    }

    if (prefs_int("hidden", 0) != 1)
        return 12;
    CHECK_READS(1, 13);
    for (int i = 0; i < 1000; i++)
        if (prefs_int("hidden", 0) != 1)
            return 14;
    CHECK_READS(1, 15);

    if (prefs_int("count", -1) != 7)
        return 16;
    CHECK_READS(2, 17);

    /* A missing key is remembered too, but each caller's fallback still wins. */
    if (prefs_int("missing", 11) != 11)
        return 18;
    CHECK_READS(3, 19);
    if (prefs_int("missing", 22) != 22)
        return 20;
    CHECK_READS(3, 21);

    /* A setter updates the cache even for a key that was not in the file. */
    prefs_set_int("missing", 5);
    CHECK_READS(3, 22);
    if (prefs_int("missing", 99) != 5)
        return 23;
    CHECK_READS(3, 24);

    prefs_set_int("hidden", 0);
    CHECK_READS(3, 25);
    if (prefs_int("hidden", 1) != 0)
        return 26;
    CHECK_READS(3, 27);
    return 0;
}
"""


class FilesPreferenceReads(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        probe = subprocess.run(["pkg-config", "--exists", "glib-2.0"])
        if probe.returncode:
            raise unittest.SkipTest("needs the GLib development files")
        cls.tmp = tempfile.TemporaryDirectory()
        root = Path(cls.tmp.name)
        source = root / "harness.c"
        cls.binary = root / "files-prefs-reads"
        source.write_text(HARNESS)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
                        "-I", str(TOP / "src/shell/files"), "-Wl,--wrap=g_key_file_get_integer",
                        "-o", str(cls.binary), str(source), str(PREFS), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_harness(self, *args):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"))
            result = subprocess.run([str(self.binary), *args], env=env, capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, f"{args}: {result.stdout}{result.stderr}")
            return (root / "config/andesite/files.ini").read_text()

    def test_repeated_reads_use_cache_and_missing_fallbacks_stay_per_call(self):
        saved = self.run_harness()
        self.assertIn("hidden=0", saved)
        self.assertIn("missing=5", saved)

    def test_malformed_value_is_cached_missing_and_can_be_replaced(self):
        saved = self.run_harness("malformed")
        self.assertIn("count=5", saved)
        self.assertNotIn("not-a-number", saved)

    def test_valid_config_loads_and_keeps_comments(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            config = root / "config/andesite/files.ini"
            config.parent.mkdir(parents=True)
            config.write_text("# keep this comment\n[Files]\nhidden=1\ncount=7\n")
            env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"))
            result = subprocess.run([str(self.binary), "existing"], env=env,
                                    capture_output=True, text=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            saved = config.read_text()
            self.assertIn("# keep this comment", saved)
            self.assertIn("count=7", saved)
            self.assertIn("hidden=0", saved)
            self.assertIn("missing=5", saved)

    def test_special_and_oversized_configs_fall_back_without_blocking(self):
        for case in ("fifo", "oversized", "symlink"):
            with self.subTest(case=case):
                with tempfile.TemporaryDirectory() as d:
                    root = Path(d)
                    config = root / "config/andesite/files.ini"
                    config.parent.mkdir(parents=True)
                    target = root / "target.ini"
                    if case == "fifo":
                        os.mkfifo(config)
                    elif case == "oversized":
                        config.write_text("[Files]\nhidden=1\n#" + "x" * (64 * 1024) + "\n")
                    else:
                        target.write_text("[Files]\nhidden=1\ncount=7\n")
                        config.symlink_to(target)
                    env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"))
                    result = subprocess.run([str(self.binary), "fallback"], env=env,
                                            capture_output=True, text=True, timeout=5)
                    self.assertEqual(result.returncode, 0,
                                     f"{case}: {result.stdout}{result.stderr}")
                    if case == "symlink":
                        self.assertTrue(config.is_symlink())
                        self.assertEqual(target.read_text(), "[Files]\nhidden=1\ncount=7\n")


if __name__ == "__main__":
    unittest.main()
