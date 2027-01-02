#!/usr/bin/env python3
"""Overlapping AppImage list requests must keep the latest snapshot.

usage: test_foreign_images_order.py [BUILD]

Compiles the real src/shell/software/foreign.c with a small harness and a fake
andesite-appimage command. BUILD is accepted like the other tests/software
scripts; this test builds the small harness itself and needs no desktop build.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
FOREIGN = TOP / "src/shell/software/foreign.c"

HARNESS = r'''
#include "software.h"
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static int merge_count;
static char *merge_names[8];

void app_free(gpointer p)
{
    App *a = p;
    if (!a)
        return;
    g_free(a->package);
    g_free(a->id);
    g_free(a->name);
    g_free(a->summary);
    g_free(a->icon);
    g_free(a->version);
    g_strfreev(a->categories);
    g_free(a);
}

void store_merge(void)
{
    GPtrArray *list = foreign_images();
    const char *name = list && list->len ? ((App *)g_ptr_array_index(list, 0))->name : "none";
    if (merge_count < (int)G_N_ELEMENTS(merge_names))
        merge_names[merge_count] = g_strdup(name);
    merge_count++;
    printf("MERGE %s\n", name);
    fflush(stdout);
}

static void pump_once(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static gboolean wait_for(const char *path, gint64 timeout_us)
{
    gint64 end = g_get_monotonic_time() + timeout_us;
    while (!g_file_test(path, G_FILE_TEST_EXISTS)) {
        if (g_get_monotonic_time() >= end)
            return FALSE;
        pump_once();
        g_usleep(2000);
    }
    return TRUE;
}

static gboolean wait_pid_gone(const char *path, gint64 timeout_us)
{
    gint64 end = g_get_monotonic_time() + timeout_us;
    while (g_get_monotonic_time() < end) {
        pump_once();
        g_autofree char *text = NULL;
        if (g_file_get_contents(path, &text, NULL, NULL) && *text) {
            g_autofree char *proc = g_strdup_printf("/proc/%.*s", (int)strcspn(text, "\n"), text);
            if (!g_file_test(proc, G_FILE_TEST_EXISTS))
                return TRUE;
        }
        g_usleep(5000);
    }
    return FALSE;
}

int main(void)
{
    const char *state = g_getenv("STATE");
    g_autofree char *started = g_build_filename(state, "first-started", NULL);
    g_autofree char *release = g_build_filename(state, "release-first", NULL);
    g_autofree char *pid = g_build_filename(state, "first-pid", NULL);

    foreign_images_changed();
    if (!wait_for(started, 5 * G_USEC_PER_SEC)) {
        fputs("first list did not start\n", stderr);
        return 2;
    }
    foreign_images_changed();
    gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (merge_count < 1 && g_get_monotonic_time() < end) {
        pump_once();
        g_usleep(2000);
    }
    if (merge_count < 1) {
        fputs("second list was not applied\n", stderr);
        return 3;
    }
    g_file_set_contents(release, "", 0, NULL);
    if (!wait_pid_gone(pid, 5 * G_USEC_PER_SEC)) {
        fputs("first list did not end\n", stderr);
        return 4;
    }
    /* Let the completed stale reply run its callback. The old code applies it
     * and calls store_merge; the fixed code ignores or cancels it. */
    end = g_get_monotonic_time() + 500 * 1000;
    while (merge_count < 2 && g_get_monotonic_time() < end) {
        pump_once();
        g_usleep(2000);
    }
    GPtrArray *list = foreign_images();
    printf("FINAL %s\n", list && list->len ? ((App *)g_ptr_array_index(list, 0))->name : "none");
    for (int i = 0; i < merge_count && i < (int)G_N_ELEMENTS(merge_names); i++)
        printf("MERGED %s\n", merge_names[i]);
    printf("MERGES %d\n", merge_count);
    return 0;
}
'''

FAKE = r'''#!/bin/sh
set -eu
state=$STATE
while ! mkdir "$state/lock" 2>/dev/null; do sleep 0.01; done
n=1
[ ! -f "$state/count" ] || n=$(( $(cat "$state/count") + 1 ))
echo "$n" > "$state/count"
rmdir "$state/lock"
if [ "$n" = 1 ]; then
    echo $$ > "$state/first-pid"
    : > "$state/first-started"
    while [ ! -e "$state/release-first" ]; do sleep 0.02; done
    printf 'app\tappimage-old\tappimage-old.desktop\tOld App\tOld snapshot\tUtility;\told\t1.0\t1000\n'
else
    printf 'app\tappimage-new\tappimage-new.desktop\tNew App\tLatest snapshot\tUtility;\tnew\t2.0\t2000\n'
fi
'''


class ForeignImagesOrder(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gtk4", "libadwaita-1", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs GTK, libadwaita and GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="foreign-images-order.")
        root = Path(cls.tmp.name)
        source = root / "harness.c"
        source.write_text(HARNESS)
        cls.binary = root / "foreign-images-order"
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gtk4", "libadwaita-1", "gio-2.0"], text=True))
        subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
             "-I", str(TOP / "src/shell/software"), "-I", str(TOP / "src/shell/lib"),
             "-o", str(cls.binary), str(source), str(FOREIGN), *flags],
            check=True, timeout=60)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_old_first_reply_is_not_applied_after_latest(self):
        with tempfile.TemporaryDirectory(prefix="foreign-images-state.") as tmp:
            root = Path(tmp)
            state, bindir = root / "state", root / "bin"
            state.mkdir()
            bindir.mkdir()
            fake = bindir / "andesite-appimage"
            fake.write_text(FAKE)
            fake.chmod(0o755)
            helper = bindir / "quarry-debian"
            helper.write_text("#!/bin/sh\nexit 0\n")
            helper.chmod(0o755)
            env = dict(os.environ, PATH=f"{bindir}:{os.environ['PATH']}", STATE=str(state))
            result = subprocess.run([str(self.binary)], env=env, capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            lines = result.stdout.splitlines()
            final = next((line.split(" ", 1)[1] for line in lines if line.startswith("FINAL ")), None)
            merged = [line.split(" ", 1)[1] for line in lines if line.startswith("MERGED ")]
            self.assertEqual(final, "New App", result.stdout)
            self.assertNotIn("Old App", merged, result.stdout)


if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        del sys.argv[1]
    unittest.main()
