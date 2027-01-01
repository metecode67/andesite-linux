"""Software search ignores stale package and foreign-search callbacks."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/software/explore.c"

STUBS = r"""
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

typedef struct _Widget Widget;
typedef struct { GInitiallyUnownedClass parent_class; } WidgetClass;
struct _Widget {
    GInitiallyUnowned parent;
    GPtrArray *children;
    Widget *widget_parent;
    char *title;
};
G_DEFINE_TYPE(Widget, widget, G_TYPE_INITIALLY_UNOWNED)
static void widget_finalize(GObject *object)
{
    Widget *w = (Widget *)object;
    g_free(w->title);
    g_clear_pointer(&w->children, g_ptr_array_unref);
    G_OBJECT_CLASS(widget_parent_class)->finalize(object);
}
static void widget_class_init(WidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = widget_finalize;
}
static void widget_init(Widget *w)
{
    w->children = g_ptr_array_new_with_free_func(g_object_unref);
}
static Widget *widget_new(void)
{
    return g_object_new(widget_get_type(), NULL);
}
static void widget_set_title(Widget *w, const char *title)
{
    g_free(w->title);
    w->title = g_strdup(title ? title : "");
}

typedef Widget GtkWidget;
typedef Widget GtkBox;
typedef Widget GtkListBoxRow;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwPreferencesRow;
typedef Widget AdwActionRow;
typedef Widget AdwStatusPage;

#define GTK_BOX(w) ((GtkBox *)(w))
#define GTK_LIST_BOX_ROW(w) ((GtkListBoxRow *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_STATUS_PAGE(w) ((AdwStatusPage *)(w))
#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_ORIENTATION_VERTICAL 1
#undef G_SUBPROCESS
#define G_SUBPROCESS(x) ((GSubprocess *)(x))
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) ((void)0)
#define g_subprocess_communicate_utf8_finish test_subprocess_finish

static GtkWidget *gtk_box_new(int orientation, int spacing)
{
    (void)orientation;
    (void)spacing;
    return widget_new();
}
static void gtk_box_append(GtkBox *box, GtkWidget *child)
{
    if (child->widget_parent)
        g_ptr_array_remove(box->children, child);
    child->widget_parent = box;
    g_object_ref_sink(child);
    g_ptr_array_add(box->children, child);
}
static GtkWidget *gtk_widget_get_first_child(GtkWidget *widget)
{
    return widget->children->len ? g_ptr_array_index(widget->children, 0) : NULL;
}
static GtkWidget *gtk_widget_get_next_sibling(GtkWidget *widget)
{
    if (!widget->widget_parent)
        return NULL;
    GPtrArray *children = widget->widget_parent->children;
    for (guint i = 0; i + 1 < children->len; i++)
        if (g_ptr_array_index(children, i) == widget)
            return g_ptr_array_index(children, i + 1);
    return NULL;
}
static void widget_clear(GtkWidget *box)
{
    while (box->children->len)
        g_ptr_array_remove_index(box->children, box->children->len - 1);
}
static GtkWidget *page_scroller(GtkWidget *child, int width)
{
    (void)width;
    GtkWidget *scroll = widget_new();
    gtk_box_append(GTK_BOX(scroll), child);
    return scroll;
}

static GtkWidget *adw_preferences_group_new(void) { return widget_new(); }
static void adw_preferences_group_set_title(AdwPreferencesGroup *group, const char *title) { widget_set_title(group, title); }
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row) { gtk_box_append(GTK_BOX(group), row); }
static GtkWidget *adw_action_row_new(void) { return widget_new(); }
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean use_markup) { (void)row; (void)use_markup; }
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title) { widget_set_title(row, title); }
static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle) { (void)row; (void)subtitle; }
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *child)
{
    (void)row;
    g_object_ref_sink(child);
    g_object_unref(child);
}
static GtkWidget *gtk_image_new_from_icon_name(const char *name) { (void)name; return widget_new(); }
static void gtk_widget_add_css_class(GtkWidget *widget, const char *css) { (void)widget; (void)css; }
static void gtk_widget_set_tooltip_text(GtkWidget *widget, const char *text) { (void)widget; (void)text; }
static void gtk_list_box_row_set_activatable(GtkListBoxRow *row, gboolean activatable) { (void)row; (void)activatable; }
static GtkWidget *adw_status_page_new(void) { return widget_new(); }
static void adw_status_page_set_icon_name(AdwStatusPage *page, const char *icon) { (void)page; (void)icon; }
static void adw_status_page_set_title(AdwStatusPage *page, const char *title) { widget_set_title(page, title); }
static void adw_status_page_set_description(AdwStatusPage *page, const char *text) { (void)page; (void)text; }

typedef struct {
    const char *name, *summary, *package;
} App;
static const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *value = NULL;
    g_autoptr(GVariant) found = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_STRING);
    if (found)
        value = g_variant_get_string(found, NULL);
    if (!value)
        value = "";
    return value;
}
static gboolean andesite_dict_bool(GVariant *dict, const char *key)
{
    gboolean value = FALSE;
    g_autoptr(GVariant) found = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_BOOLEAN);
    if (found)
        value = g_variant_get_boolean(found);
    return value;
}
static App *store_app_of(const char *package) { (void)package; return NULL; }
static gboolean foreign_enabled = TRUE;
static int foreign_marker;
static GPtrArray *foreign_apps(void) { return foreign_enabled ? (GPtrArray *)&foreign_marker : NULL; }
static const char *foreign_title(void) { return "Debian"; }
static void show_details(const char *package) { (void)package; }
static void fill_grids(GtkWidget *box, const char *heading, gboolean (*want)(const App *a, gconstpointer data), gconstpointer data)
{
    (void)box;
    (void)heading;
    (void)want;
    (void)data;
}

typedef struct {
    GAsyncReadyCallback callback;
    gpointer data;
    char *text;
    GCancellable *cancel;
} Pending;
static Pending calls[32];
static int n_calls;
static Pending foreign_calls[32];
static int n_foreign;

static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    (void)iface;
    (void)method;
    (void)reason;
    g_autofree char *text = NULL;
    g_variant_get(params, "(s)", &text);
    g_variant_unref(g_variant_ref_sink(params));
    Pending *p = &calls[n_calls++];
    *p = (Pending){ callback, data, g_strdup(text), cancel ? g_object_ref(cancel) : NULL };
}

static gboolean foreign_run(const char *program, const char *action, const char *const *words,
                            GCancellable *cancel, GAsyncReadyCallback done, gpointer data, GError **error)
{
    (void)program;
    (void)action;
    (void)words;
    (void)error;
    if (!foreign_enabled)
        return FALSE;
    Pending *p = &foreign_calls[n_foreign++];
    *p = (Pending){ done, data, NULL, cancel ? g_object_ref(cancel) : NULL };
    return TRUE;
}

static GVariant *deliver_reply;
static GError *deliver_error;
static char *deliver_out;
static gboolean deliver_success;

static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result;
    if (deliver_error) {
        g_propagate_error(error, deliver_error);
        deliver_error = NULL;
        return NULL;
    }
    return deliver_reply ? g_variant_ref(deliver_reply) : NULL;
}

static gboolean test_subprocess_finish(GSubprocess *subprocess, GAsyncResult *result,
                                       char **out, char **errout, GError **error)
{
    (void)subprocess;
    (void)result;
    if (errout)
        *errout = NULL;
    if (deliver_error) {
        g_propagate_error(error, deliver_error);
        deliver_error = NULL;
        return FALSE;
    }
    if (!deliver_success)
        return FALSE;
    if (out)
        *out = g_strdup(deliver_out ? deliver_out : "");
    return TRUE;
}

typedef void (*AndesiteFunc)(gpointer);
static AndesiteFunc watch_fn;
static gpointer watch_data;
static void unwatch(gpointer data, GObject *gone)
{
    watch_fn = NULL;
    watch_data = NULL;
}
static void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    g_object_weak_ref(G_OBJECT(lifetime), unwatch, NULL);
    watch_fn = fn;
    watch_data = data;
    fn(data);
}
"""

MAIN = r"""
static void pump(int milliseconds)
{
    gint64 end = g_get_monotonic_time() + (gint64)milliseconds * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}

static gboolean tree_has_title(GtkWidget *widget, const char *title)
{
    if (widget->title && g_str_equal(widget->title, title))
        return TRUE;
    for (guint i = 0; i < widget->children->len; i++)
        if (tree_has_title(g_ptr_array_index(widget->children, i), title))
            return TRUE;
    return FALSE;
}

static GVariant *reply_with_name(const char *name)
{
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    if (name) {
        g_variant_builder_open(&list, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&list, "{sv}", "name", g_variant_new_string(name));
        g_variant_builder_add(&list, "{sv}", "summary", g_variant_new_string("stale result"));
        g_variant_builder_add(&list, "{sv}", "installed", g_variant_new_boolean(FALSE));
        g_variant_builder_close(&list);
    }
    return g_variant_ref_sink(g_variant_new("(@aa{sv})", g_variant_builder_end(&list)));
}

static void pending_free(Pending *p)
{
    g_clear_object(&p->cancel);
    g_free(p->text);
}

static void deliver_call(int index, GVariant *reply, GError *error)
{
    Pending p = calls[index];
    calls[index].callback = NULL;
    deliver_reply = reply ? g_variant_ref(reply) : NULL;
    deliver_error = error;
    p.callback(NULL, NULL, p.data);
    pending_free(&p);
    g_clear_pointer(&deliver_reply, g_variant_unref);
}

static void deliver_foreign(int index, const char *out, GError *error)
{
    Pending p = foreign_calls[index];
    foreign_calls[index].callback = NULL;
    g_free(deliver_out);
    deliver_out = g_strdup(out);
    deliver_success = out != NULL;
    deliver_error = error;
    p.callback(NULL, NULL, p.data);
    pending_free(&p);
}

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s\n", message); \
        return 1; \
    } \
} while (0)

int main(void)
{
    GtkWidget *page = GTK_WIDGET(g_object_ref_sink(search_new()));
    Search *s = g_object_get_data(G_OBJECT(page), "search");

    search_set_text(page, "first");
    watch_fn(watch_data); /* catalogue update while the person is typing */
    CHECK(n_calls == 0 && n_foreign == 0, "catalogue change ran the pending search early");
    pump(180);
    CHECK(n_calls == 1 && n_foreign == 1, "first query did not start both searches");

    guint first_generation = s->generation;
    search_set_text(page, "second");
    pump(180);
    CHECK(n_calls == 2 && n_foreign == 2, "second query did not start both searches");
    CHECK(s->generation != first_generation, "second search did not advance the generation");

    g_autoptr(GVariant) stale = reply_with_name("stale-own");
    deliver_call(0, stale, NULL);
    CHECK(!tree_has_title(page, "stale-own"), "a stale package result was added to the current query");
    CHECK(s->waiting == 2, "a stale package callback changed the waiting count");

    deliver_foreign(0, "package\tStale Foreign\t1.0\t\tlibs\tstale foreign\n", NULL);
    CHECK(!tree_has_title(page, "Stale Foreign"), "a stale foreign result was added to the current query");
    CHECK(s->waiting == 2, "a stale foreign callback changed the waiting count");

    g_autoptr(GVariant) empty = reply_with_name(NULL);
    deliver_call(1, empty, NULL);
    CHECK(s->waiting == 1, "the current package search did not count down");
    deliver_foreign(1, "", NULL);
    CHECK(s->waiting == 0, "the current foreign search did not count down");
    CHECK(tree_has_title(page, "Nothing Found"), "the completed empty search did not show Nothing Found");

    search_set_text(page, "third");
    pump(180);
    CHECK(n_calls == 3 && n_foreign == 3, "third query did not start both searches");
    search_set_text(page, "");
    watch_fn(watch_data);
    CHECK(!s->own && !s->foreign && !s->waiting, "old catalogue rows survived refresh");
    pump(180);
    CHECK(s->own == NULL && s->foreign == NULL && s->waiting == 0, "clearing did not reset the search");
    g_autoptr(GVariant) after_clear = reply_with_name("stale-after-clear");
    deliver_call(2, after_clear, NULL);
    deliver_foreign(2, "package\tStale After Clear\t1.0\t\tlibs\tstale after clear\n", NULL);
    CHECK(!tree_has_title(page, "stale-after-clear"), "a stale result appeared after clearing the search");
    CHECK(!tree_has_title(page, "Stale After Clear"), "a stale foreign result appeared after clearing the search");
    CHECK(s->own == NULL && s->foreign == NULL, "a stale callback recreated a cleared search box");

    search_set_text(page, "fourth");
    pump(180);
    CHECK(n_calls == 4 && n_foreign == 4, "fourth query did not start both searches");
    /* GTK and accessibility may retain the child after the scroller (which
     * owns Search) has been destroyed. A store watch must not outlive that
     * owner even while the pending jobs still hold Search. */
    GtkWidget *held_child = g_object_ref(s->box);
    search_set_text(page, "closing");
    g_object_unref(page);
    pump(180);
    CHECK(n_calls == 4 && n_foreign == 4, "a search was started after closing the page");
    CHECK(!watch_fn && !watch_data, "store watcher outlived its Search owner");
    g_object_unref(held_child);
    /* The page is gone; delivering its pending callbacks must only release Search. */
    g_autoptr(GVariant) after_destroy = reply_with_name("after-destroy");
    deliver_call(3, after_destroy, NULL);
    deliver_foreign(3, "package\tAfter Destroy\t1.0\t\tlibs\tafter destroy\n", NULL);
    puts("software search callbacks: ok");
    return 0;
}
"""


class SoftwareSearchStale(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        probe = subprocess.run(["pkg-config", "--exists", "gio-2.0"])
        if probe.returncode:
            raise unittest.SkipTest("needs the GIO development files")
        source = PAGE.read_text()
        start = source.index("/* --- search --- */")
        cls.tmp = tempfile.TemporaryDirectory()
        root = Path(cls.tmp.name)
        harness = root / "software-search-stale.c"
        cls.binary = root / "software-search-stale"
        harness.write_text(STUBS + source[start:] + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
                        "-o", str(cls.binary), str(harness), *flags], check=True, timeout=30)
        cls.env = dict(os.environ, GSETTINGS_BACKEND="memory")

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_stale_callbacks_are_ignored_and_search_survives_destroy(self):
        result = subprocess.run([str(self.binary)], env=self.env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
