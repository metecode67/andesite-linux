"""Files preference writes are coalesced and flushed when the process exits."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PREFS = TOP / "src/shell/files/prefs.c"

HARNESS = r"""
#include <glib.h>
#include <stdio.h>
#include <string.h>
#include "prefs.h"

static unsigned saves;

gboolean __real_g_key_file_save_to_file(GKeyFile *file, const gchar *filename, GError **error);

gboolean __wrap_g_key_file_save_to_file(GKeyFile *file, const gchar *filename, GError **error)
{
    saves++;
    return __real_g_key_file_save_to_file(file, filename, error);
}

static void pump(guint milliseconds)
{
    gint64 end = g_get_monotonic_time() + (gint64)milliseconds * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "exit") == 0) {
        prefs_set_int("sort", 2);
        prefs_set_int("descending", 1);
        return 0;
    }
    if (prefs_int("sort", -1) != -1) {
        fprintf(stderr, "a missing key did not return its fallback\n");
        return 1;
    }
    prefs_set_int("sort", 1);
    prefs_set_int("descending", 0);
    if (saves != 0) {
        fprintf(stderr, "two setters saved %u times immediately\n", saves);
        return 1;
    }
    pump(200);
    if (saves != 1) {
        fprintf(stderr, "two setters caused %u saves, expected 1\n", saves);
        return 1;
    }
    if (prefs_int("sort", -1) != 1 || prefs_int("descending", -1) != 0) {
        fprintf(stderr, "saved values did not persist\n");
        return 1;
    }
    saves = 0;
    prefs_set_int("sort", 1);
    pump(120);
    if (saves != 0) {
        fprintf(stderr, "setting the same value saved %u times\n", saves);
        return 1;
    }
    return 0;
}
"""


class FilesPreferences(unittest.TestCase):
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
        cls.binary = root / "files-prefs"
        source.write_text(HARNESS)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
                        "-I", str(TOP / "src/shell/files"),
                        "-Wl,--wrap=g_key_file_save_to_file", "-o", str(cls.binary),
                        str(source), str(PREFS), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_prefs(self, root, *args):
        env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"))
        result = subprocess.run([str(self.binary), *args], env=env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_two_setters_save_once_and_exit_flushes(self):
        normal = Path(tempfile.mkdtemp(prefix="files-prefs-normal-"))
        self.addCleanup(shutil.rmtree, normal, True)
        self.run_prefs(normal)
        saved = normal / "config/andesite/files.ini"
        text = saved.read_text()
        self.assertIn("sort=1", text)
        self.assertIn("descending=0", text)

        exiting = Path(tempfile.mkdtemp(prefix="files-prefs-exit-"))
        self.addCleanup(shutil.rmtree, exiting, True)
        self.run_prefs(exiting, "exit")
        saved = exiting / "config/andesite/files.ini"
        self.assertTrue(saved.is_file(), "pending preference write was not flushed on exit")
        text = saved.read_text()
        self.assertIn("sort=2", text)
        self.assertIn("descending=1", text)


if __name__ == "__main__":
    unittest.main()
