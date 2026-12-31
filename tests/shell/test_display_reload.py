#!/usr/bin/env python3
"""Standalone regression for the Display query's cancellation on spawn failure.

Run with Python 3, a C compiler and development files for gio-2.0:
  python3 -B tests/shell/test_display_reload.py

This exercises the real query functions with GLib subprocesses, not a display
server. Only the GTK page/root and rendering are substituted. It is independent
of the Settings Meson registration while that is being changed elsewhere.
"""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

TOP = Path(__file__).resolve().parents[2]
SOURCE = TOP / "src/shell/settings/page-display.c"

PREFIX = r'''
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>

typedef GObject GtkWidget;
typedef GObject AdwPreferencesPage;
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)
#define ADW_PREFERENCES_PAGE(page) (page)
static GObject *gtk_widget_get_root(GObject *page) { return page; }

static GPtrArray *parse_outputs(const char *text)
{
    GPtrArray *outputs = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(outputs, g_strdup(text));
    return outputs;
}

static void show_outputs(AdwPreferencesPage *page, GPtrArray *outputs)
{
    g_object_set_data_full(page, "rendered", g_strdup(outputs->pdata[0]), g_free);
}
'''

SUFFIX = r'''
static int fake_randr(void)
{
    g_assert_true(g_file_set_contents("started", "", 0, NULL));
    gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (!g_file_test("release", G_FILE_TEST_EXISTS)) {
        if (g_get_monotonic_time() >= end)
            return 2;
        g_usleep(1000);
    }
    puts("First stale monitor");
    return 0;
}

int main(int argc, char **argv)
{
    g_autofree char *name = g_path_get_basename(argv[0]);
    if (g_str_equal(name, "wlr-randr"))
        return fake_randr();
    g_autoptr(GtkWidget) page = g_object_new(G_TYPE_OBJECT, NULL);
    reload(page);
    gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (!g_file_test("started", G_FILE_TEST_EXISTS)) {
        g_assert_cmpint(g_get_monotonic_time(), <, end);
        g_usleep(1000);
    }
    Randr *r = g_object_get_data(page, "randr");
    g_assert_nonnull(r);
    GWeakRef old;
    g_weak_ref_init(&old, r->proc);

    /* A monitor event supersedes the first query, but the executable is
     * unavailable this time, e.g. while the installation is being updated. */
    g_assert_cmpint(g_rename("wlr-randr", "unavailable"), ==, 0);
    reload(page);
    g_assert_true(g_file_set_contents("release", "", 0, NULL));

    /* Wait for the actual subprocess and its asynchronous callback to die,
     * rather than checking the page before a late result can arrive. */
    end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (TRUE) {
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_autoptr(GObject) proc = g_weak_ref_get(&old);
        if (!proc)
            break;
        g_assert_cmpint(g_get_monotonic_time(), <, end);
        g_usleep(1000);
    }
    g_weak_ref_clear(&old);
    const char *rendered = g_object_get_data(page, "rendered");
    if (rendered) {
        g_printerr("stale output rendered after replacement spawn failed: %s", rendered);
        return 1;
    }
    puts("display: failed replacement does not render the superseded result");
    return 0;
}
'''


def run(source):
    # Include the exact functions under test, since they are static and normally
    # live in a GTK translation unit. Fail if their boundaries change.
    text = source.read_text()
    start = text.index("typedef struct {\n    GCancellable *cancel;\n    GSubprocess *proc;")
    stop = text.index("static void on_monitors(", start)
    code = PREFIX + text[start:stop] + SUFFIX
    if "GIO_CFLAGS" in os.environ and "GIO_LIBS" in os.environ:
        flags = shlex.split(os.environ["GIO_CFLAGS"])
        libs = shlex.split(os.environ["GIO_LIBS"])
    else:
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "gio-2.0"], text=True))
        libs = shlex.split(subprocess.check_output(["pkg-config", "--libs", "gio-2.0"], text=True))
    compiler = shlex.split(os.environ.get("CC", "cc"))

    with tempfile.TemporaryDirectory(prefix="display-reload-") as tmp:
        work = Path(tmp)
        fixture = work / "fixture.c"
        fixture.write_text(code)
        binary = work / "fixture"
        subprocess.run(compiler + ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter"]
                       + flags + [str(fixture), "-o", str(binary)] + libs, check=True)
        (work / "wlr-randr").symlink_to(binary)
        subprocess.run([binary], cwd=work, env={**os.environ, "PATH": str(work)},
                       timeout=20, check=True)


if __name__ == "__main__":
    run(Path(sys.argv[1]) if len(sys.argv) == 2 else SOURCE)
