"""Exercise Files tab signal wiring without touching real user files.

adw_tab_view_add_page() emits page-attached synchronously, so on_attached()
already connects changed and open-tab to the new view. Connecting them again in
add_tab() makes every changed event run twice and every open-tab create two tabs.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
HARNESS = r"""
#include <string.h>
#include "window.c"

/* --- Minimal FilesView: just enough of a tab child to drive the window --- */
struct _FilesView {
    AdwBin parent_instance;
    char *location;
    char *search;
};

G_DEFINE_FINAL_TYPE(FilesView, files_view, ADW_TYPE_BIN)

static guint status_calls;

static void files_view_dispose(GObject *object)
{
    FilesView *v = FILES_VIEW(object);
    g_clear_pointer(&v->location, g_free);
    g_clear_pointer(&v->search, g_free);
    G_OBJECT_CLASS(files_view_parent_class)->dispose(object);
}

static void files_view_class_init(FilesViewClass *class)
{
    G_OBJECT_CLASS(class)->dispose = files_view_dispose;
    g_signal_new("changed", FILES_TYPE_VIEW, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    g_signal_new("open-tab", FILES_TYPE_VIEW, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static void files_view_init(FilesView *v)
{
    (void)v;
}

FilesView *files_view_new(const char *location)
{
    FilesView *v = g_object_new(FILES_TYPE_VIEW, NULL);
    v->location = g_strdup(location ? location : "/");
    return v;
}

void files_view_go(FilesView *v, const char *location)
{
    g_free(v->location);
    v->location = g_strdup(location ? location : "/");
}

void files_view_select(FilesView *v, const char *path) { (void)v; (void)path; }
const char *files_view_get_location(FilesView *v) { return v->location; }
char *files_view_get_title(FilesView *v) { (void)v; return g_strdup("Fixture"); }
char *files_view_get_status(FilesView *v)
{
    status_calls++;
    (void)v;
    return g_strdup("0 items");
}
gboolean files_view_can_back(FilesView *v) { (void)v; return FALSE; }
gboolean files_view_can_forward(FilesView *v) { (void)v; return FALSE; }
gboolean files_view_can_up(FilesView *v) { (void)v; return FALSE; }
void files_view_back(FilesView *v) { (void)v; }
void files_view_forward(FilesView *v) { (void)v; }
void files_view_up(FilesView *v) { (void)v; }

void files_view_search(FilesView *v, const char *text)
{
    g_free(v->search);
    v->search = text && *text ? g_strdup(text) : NULL;
}

const char *files_view_get_search(FilesView *v) { return v->search; }
void files_view_focus(FilesView *v) { (void)v; }
void files_view_refresh_prefs(FilesView *v) { (void)v; }

GtkDropTarget *files_drop_target_new(const char *(*dest)(GtkWidget *widget))
{
    (void)dest;
    return GTK_DROP_TARGET(gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_COPY));
}

/* --- Window collaborators --- */
GListModel *files_jobs(void)
{
    static GListStore *jobs;
    if (!jobs)
        jobs = g_list_store_new(G_TYPE_OBJECT);
    return G_LIST_MODEL(jobs);
}
const char *files_job_title(FilesJob *job) { (void)job; return ""; }
char *files_job_detail(FilesJob *job) { (void)job; return g_strdup(""); }
double files_job_fraction(FilesJob *job) { (void)job; return -1; }
void files_job_cancel(FilesJob *job) { (void)job; }

int prefs_int(const char *key, int fallback) { (void)key; return fallback; }
void prefs_set_int(const char *key, int value) { (void)key; (void)value; }

void andesite_label(gpointer widget, const char *text) { (void)widget; (void)text; }
void andesite_toast(GtkWidget *widget, const char *format, ...) { (void)widget; (void)format; }
void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    (void)iface; (void)lifetime; (void)fn; (void)data;
}
void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime,
                        AndesiteSignalFunc fn, gpointer data)
{
    (void)iface; (void)signal; (void)lifetime; (void)fn; (void)data;
}
void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    (void)iface; (void)method; (void)params; (void)reason; (void)cancel; (void)callback; (void)data;
}
GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result; (void)error;
    return NULL;
}
char *andesite_error_text(const GError *error) { (void)error; return NULL; }
const char *andesite_dict_string(GVariant *dict, const char *key) { (void)dict; (void)key; return ""; }
gboolean andesite_dict_bool(GVariant *dict, const char *key) { (void)dict; (void)key; return FALSE; }
guint64 andesite_dict_uint(GVariant *dict, const char *key) { (void)dict; (void)key; return 0; }

int main(void)
{
    adw_init();
    g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestFilesTabs", G_APPLICATION_NON_UNIQUE);
    g_autoptr(GError) error = NULL;
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, &error));
    FilesWindow *w = files_window_new(GTK_APPLICATION(app));
    files_window_open(w, "/tmp", NULL);
    FilesView *first = current(w);
    g_assert_nonnull(first);
    AdwTabView *tabs = ADW_TAB_VIEW(w->tabs);
    g_assert_cmpuint(adw_tab_view_get_n_pages(tabs), ==, 1);

    /* One changed emission must run the window handler once. */
    int failed = 0;
    status_calls = 0;
    g_signal_emit_by_name(first, "changed");
    if (status_calls != 1) {
        fprintf(stderr, "changed emitted once ran the window handler %u times\n", status_calls);
        failed = 1;
    }

    /* One open-tab emission from the first tab must create one tab. */
    g_signal_emit_by_name(first, "open-tab", "/tmp/new");
    guint pages = adw_tab_view_get_n_pages(tabs);
    if (pages != 2) {
        fprintf(stderr, "open-tab emitted once created %u tabs (total pages %u)\n", pages - 1, pages);
        failed = 1;
    }
    if (failed)
        return 1;
    FilesView *second = FILES_VIEW(adw_tab_page_get_child(adw_tab_view_get_nth_page(tabs, 1)));
    if (g_strcmp0(files_view_get_location(second), "/tmp/new")) {
        fprintf(stderr, "new tab opened at %s instead of /tmp/new\n", files_view_get_location(second));
        return 1;
    }

    /* A tab created by open-tab must also have exactly one wiring. */
    g_signal_emit_by_name(second, "open-tab", "/tmp/third");
    if (adw_tab_view_get_n_pages(tabs) != 3) {
        fprintf(stderr, "open-tab in the new tab created %u tabs\n",
                adw_tab_view_get_n_pages(tabs) - 2);
        return 1;
    }
    FilesView *third = FILES_VIEW(adw_tab_page_get_child(adw_tab_view_get_nth_page(tabs, 2)));
    g_assert_cmpstr(files_view_get_location(third), ==, "/tmp/third");

    g_object_unref(w);
    return 0;
}
"""


class FilesTabs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gtk4", "libadwaita-1", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GTK/Adwaita development files")
        session = TOP / "src/shell/test-session"
        if not (session.is_file() and shutil.which("xvfb-run") and shutil.which("dbus-run-session")):
            raise unittest.SkipTest("needs test-session (xvfb-run and dbus-run-session)")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-files-tabs.")
        root = Path(cls.tmp.name)
        harness = root / "harness.c"
        harness.write_text(HARNESS)
        cls.binary = root / "files-tabs"
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gtk4", "libadwaita-1", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-missing-field-initializers",
             "-Werror", "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
             '-DANDESITE_VERSION="test"', '-DANDESITE_DATADIR="/usr/share"',
             "-I", str(TOP / "src/shell/files"), "-I", str(TOP / "src/shell/lib"),
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=60)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Files window harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_open_tab_and_changed_are_connected_once(self):
        env = dict(os.environ, GSK_RENDERER="cairo")
        result = subprocess.run([str(TOP / "src/shell/test-session"), str(self.binary)],
                                env=env, text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
