"""Settings Apps page: hidden pages must not reload or rebuild installed-app rows."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-apps.c"

STUBS = r"""
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

typedef struct _Widget Widget;
typedef struct { GObjectClass parent_class; } WidgetClass;
struct _Widget {
    GObject parent;
    char *title, *subtitle;
    gboolean visible;
    guint rows, clears, description_updates;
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
typedef Widget AdwPreferencesPage;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesRow;
typedef Widget AdwAlertDialog;
typedef Widget AdwDialog;
typedef Widget GdkPixbuf;
typedef Widget GdkTexture;
typedef Widget GdkPaintable;
typedef Widget AndesiteJob;

G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GdkPixbuf, g_object_unref)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GdkTexture, g_object_unref)

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_IMAGE(w) ((GtkImage *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_ALERT_DIALOG(w) ((AdwAlertDialog *)(w))
#define GDK_PAINTABLE(w) ((GdkPaintable *)(w))
#define ADW_RESPONSE_DESTRUCTIVE 0
#define ICON_SIZE 64
#define ICON_MAX_PIXELS (40 * 1024 * 1024)
#define ICON_MAX_BYTES (32 * 1024 * 1024)

static void cancel_unref(gpointer data)
{
    GCancellable *cancel = data;
    g_cancellable_cancel(cancel);
    g_object_unref(cancel);
}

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
    g_free(g->title);
    g->title = g_strdup(title ? title : "");
    if (n_groups < G_N_ELEMENTS(groups))
        groups[n_groups++] = g;
    return (AdwPreferencesGroup *)g;
}
static void G_GNUC_UNUSED adw_preferences_group_set_description(AdwPreferencesGroup *group, const char *description)
{
    g_free(group->subtitle);
    group->subtitle = g_strdup(description);
    group->description_updates++;
}
static guint announcements;
static Widget *last_announced_widget;
static char *last_announcement;
static void G_GNUC_UNUSED andesite_say(gpointer widget, const char *text)
{
    announcements++;
    last_announced_widget = widget;
    g_free(last_announcement);
    last_announcement = g_strdup(text);
}
static void add_defaults(AdwPreferencesPage *page) { (void)page; }
static GtkWidget *flat_button(const char *what, const char *tooltip, gboolean is_icon)
{
    (void)what;
    (void)tooltip;
    (void)is_icon;
    return (GtkWidget *)widget_new();
}
static GtkWidget *adw_action_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *gtk_image_new_from_icon_name(const char *name)
{
    (void)name;
    return (GtkWidget *)widget_new();
}
static void gtk_image_set_pixel_size(GtkImage *image, int size)
{
    (void)image;
    (void)size;
}
static void gtk_image_set_from_paintable(GtkImage *image, GdkPaintable *paintable)
{
    (void)image;
    (void)paintable;
}
static void gtk_widget_set_visible(GtkWidget *w, gboolean v) { ((Widget *)w)->visible = v; }
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean markup)
{
    (void)row;
    (void)markup;
}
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
static void adw_preferences_group_set_header_suffix(AdwPreferencesGroup *g, GtkWidget *w)
{
    (void)g;
    (void)w;
}
static void group_track(AdwPreferencesGroup *g, GtkWidget *row)
{
    (void)row;
    if (g)
        ((Widget *)g)->rows++;
}
static void group_clear(AdwPreferencesGroup *g)
{
    if (!g)
        return;
    ((Widget *)g)->clears++;
    ((Widget *)g)->rows = 0;
}
static char *format_size(guint64 bytes) { return g_strdup_printf("%" G_GUINT64_FORMAT " B", bytes); }

static AdwAlertDialog *adw_alert_dialog_new(const char *heading, const char *body)
{
    (void)heading;
    (void)body;
    return (AdwAlertDialog *)widget_new();
}
static void adw_alert_dialog_add_responses(AdwAlertDialog *dialog, const char *first, ...)
{
    (void)dialog;
    (void)first;
}
static void adw_alert_dialog_set_response_appearance(AdwAlertDialog *dialog, const char *response, int appearance)
{
    (void)dialog;
    (void)response;
    (void)appearance;
}
static void adw_dialog_present(AdwDialog *dialog, GtkWidget *parent)
{
    (void)dialog;
    (void)parent;
}
static AndesiteJob *andesite_job_new(const char *path)
{
    (void)path;
    return (AndesiteJob *)widget_new();
}
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    (void)format;
}
static void andesite_launch(const char *id, const char *uri)
{
    (void)id;
    (void)uri;
}

static gboolean gdk_pixbuf_get_file_info(const char *filename, int *width, int *height)
{
    (void)filename;
    (void)width;
    (void)height;
    return FALSE;
}
static GdkPixbuf *gdk_pixbuf_new_from_file_at_scale(const char *filename, int width, int height,
                                                    gboolean preserve_aspect_ratio, GError **error)
{
    (void)filename;
    (void)width;
    (void)height;
    (void)preserve_aspect_ratio;
    (void)error;
    return NULL;
}
static gboolean gdk_pixbuf_save_to_bufferv(GdkPixbuf *pixbuf, gchar **buffer, gsize *size,
                                          const char *type, char **option_keys, char **option_values,
                                          GError **error)
{
    (void)pixbuf;
    (void)buffer;
    (void)size;
    (void)type;
    (void)option_keys;
    (void)option_values;
    (void)error;
    return FALSE;
}
static GdkTexture *gdk_texture_new_from_bytes(GBytes *bytes, GError **error)
{
    (void)bytes;
    (void)error;
    return NULL;
}

static const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *s = NULL;
    return dict && g_variant_lookup(dict, key, "&s", &s) ? s : "";
}
static gboolean andesite_dict_bool(GVariant *dict, const char *key)
{
    gboolean b = FALSE;
    return dict && g_variant_lookup(dict, key, "b", &b) ? b : FALSE;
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
static GVariant *make_apps_list(guint n)
{
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
    for (guint i = 0; i < n; i++) {
        g_autofree char *id = g_strdup_printf("app%u.desktop", i);
        g_autofree char *name = g_strdup_printf("App %u", i);
        g_autofree char *package = g_strdup_printf("extra-%u", i);
        GVariantBuilder d;
        g_variant_builder_init(&d, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&d, "{sv}", "installed", g_variant_new_boolean(TRUE));
        g_variant_builder_add(&d, "{sv}", "id", g_variant_new_string(id));
        g_variant_builder_add(&d, "{sv}", "name", g_variant_new_string(name));
        g_variant_builder_add(&d, "{sv}", "icon", g_variant_new_string("application-x-executable"));
        g_variant_builder_add(&d, "{sv}", "package", g_variant_new_string(package));
        g_variant_builder_add(&d, "{sv}", "version", g_variant_new_string("1.0"));
        g_variant_builder_add(&d, "{sv}", "size", g_variant_new_uint64(1024));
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
    GtkWidget *page = page_apps_new();
    Widget *group = find_group("Installed apps");
    CHECK(packages_signal != NULL, "Packages.Changed was not connected");
    CHECK(group != NULL, "Installed apps group was not created");
    CHECK(calls == NULL || calls->len == 0, "ListApps was called before the page was mapped");
    CHECK(group->rows == 0 && group->clears == 0, "Installed apps rows were built before map");

    emit_page(page, "map");
    CHECK(calls && calls->len == 1, "initial map should request ListApps once");
    CHECK(g_strcmp0(((FakeCall *)calls->pdata[0])->method, "ListApps") == 0, "initial request is not ListApps");
    deliver(0, make_apps_list(2));
    pump();
    CHECK(group->rows == 2 && group->clears == 1, "initial ListApps rows were not built once");

    emit_packages();
    CHECK(calls->len == 2, "visible Packages.Changed did not refresh ListApps");
    deliver(1, make_apps_list(1));
    pump();
    CHECK(group->rows == 1 && group->clears == 2, "visible refresh did not rebuild rows");

    emit_page(page, "unmap");
    emit_packages();
    emit_packages();
    emit_packages();
    pump();
    CHECK(calls->len == 2, "hidden Packages.Changed issued ListApps");
    CHECK(group->rows == 1 && group->clears == 2, "hidden signals rebuilt Installed apps rows");

    emit_page(page, "map");
    CHECK(calls->len == 3, "remapping after hidden signals must request ListApps once");
    deliver(2, make_apps_list(3));
    pump();
    CHECK(group->rows == 3 && group->clears == 3, "remap refresh did not install the latest rows");

    emit_page(page, "unmap");
    emit_packages();
    emit_page(page, "map");
    CHECK(calls->len == 4, "remap after a hidden signal did not start ListApps");
    GCancellable *cancel = g_task_get_cancellable(((FakeCall *)calls->pdata[3])->task);
    CHECK(cancel != NULL && !g_cancellable_is_cancelled(cancel), "in-flight ListApps has no live cancellable");
    emit_page(page, "unmap");
    CHECK(g_cancellable_is_cancelled(cancel), "unmap did not cancel in-flight ListApps");
    deliver_cancelled(3);
    pump();
    CHECK(group->rows == 3 && group->clears == 3, "cancelled hidden response rebuilt rows");
    emit_page(page, "map");
    CHECK(calls->len == 5, "remap after a cancelled load must retry ListApps");
    deliver(4, make_apps_list(2));
    pump();
    CHECK(group->rows == 2 && group->clears == 4, "retry after cancel did not install the latest rows");

    emit_packages();
    CHECK(calls->len == 6, "visible signal did not start a fresh ListApps");
    emit_packages();
    CHECK(calls->len == 7, "second visible signal did not supersede the first");
    deliver(5, make_apps_list(9));
    pump();
    CHECK(group->rows == 2 && group->clears == 4, "obsolete ListApps reply rebuilt rows");
    deliver(6, make_apps_list(1));
    pump();
    CHECK(group->rows == 1 && group->clears == 5, "latest ListApps reply was not installed");

    /* Keep existing icon jobs as well as rows through an ordinary failure. */
    g_autoptr(GCancellable) icon_marker = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(group), "icons-cancel", g_object_ref(icon_marker), cancel_unref);
    emit_packages();
    CHECK(calls->len == 8, "visible signal did not request ListApps before error test");
    deliver_error(7, "cannot list apps");
    pump();
    CHECK(calls->len == 8, "failed ListApps started another request");
    CHECK(group->rows == 1 && group->clears == 5, "failed ListApps rebuilt known rows");
    CHECK(!g_cancellable_is_cancelled(icon_marker), "failed ListApps cancelled preserved icons");
    const char *message = "Could not load the latest installed apps. Reopen this page to try again.";
    CHECK(g_strcmp0(group->subtitle, message) == 0 && group->description_updates == 1,
          "missing persistent refresh error");
    CHECK(announcements == 1 && last_announced_widget == group && !g_strcmp0(last_announcement, message),
          "missing accessibility announcement");

    emit_packages();
    CHECK(calls->len == 9, "Packages.Changed after failure did not request a fresh list");
    deliver_error(8, "still cannot list apps");
    pump();
    CHECK(calls->len == 9 && group->rows == 1 && group->clears == 5, "repeat failure rebuilt or retried");
    CHECK(announcements == 1 && group->description_updates == 1, "repeat failure flooded error updates");
    for (guint i = 0; i < 100; i++)
        pump();
    CHECK(calls->len == 9, "failed visible load polled without input");

    emit_page(page, "unmap");
    emit_page(page, "map");
    CHECK(calls->len == 10, "remap after ordinary failure must request ListApps once");
    emit_page(page, "map");
    CHECK(calls->len == 10, "duplicate map started another request");
    CHECK(group->rows == 1 && group->clears == 5 && !g_strcmp0(group->subtitle, message),
          "retry cleared prior list or error before a result");
    deliver(9, make_apps_list(2));
    pump();
    CHECK(group->rows == 2 && group->clears == 6, "remap retry did not install fresh rows");
    CHECK(g_cancellable_is_cancelled(icon_marker), "new list did not retire previous icons");
    CHECK(group->subtitle == NULL && group->description_updates == 2 && announcements == 1,
          "successful retry did not clear refresh error");
    emit_page(page, "unmap");
    emit_page(page, "map");
    CHECK(calls->len == 10, "clean remap should not reload");

    emit_packages();
    deliver_error(10, "second independent failure");
    pump();
    CHECK(calls->len == 11 && group->rows == 2 && group->clears == 6 &&
          announcements == 2 && group->description_updates == 3, "new failure after recovery not reported once");
    emit_packages();
    CHECK(calls->len == 12, "Packages.Changed did not retry again");
    deliver(11, make_apps_list(0));
    pump();
    CHECK(group->rows == 0 && group->clears == 7 && group->subtitle == NULL &&
          group->description_updates == 4, "successful empty list confused with failure");

    emit_packages(); emit_packages();
    CHECK(calls->len == 14, "two visible refreshes should supersede");
    deliver(13, make_apps_list(3)); pump();
    CHECK(group->rows == 3 && group->clears == 8, "latest reply did not win");
    deliver_error(12, "obsolete error"); pump();
    CHECK(group->rows == 3 && group->clears == 8 && group->subtitle == NULL &&
          announcements == 2 && group->description_updates == 4, "late error corrupted latest rows");

    emit_packages();
    CHECK(calls->len == 15, "missing request before hidden test");
    emit_page(page, "unmap");
    deliver_error(14, "hidden error"); pump();
    CHECK(group->rows == 3 && group->clears == 8 && group->subtitle == NULL &&
          announcements == 2 && group->description_updates == 4, "hidden late error updated rows or status");
    emit_page(page, "map");
    CHECK(calls->len == 16, "remap must retry hidden cancelled error");
    deliver(15, make_apps_list(2)); pump();
    CHECK(group->rows == 2 && group->clears == 9, "hidden recovery did not install rows");

    emit_packages();
    CHECK(calls->len == 17, "missing request before close");
    GWeakRef weak;
    g_weak_ref_init(&weak, page);
    g_object_unref(page);
    g_autoptr(GObject) gone = g_weak_ref_get(&weak);
    g_weak_ref_clear(&weak);
    CHECK(!gone, "pending callback kept the closed page alive");
    deliver_error(16, "closed error"); pump();
    CHECK(group->rows == 2 && group->clears == 9 && group->subtitle == NULL &&
          announcements == 2 && group->description_updates == 4, "closed callback touched retained fixture group");

    /* Initial failure is different from a valid, empty installed-app list. */
    page = page_apps_new();
    group = groups[n_groups - 1];
    emit_page(page, "map");
    CHECK(calls->len == 18, "missing initial request on a new page");
    deliver_error(17, "initial failure"); pump();
    CHECK(calls->len == 18 && group->rows == 0 && group->clears == 0 &&
          !g_strcmp0(group->subtitle, message) && announcements == 3, "initial failure invisibly showed empty");
    emit_page(page, "unmap"); emit_page(page, "map");
    CHECK(calls->len == 19, "new-page remap should retry once");
    deliver(18, make_apps_list(0)); pump();
    CHECK(group->rows == 0 && group->clears == 1 && group->subtitle == NULL,
          "new-page empty success did not clear failure");
    g_object_unref(page);
    return 0;
}
"""


class SettingsAppsVisibility(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-apps.")
        root = Path(cls.tmp.name)
        source = PAGE.read_text()
        start = source.index("/* --- Installed apps")
        harness = root / "apps.c"
        harness.write_text(STUBS + source[start:] + MAIN)
        cls.binary = root / "apps"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Apps settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_hidden_apps_page_does_not_reload_or_rebuild_rows(self):
        result = subprocess.run([str(self.binary)], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
