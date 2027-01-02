"""Settings Updates page: hidden pages must not request ListUpdates or rebuild rows."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-updates.c"

STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _Widget Widget;
typedef struct { GObjectClass parent_class; } WidgetClass;
struct _Widget {
    GObject parent;
    char *title, *subtitle;
    gboolean visible;
    guint rows, clears;
};
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)
static void widget_finalize(GObject *o)
{
    Widget *w = (Widget *)o;
    g_free(w->title);
    g_free(w->subtitle);
    G_OBJECT_CLASS(widget_parent_class)->finalize(o);
}
static void widget_class_init(WidgetClass *k)
{
    G_OBJECT_CLASS(k)->finalize = widget_finalize;
}
static void widget_init(Widget *w) { (void)w; }
static Widget *widget_new(void) { return g_object_new(widget_get_type(), NULL); }

typedef Widget GtkWidget;
typedef Widget GtkImage;
typedef Widget GtkButton;
typedef Widget GtkProgressBar;
typedef Widget AdwPreferencesPage;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesRow;
typedef Widget AndesiteJob;
typedef void (*AndesiteFunc)(gpointer);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_IMAGE(w) ((GtkImage *)(w))
#define GTK_BUTTON(w) ((GtkButton *)(w))
#define GTK_PROGRESS_BAR(w) ((GtkProgressBar *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define GTK_ALIGN_CENTER 0

static Widget *groups[32];
static guint n_groups;

static guint test_connect(gpointer instance, const char *signal, GCallback callback, gpointer data)
{
    if (g_strcmp0(signal, "map") == 0 || g_strcmp0(signal, "unmap") == 0) {
        union { GCallback cb; gpointer p; } u = { callback };
        char *key = g_strdup_printf("%s-cb", signal), *key_data = g_strdup_printf("%s-data", signal);
        g_object_set_data(instance, key, u.p);
        g_object_set_data(instance, key_data, data);
        g_free(key);
        g_free(key_data);
    }
    return 1;
}
static GCallback pointer_callback(gpointer p)
{
    union { GCallback cb; gpointer p; } u = { .p = p };
    return u.cb;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    test_connect((instance), (signal), (GCallback)(callback), (data))

static AdwPreferencesPage *page_new(void) { return (AdwPreferencesPage *)widget_new(); }
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page;
    Widget *g = widget_new();
    g->subtitle = g_strdup(description);
    g->title = g_strdup(title ? title : "");
    if (n_groups < G_N_ELEMENTS(groups))
        groups[n_groups++] = g;
    return (AdwPreferencesGroup *)g;
}
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    (void)group;
    (void)row;
}
static void row_system_switch(AdwPreferencesGroup *group, const char *title, const char *subtitle,
                              const char *iface, const char *prop, const char *method, const char *reason)
{
    (void)group;
    (void)title;
    (void)subtitle;
    (void)iface;
    (void)prop;
    (void)method;
    (void)reason;
}
static GtkWidget *flat_button(const char *what, const char *tooltip, gboolean is_icon)
{
    (void)what;
    (void)tooltip;
    (void)is_icon;
    return (GtkWidget *)widget_new();
}
static GtkWidget *adw_action_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *gtk_progress_bar_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *gtk_image_new(void) { return (GtkWidget *)widget_new(); }
static void gtk_image_set_pixel_size(GtkImage *image, int size)
{
    (void)image;
    (void)size;
}
static void gtk_image_set_from_icon_name(GtkImage *image, const char *name)
{
    (void)image;
    (void)name;
}
static void gtk_widget_set_size_request(GtkWidget *w, int width, int height)
{
    (void)w;
    (void)width;
    (void)height;
}
static void gtk_widget_set_valign(GtkWidget *w, int align)
{
    (void)w;
    (void)align;
}
static void gtk_widget_set_visible(GtkWidget *w, gboolean visible) { ((Widget *)w)->visible = visible; }
static void gtk_widget_set_sensitive(GtkWidget *w, gboolean sensitive)
{
    (void)w;
    (void)sensitive;
}
static void gtk_widget_add_css_class(GtkWidget *w, const char *name)
{
    (void)w;
    (void)name;
}
static void gtk_widget_remove_css_class(GtkWidget *w, const char *name)
{
    (void)w;
    (void)name;
}
static void gtk_button_set_label(GtkButton *button, const char *label)
{
    (void)button;
    (void)label;
}
static void gtk_progress_bar_set_fraction(GtkProgressBar *bar, double fraction)
{
    (void)bar;
    (void)fraction;
}
static void gtk_progress_bar_pulse(GtkProgressBar *bar) { (void)bar; }
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title)
{
    g_free(((Widget *)row)->title);
    ((Widget *)row)->title = g_strdup(title);
}
static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle)
{
    g_free(((Widget *)row)->subtitle);
    ((Widget *)row)->subtitle = g_strdup(subtitle);
}
static void adw_action_row_add_prefix(AdwActionRow *row, GtkWidget *w)
{
    (void)row;
    (void)w;
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *w)
{
    (void)row;
    (void)w;
}
static GtkWidget *row_info(AdwPreferencesGroup *group, const char *title, const char *value)
{
    (void)group;
    (void)title;
    (void)value;
    return (GtkWidget *)widget_new();
}
static void group_track(AdwPreferencesGroup *group, GtkWidget *row)
{
    (void)row;
    if (group)
        ((Widget *)group)->rows++;
}
static void group_clear(AdwPreferencesGroup *group)
{
    if (!group)
        return;
    ((Widget *)group)->clears++;
    ((Widget *)group)->rows = 0;
}
static char *format_size(guint64 bytes) { return g_strdup_printf("%" G_GUINT64_FORMAT " B", bytes); }

static gboolean andesite_system_available(void) { return TRUE; }
static gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback)
{
    (void)iface;
    (void)prop;
    return fallback;
}
static gint64 andesite_get_int(const char *iface, const char *prop, gint64 fallback)
{
    (void)iface;
    (void)prop;
    return fallback;
}
static void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{
    (void)iface;
    (void)lifetime;
    (void)fn;
    (void)user_data;
}
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    (void)format;
}
static void andesite_shell_call(const char *method, GVariant *params)
{
    (void)method;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
}

static AndesiteJob *andesite_job_new(const char *path)
{
    (void)path;
    return (AndesiteJob *)widget_new();
}
static double andesite_job_get_percent(AndesiteJob *job)
{
    (void)job;
    return -1;
}
static const char *andesite_job_get_message(AndesiteJob *job)
{
    (void)job;
    return "";
}
static gboolean andesite_job_is_finished(AndesiteJob *job)
{
    (void)job;
    return TRUE;
}
static void andesite_job_cancel(AndesiteJob *job) { (void)job; }

static const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *s = NULL;
    return dict && g_variant_lookup(dict, key, "&s", &s) ? s : "";
}
static guint64 andesite_dict_uint(GVariant *dict, const char *key)
{
    guint64 u = 0;
    return dict && g_variant_lookup(dict, key, "t", &u) ? u : 0;
}

static void (*packages_signal)(GVariant *, gpointer);
static gpointer packages_signal_data;
static void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime,
                               void (*fn)(GVariant *, gpointer), gpointer data)
{
    (void)iface;
    (void)lifetime;
    if (g_str_equal(signal, "Changed")) {
        packages_signal = fn;
        packages_signal_data = data;
    }
}

typedef struct { char *method; GTask *task; } FakeCall;
static GPtrArray *calls;
static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    (void)iface;
    (void)reason;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    if (!calls)
        calls = g_ptr_array_new();
    FakeCall *c = g_new0(FakeCall, 1);
    c->method = g_strdup(method);
    c->task = g_task_new(NULL, cancel, callback, data);
    g_ptr_array_add(calls, c);
}
static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
static char *andesite_error_text(const GError *error)
{
    return error ? g_strdup(error->message) : NULL;
}
"""

MAIN = r"""
static GVariant *make_updates_list(guint n)
{
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
    for (guint i = 0; i < n; i++) {
        g_autofree char *name = g_strdup_printf("Package %u", i);
        GVariantBuilder d;
        g_variant_builder_init(&d, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&d, "{sv}", "name", g_variant_new_string(name));
        g_variant_builder_add(&d, "{sv}", "installed", g_variant_new_string("1.0"));
        g_variant_builder_add(&d, "{sv}", "version", g_variant_new_string("1.1"));
        g_variant_builder_add(&d, "{sv}", "size", g_variant_new_uint64(4096));
        g_variant_builder_add_value(&b, g_variant_builder_end(&d));
    }
    return g_variant_builder_end(&b);
}

static void deliver(guint index, GVariant *list)
{
    FakeCall *c = calls->pdata[index];
    GVariant *reply = g_variant_ref_sink(g_variant_new("(@aa{sv})", list));
    g_task_return_pointer(c->task, reply, (GDestroyNotify)g_variant_unref);
}

static void deliver_cancelled(guint index)
{
    FakeCall *c = calls->pdata[index];
    g_task_return_new_error(c->task, G_IO_ERROR, G_IO_ERROR_CANCELLED, "cancelled");
}

static void deliver_error(guint index, const char *message)
{
    FakeCall *c = calls->pdata[index];
    g_task_return_new_error(c->task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", message);
}

static void pump(void)
{
    for (guint i = 0; i < 1000 && g_main_context_iteration(NULL, FALSE); i++)
        ;
}

static void emit_page(GtkWidget *page, const char *signal)
{
    g_autofree char *cb_key = g_strdup_printf("%s-cb", signal);
    g_autofree char *data_key = g_strdup_printf("%s-data", signal);
    GCallback cb = pointer_callback(g_object_get_data(G_OBJECT(page), cb_key));
    gpointer data = g_object_get_data(G_OBJECT(page), data_key);
    g_assert_nonnull(cb);
    ((void (*)(GtkWidget *, gpointer))(void *)cb)(page, data);
}

static void emit_packages(void)
{
    g_assert_nonnull(packages_signal);
    packages_signal(NULL, packages_signal_data);
}

static Widget *find_group(const char *title)
{
    for (guint i = 0; i < n_groups; i++)
        if (g_strcmp0(groups[i]->title, title) == 0)
            return groups[i];
    return NULL;
}

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "%s\n", msg); return 1; } } while (0)

int main(void)
{
    GtkWidget *page = page_updates_new();
    Widget *group = find_group("Ready to install");
    CHECK(packages_signal != NULL, "Packages.Changed was not connected");
    CHECK(group != NULL, "Ready to install group was not created");
    CHECK(calls == NULL || calls->len == 0, "ListUpdates was called before the page was mapped");
    CHECK(group->rows == 0 && group->clears == 0, "updates rows were built before map");

    emit_page(page, "map");
    CHECK(calls && calls->len == 1, "initial map should request ListUpdates once");
    CHECK(g_strcmp0(((FakeCall *)calls->pdata[0])->method, "ListUpdates") == 0,
          "initial request is not ListUpdates");
    deliver(0, make_updates_list(2));
    pump();
    CHECK(group->rows == 2 && group->clears == 1, "initial ListUpdates rows were not built once");

    emit_packages();
    CHECK(calls->len == 2, "visible Packages.Changed did not refresh ListUpdates");
    deliver(1, make_updates_list(1));
    pump();
    CHECK(group->rows == 1 && group->clears == 2, "visible refresh did not rebuild rows");

    emit_page(page, "unmap");
    emit_packages();
    emit_packages();
    emit_packages();
    pump();
    CHECK(calls->len == 2, "hidden Packages.Changed issued ListUpdates");
    CHECK(group->rows == 1 && group->clears == 2, "hidden signals rebuilt updates rows");

    emit_page(page, "map");
    CHECK(calls->len == 3, "remapping after hidden signals must request ListUpdates once");
    deliver(2, make_updates_list(3));
    pump();
    CHECK(group->rows == 3 && group->clears == 3, "remap refresh did not install the latest rows");

    emit_page(page, "unmap");
    emit_packages();
    emit_page(page, "map");
    CHECK(calls->len == 4, "remap after a hidden signal did not start ListUpdates");
    GCancellable *cancel = g_task_get_cancellable(((FakeCall *)calls->pdata[3])->task);
    CHECK(cancel != NULL && !g_cancellable_is_cancelled(cancel), "in-flight ListUpdates has no live cancellable");
    emit_page(page, "unmap");
    CHECK(g_cancellable_is_cancelled(cancel), "unmap did not cancel in-flight ListUpdates");
    deliver_cancelled(3);
    pump();
    CHECK(group->rows == 3 && group->clears == 3, "cancelled hidden response rebuilt rows");
    emit_page(page, "map");
    CHECK(calls->len == 5, "remap after a cancelled load must retry ListUpdates");
    deliver(4, make_updates_list(2));
    pump();
    CHECK(group->rows == 2 && group->clears == 4, "retry after cancel did not install the latest rows");

    emit_packages();
    CHECK(calls->len == 6, "visible signal did not start a fresh ListUpdates");
    emit_packages();
    CHECK(calls->len == 7, "second visible signal did not supersede the first");
    deliver(5, make_updates_list(9));
    pump();
    CHECK(group->rows == 2 && group->clears == 4, "obsolete ListUpdates reply rebuilt rows");
    deliver(6, make_updates_list(1));
    pump();
    CHECK(group->rows == 1 && group->clears == 5, "latest ListUpdates reply was not installed");

    emit_page(page, "unmap");
    emit_page(page, "map");
    CHECK(calls->len == 7, "clean remap should not reload");

    emit_packages();
    CHECK(calls->len == 8, "missing request before hidden reply test");
    emit_page(page, "unmap");
    deliver(7, make_updates_list(8));
    pump();
    CHECK(group->rows == 1 && group->clears == 5, "hidden late reply rebuilt rows");
    emit_page(page, "map");
    CHECK(calls->len == 9, "remap after hidden late reply must request ListUpdates once");
    deliver(8, make_updates_list(2));
    pump();
    CHECK(group->rows == 2 && group->clears == 6, "remap after hidden late reply did not install rows");

    emit_packages();
    CHECK(calls->len == 10, "missing request before close");
    GWeakRef weak;
    g_weak_ref_init(&weak, page);
    g_object_unref(page);
    g_autoptr(GObject) gone = g_weak_ref_get(&weak);
    g_weak_ref_clear(&weak);
    CHECK(!gone, "pending callback kept the closed page alive");
    deliver_error(9, "closed error");
    pump();
    CHECK(group->rows == 2 && group->clears == 6, "closed callback touched retained fixture group");
    return 0;
}
"""


class SettingsUpdatesVisibility(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-updates.")
        root = Path(cls.tmp.name)
        source = PAGE.read_text()
        source = source.replace('#include "settings.h"\n', "", 1)
        harness = root / "updates.c"
        harness.write_text(STUBS + source + MAIN)
        cls.binary = root / "updates"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Updates settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_hidden_updates_page_does_not_reload_or_rebuild_rows(self):
        result = subprocess.run([str(self.binary)], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
