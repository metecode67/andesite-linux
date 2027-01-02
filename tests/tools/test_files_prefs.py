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
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>
#include "prefs.h"

static gint started, completed, on_main;
static GThread *ui;
static GMutex lock;
static GCond go;
static gboolean pause_writer, refuse_thread;
static gint fail_next;

GThread *__real_g_thread_try_new(const gchar *, GThreadFunc, gpointer, GError **);
GThread *__wrap_g_thread_try_new(const gchar *name, GThreadFunc fn, gpointer arg, GError **error)
{
    if (refuse_thread)
        return NULL;
    return __real_g_thread_try_new(name, fn, arg, error);
}

static void before_write(void)
{
    g_atomic_int_inc(&started);
    if (g_thread_self() == ui) {
        g_atomic_int_inc(&on_main);
        return; /* Do not deadlock when testing an implementation that blocks the UI. */
    }
    g_mutex_lock(&lock);
    while (pause_writer)
        g_cond_wait(&go, &lock);
    g_mutex_unlock(&lock);
}

gboolean __real_g_file_set_contents(const gchar *, const gchar *, gssize, GError **);
gboolean __wrap_g_file_set_contents(const gchar *path, const gchar *s, gssize len, GError **error)
{
    before_write();
    if (g_atomic_int_compare_and_exchange(&fail_next, 1, 0))
        return FALSE;
    gboolean ok = __real_g_file_set_contents(path, s, len, error);
    g_atomic_int_inc(&completed);
    return ok;
}

/* Also recognize the original keyfile writer when running the regression
 * against its parent. Calls inside the shared GLib library are not wrapped. */
gboolean __real_g_key_file_save_to_file(GKeyFile *, const gchar *, GError **);
gboolean __wrap_g_key_file_save_to_file(GKeyFile *file, const gchar *path, GError **error)
{
    before_write();
    if (g_atomic_int_compare_and_exchange(&fail_next, 1, 0))
        return FALSE;
    gboolean ok = __real_g_key_file_save_to_file(file, path, error);
    g_atomic_int_inc(&completed);
    return ok;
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

static void await_count(gint *counter, int want)
{
    gint64 end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (g_atomic_int_get(counter) < want && g_get_monotonic_time() < end)
        pump(2);
    g_assert_cmpint(g_atomic_int_get(counter), ==, want);
}

static gpointer release_after_close(gpointer data)
{
    g_usleep(100 * 1000);
    g_mutex_lock(&lock);
    pause_writer = FALSE;
    g_cond_signal(&go);
    g_mutex_unlock(&lock);
    return NULL;
}

int main(int argc, char **argv)
{
    ui = g_thread_self();
    if (argc > 1 && !strcmp(argv[1], "no-thread")) {
        refuse_thread = TRUE;
        prefs_set_int("sort", 3);
        pump(100);
        g_assert_cmpint(g_atomic_int_get(&started), ==, 0);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "slow-exit")) {
        pause_writer = TRUE;
        prefs_set_int("sort", 0);
        await_count(&started, 1);
        g_assert_cmpint(g_atomic_int_get(&on_main), ==, 0);
        prefs_set_int("sort", 2);
        pump(85);  /* An intermediate snapshot is queued. */
        prefs_set_int("sort", 3);  /* Close before this timer fires. */
        g_thread_unref(g_thread_new("release", release_after_close, NULL));
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "slow")) {
        pause_writer = TRUE;
        prefs_set_int("sort", 0);
        await_count(&started, 1);
        g_assert_cmpint(g_atomic_int_get(&on_main), ==, 0);

        /* The first write stays in flight while successive coalescing timers
         * expire: only the last snapshot is allowed to wait behind it. */
        for (int sort = 1; sort <= 3; ++sort) {
            prefs_set_int("sort", sort);
            pump(85);
        }
        g_assert_cmpint(g_atomic_int_get(&started), ==, 1);
        g_mutex_lock(&lock);
        pause_writer = FALSE;
        g_cond_signal(&go);
        g_mutex_unlock(&lock);
        await_count(&completed, 2);
        g_assert_cmpint(g_atomic_int_get(&on_main), ==, 0);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "retry-exit")) {
        g_autofree char *path = g_build_filename(g_get_user_config_dir(), "andesite", "files.ini", NULL);
        /* A directory cannot be replaced by the atomic file writer. Remove
         * that obstacle only after the first real disk write failed. */
        g_assert_cmpint(g_mkdir_with_parents(path, 0700), ==, 0);
        prefs_set_int("sort", 3);
        await_count(&completed, 1);
        g_assert_cmpint(g_rmdir(path), ==, 0);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "retry-live")) {
        g_autofree char *path = g_build_filename(g_get_user_config_dir(), "andesite", "files.ini", NULL);
        g_autofree char *dir = g_path_get_dirname(path);
        g_assert_cmpint(g_mkdir_with_parents(dir, 0700), ==, 0);
        g_assert_true(__real_g_file_set_contents(path, "[Files]\nsort=1\n# keep this comment\n", -1, NULL));
        g_assert_cmpint(prefs_int("sort", -1), ==, 1);
        g_atomic_int_set(&started, 0);
        g_atomic_int_set(&completed, 0);

        /* The first background write fails; the old file must stay as it was. */
        g_atomic_int_set(&fail_next, 1);
        prefs_set_int("sort", 3);
        await_count(&started, 1);
        pump(20); /* Let the worker record the failure and stop writing. */
        g_assert_cmpint(g_atomic_int_get(&completed), ==, 0);
        g_autofree char *text = NULL;
        g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
        g_assert_nonnull(strstr(text, "sort=1"));
        g_assert_nonnull(strstr(text, "# keep this comment"));

        /* Once the failure is known, setting the same value again retries. */
        prefs_set_int("sort", 3);
        await_count(&completed, 1);
        pump(20); /* Let the worker clear the failure flag. */
        g_assert_cmpint(g_atomic_int_get(&on_main), ==, 0);
        g_clear_pointer(&text, g_free);
        g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
        g_assert_nonnull(strstr(text, "sort=3"));
        g_assert_nonnull(strstr(text, "# keep this comment"));

        /* After a successful retry the same value is not written again. */
        g_atomic_int_set(&started, 0);
        prefs_set_int("sort", 3);
        pump(120);
        g_assert_cmpint(g_atomic_int_get(&started), ==, 0);

        /* A later change still saves normally. */
        prefs_set_int("descending", 1);
        await_count(&completed, 2);
        g_clear_pointer(&text, g_free);
        g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
        g_assert_nonnull(strstr(text, "sort=3"));
        g_assert_nonnull(strstr(text, "descending=1"));
        g_assert_nonnull(strstr(text, "# keep this comment"));
        return 0;
    }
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
    if (g_atomic_int_get(&started) != 0) {
        fprintf(stderr, "two setters saved %d times immediately\n", g_atomic_int_get(&started));
        return 1;
    }
    pump(200);
    if (g_atomic_int_get(&started) != 1) {
        fprintf(stderr, "two setters caused %d saves, expected 1\n", g_atomic_int_get(&started));
        return 1;
    }
    if (prefs_int("sort", -1) != 1 || prefs_int("descending", -1) != 0) {
        fprintf(stderr, "saved values did not persist\n");
        return 1;
    }
    g_atomic_int_set(&started, 0);
    prefs_set_int("sort", 1);
    pump(120);
    if (g_atomic_int_get(&started) != 0) {
        fprintf(stderr, "setting the same value saved %d times\n", g_atomic_int_get(&started));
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
                        "-Wl,--wrap=g_key_file_save_to_file", "-Wl,--wrap=g_file_set_contents",
                        "-Wl,--wrap=g_thread_try_new", "-o", str(cls.binary),
                        str(source), str(PREFS), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_prefs(self, root, *args):
        env = dict(os.environ, XDG_CONFIG_HOME=str(root / "config"))
        result = subprocess.run([str(self.binary), *args], env=env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_slow_io_does_not_block_or_accumulate_writes(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            self.run_prefs(root, "slow")
            self.assertIn("sort=3", (root / "config/andesite/files.ini").read_text())

    def test_exit_flush_wins_over_in_flight_and_queued_snapshots(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            saved = root / "config/andesite/files.ini"
            saved.parent.mkdir(parents=True)
            saved.write_text("# keep this comment\n[Other]\nkeep=me\n")
            self.run_prefs(root, "slow-exit")
            text = saved.read_text()
            self.assertIn("sort=3", text)
            self.assertIn("# keep this comment", text)
            self.assertIn("keep=me", text)

    def test_exit_retries_failed_save(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            self.run_prefs(root, "retry-exit")
            saved = root / "config/andesite/files.ini"
            self.assertTrue(saved.is_file(), "closing Files lost a failed preference write")
            self.assertIn("sort=3", saved.read_text())

    def test_failed_background_save_retries_on_next_setter(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            self.run_prefs(root, "retry-live")

    def test_thread_unavailable_keeps_pending_data_for_shutdown(self):
        with tempfile.TemporaryDirectory() as d:
            root = Path(d)
            self.run_prefs(root, "no-thread")
            self.assertIn("sort=3", (root / "config/andesite/files.ini").read_text())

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
