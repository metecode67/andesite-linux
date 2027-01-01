"""Exercise the Files window search entry without touching real user files.

A folder-listing batch, monitor event or status answer emits "changed" while the
GtkSearchEntry is still inside its 250 ms search delay. The window must not write
the old, not-yet-committed query back into the entry. Switching tabs must still
restore each tab's own query.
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
char *files_view_get_status(FilesView *v) { (void)v; return g_strdup("0 items"); }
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

static void wait_for_query(FilesView *v, const char *expected)
{
    gint64 end = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
    while (g_strcmp0(files_view_get_search(v), expected) && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    g_assert_cmpstr(files_view_get_search(v), ==, expected);
}

int main(void)
{
    adw_init();
    g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestFilesWindow", G_APPLICATION_NON_UNIQUE);
    g_autoptr(GError) error = NULL;
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, &error));
    FilesWindow *w = files_window_new(GTK_APPLICATION(app));
    files_window_open(w, "/tmp", NULL);
    FilesView *first = current(w);
    g_assert_nonnull(first);

    /* Search is open and the user typed, but GtkSearchEntry has not yet emitted
     * search-changed. A batch/status/monitor "changed" must not erase it. */
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(w->search_bar), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(w->search), "report");
    g_assert_null(files_view_get_search(first));
    g_signal_emit_by_name(first, "changed");
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(w->search)), ==, "report");
    g_assert_true(gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar)));

    /* Once the real GtkSearchEntry delay expires, the tab owns the query. */
    wait_for_query(first, "report");

    /* A new selected tab starts with its own (empty) query. */
    FilesView *second = add_tab(w, "/tmp", TRUE);
    g_assert_true(current(w) == second);
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(w->search)), ==, "");
    g_assert_false(gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar)));

    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(w->search_bar), TRUE);
    gtk_editable_set_text(GTK_EDITABLE(w->search), "notes");
    wait_for_query(second, "notes");

    /* Switching back and forth restores the query and search bar of each tab. */
    AdwTabView *tabs = ADW_TAB_VIEW(w->tabs);
    adw_tab_view_set_selected_page(tabs, adw_tab_view_get_page(tabs, GTK_WIDGET(first)));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(w->search)), ==, "report");
    g_assert_true(gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar)));
    adw_tab_view_set_selected_page(tabs, adw_tab_view_get_page(tabs, GTK_WIDGET(second)));
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(w->search)), ==, "notes");
    g_assert_true(gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar)));

    g_object_unref(w);
    return 0;
}
"""


class FilesWindowSearch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gtk4", "libadwaita-1", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GTK/Adwaita development files")
        session = TOP / "src/shell/test-session"
        if not (session.is_file() and shutil.which("xvfb-run") and shutil.which("dbus-run-session")):
            raise unittest.SkipTest("needs test-session (xvfb-run and dbus-run-session)")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-files-window.")
        root = Path(cls.tmp.name)
        harness = root / "harness.c"
        harness.write_text(HARNESS)
        cls.binary = root / "files-window"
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

    def test_typing_survives_changed_and_tabs_restore_queries(self):
        env = dict(os.environ, GSK_RENDERER="cairo")
        result = subprocess.run([str(TOP / "src/shell/test-session"), str(self.binary)],
                                env=env, text=True, capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
