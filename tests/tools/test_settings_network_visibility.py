"""Settings Network page: hidden pages must not reload or rebuild rows."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-network.c"

STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _Widget Widget;
struct _Widget {
    GObject parent;
    char *title, *subtitle, *text;
    gboolean visible;
    guint rows, clears;
};
typedef struct { GObjectClass parent_class; } WidgetClass;
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)

static void widget_finalize(GObject *o)
{
    Widget *w = (Widget *)o;
    g_free(w->title);
    g_free(w->subtitle);
    g_free(w->text);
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
typedef Widget GtkEditable;
typedef Widget GtkListBoxRow;
typedef Widget GtkButton;
typedef Widget GtkStringList;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesRow;
typedef Widget AdwPreferencesPage;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwComboRow;
typedef Widget AdwExpanderRow;
typedef Widget AdwDialog;
typedef Widget AdwEntryRow;
typedef Widget AdwPasswordEntryRow;

G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkStringList, g_object_unref)

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_IMAGE(w) ((GtkImage *)(w))
#define GTK_EDITABLE(w) ((GtkEditable *)(w))
#define GTK_LIST_BOX_ROW(w) ((GtkListBoxRow *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_EXPANDER_ROW(w) ((AdwExpanderRow *)(w))
#define ADW_COMBO_ROW(w) ((AdwComboRow *)(w))
#define ADW_DIALOG(w) ((AdwDialog *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_PREFERENCES_PAGE(w) ((AdwPreferencesPage *)(w))
#define ADW_TYPE_PREFERENCES_PAGE (widget_get_type())
#define G_LIST_MODEL(w) ((gpointer)(w))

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
static gulong test_connect_swapped(gpointer instance, const char *signal, GCallback callback, gpointer data)
{
    return test_connect(instance, signal, callback, data);
}
#undef g_signal_connect_swapped
#define g_signal_connect_swapped(instance, signal, callback, data) \
    test_connect_swapped((instance), (signal), (GCallback)(callback), (data))

static GtkWidget *adw_action_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *adw_expander_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *adw_combo_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *adw_entry_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *adw_password_entry_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *adw_dialog_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *gtk_image_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *gtk_image_new_from_icon_name(const char *name) { (void)name; return (GtkWidget *)widget_new(); }
static GtkStringList *gtk_string_list_new(const char *const *labels) { (void)labels; return (GtkStringList *)widget_new(); }
static void gtk_image_set_pixel_size(GtkImage *image, int size) { (void)image; (void)size; }
static void gtk_image_set_from_icon_name(GtkImage *image, const char *name) { (void)image; (void)name; }
static void gtk_list_box_row_set_activatable(GtkListBoxRow *row, gboolean on) { (void)row; (void)on; }
static void gtk_widget_set_visible(GtkWidget *w, gboolean v) { ((Widget *)w)->visible = v; }
static void gtk_widget_set_valign(GtkWidget *w, int a) { (void)w; (void)a; }
static void gtk_widget_add_css_class(GtkWidget *w, const char *c) { (void)w; (void)c; }
static GtkWidget *gtk_widget_get_ancestor(GtkWidget *w, GType t) { (void)w; (void)t; return NULL; }
static void gtk_widget_grab_focus(GtkWidget *w) { (void)w; }
static gboolean gtk_widget_activate(GtkWidget *w) { (void)w; return TRUE; }
static const char *gtk_editable_get_text(GtkEditable *e) { return ((Widget *)e)->text ? ((Widget *)e)->text : ""; }
static void gtk_editable_set_text(GtkEditable *e, const char *text) { g_free(((Widget *)e)->text); ((Widget *)e)->text = g_strdup(text); }
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *r, gboolean m) { (void)r; (void)m; }
static void adw_preferences_row_set_title(AdwPreferencesRow *r, const char *t)
{
    g_free(((Widget *)r)->title);
    ((Widget *)r)->title = g_strdup(t);
}
static void adw_action_row_set_subtitle(AdwActionRow *r, const char *t)
{
    g_free(((Widget *)r)->subtitle);
    ((Widget *)r)->subtitle = g_strdup(t);
}
static void adw_action_row_set_subtitle_selectable(AdwActionRow *r, gboolean s) { (void)r; (void)s; }
static void adw_action_row_add_prefix(AdwActionRow *r, GtkWidget *w) { (void)r; (void)w; }
static void adw_action_row_add_suffix(AdwActionRow *r, GtkWidget *w) { (void)r; (void)w; }
static void adw_expander_row_set_subtitle(AdwExpanderRow *r, const char *t) { (void)r; (void)t; }
static void adw_expander_row_add_prefix(AdwExpanderRow *r, GtkWidget *w) { (void)r; (void)w; }
static void adw_expander_row_add_suffix(AdwExpanderRow *r, GtkWidget *w) { (void)r; (void)w; }
static void adw_expander_row_add_row(AdwExpanderRow *r, GtkWidget *w) { (void)r; (void)w; }
static void adw_combo_row_set_model(AdwComboRow *r, gpointer model) { (void)r; (void)model; }
static void adw_combo_row_set_selected(AdwComboRow *r, guint i) { (void)r; (void)i; }
static guint adw_combo_row_get_selected(AdwComboRow *r) { (void)r; return 0; }
static void adw_dialog_close(AdwDialog *d) { (void)d; }
static void adw_dialog_present(AdwDialog *d, GtkWidget *p) { (void)d; (void)p; }
static void adw_preferences_page_add(AdwPreferencesPage *p, AdwPreferencesGroup *g) { (void)p; (void)g; }
static void adw_preferences_group_add(AdwPreferencesGroup *g, GtkWidget *r) { (void)r; if (g) ((Widget *)g)->rows++; }
static void adw_preferences_group_set_title(AdwPreferencesGroup *g, const char *t)
{
    if (g) {
        g_free(((Widget *)g)->title);
        ((Widget *)g)->title = g_strdup(t);
    }
}
static void adw_preferences_group_set_description(AdwPreferencesGroup *g, const char *d) { (void)g; (void)d; }
static void adw_preferences_group_set_header_suffix(AdwPreferencesGroup *g, GtkWidget *w) { (void)g; (void)w; }

static AdwPreferencesPage *page_new(void) { return (AdwPreferencesPage *)widget_new(); }
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page; (void)description;
    Widget *g = widget_new();
    g_free(g->title);
    g->title = g_strdup(title ? title : "");
    if (n_groups < G_N_ELEMENTS(groups))
        groups[n_groups++] = g;
    return (AdwPreferencesGroup *)g;
}
static void group_track(AdwPreferencesGroup *g, GtkWidget *row) { (void)row; if (g) ((Widget *)g)->rows++; }
static void group_clear(AdwPreferencesGroup *g)
{
    if (!g) return;
    ((Widget *)g)->clears++;
    ((Widget *)g)->rows = 0;
}
static GtkWidget *flat_button(const char *what, const char *tip, gboolean icon)
{
    (void)what; (void)tip; (void)icon;
    return (GtkWidget *)widget_new();
}
static GtkWidget *row_system_switch(AdwPreferencesGroup *g, const char *t, const char *s,
                                    const char *iface, const char *prop, const char *method, const char *reason)
{
    (void)t; (void)s; (void)iface; (void)prop; (void)method; (void)reason;
    GtkWidget *row = (GtkWidget *)widget_new();
    adw_preferences_group_add(g, row);
    return row;
}
static AdwDialog *form_dialog(const char *title, const char *confirm, GtkWidget *page, GCallback apply, gpointer data)
{
    (void)title; (void)confirm; (void)page; (void)apply; (void)data;
    return (AdwDialog *)widget_new();
}

static void andesite_watch(const char *iface, gpointer lifetime, void (*fn)(gpointer), gpointer data)
{
    (void)iface; (void)lifetime;
    fn(data);
}
static void (*wifi_signal)(GVariant *, gpointer);
static void (*device_signal)(GVariant *, gpointer);
static gpointer wifi_signal_data, device_signal_data;
static void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime,
                               void (*fn)(GVariant *, gpointer), gpointer data)
{
    (void)iface; (void)lifetime;
    if (g_str_equal(signal, "WifiChanged")) {
        wifi_signal = fn;
        wifi_signal_data = data;
    } else if (g_str_equal(signal, "DevicesChanged")) {
        device_signal = fn;
        device_signal_data = data;
    }
}

typedef struct { char *method; GTask *task; } FakeCall;
static GPtrArray *calls;
static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    (void)iface; (void)reason;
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
static const char *andesite_wifi_icon(guint strength, gboolean secured) { (void)strength; (void)secured; return "network-wireless-symbolic"; }
static gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback) { (void)iface; (void)prop; return fallback; }
static gint64 andesite_get_int(const char *iface, const char *prop, gint64 fallback) { (void)iface; (void)prop; return fallback; }
static char *andesite_get_string(const char *iface, const char *prop, const char *fallback) { (void)iface; (void)prop; return g_strdup(fallback); }
static void andesite_toast(GtkWidget *w, const char *format, ...) { (void)w; (void)format; }
static void andesite_label(gpointer w, const char *text) { (void)w; (void)text; }
static void andesite_describe(gpointer w, const char *text) { (void)w; (void)text; }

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
static char **andesite_dict_strv(GVariant *dict, const char *key)
{
    GVariant *v = dict ? g_variant_lookup_value(dict, key, G_VARIANT_TYPE_STRING_ARRAY) : NULL;
    if (!v)
        return g_new0(char *, 1);
    gsize n = 0;
    const char **items = g_variant_get_strv(v, &n);
    char **out = g_new0(char *, n + 1);
    for (gsize i = 0; i < n; i++)
        out[i] = g_strdup(items[i]);
    g_free(items);
    g_variant_unref(v);
    return out;
}
"""

MAIN = r"""
static GVariant *make_wifi_list(guint n)
{
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
    for (guint i = 0; i < n; i++) {
        g_autofree char *ssid = g_strdup_printf("Network %u", i + 1);
        GVariantBuilder d;
        g_variant_builder_init(&d, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&d, "{sv}", "ssid", g_variant_new_string(ssid));
        g_variant_builder_add(&d, "{sv}", "security", g_variant_new_string("wpa"));
        g_variant_builder_add(&d, "{sv}", "known", g_variant_new_boolean(FALSE));
        g_variant_builder_add(&d, "{sv}", "connected", g_variant_new_boolean(FALSE));
        g_variant_builder_add(&d, "{sv}", "strength", g_variant_new_uint64(50));
        g_variant_builder_add_value(&b, g_variant_builder_end(&d));
    }
    return g_variant_builder_end(&b);
}

static GVariant *make_devices_list(guint n)
{
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
    for (guint i = 0; i < n; i++) {
        g_autofree char *name = g_strdup_printf("eth%u", i);
        GVariantBuilder d;
        g_variant_builder_init(&d, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&d, "{sv}", "name", g_variant_new_string(name));
        g_variant_builder_add(&d, "{sv}", "type", g_variant_new_string("ethernet"));
        g_variant_builder_add(&d, "{sv}", "state", g_variant_new_string("online"));
        g_variant_builder_add(&d, "{sv}", "addresses", g_variant_new_strv((const char *[]){"192.168.1.2/24", NULL}, -1));
        g_variant_builder_add(&d, "{sv}", "dns", g_variant_new_strv((const char *[]){"192.168.1.1", NULL}, -1));
        g_variant_builder_add(&d, "{sv}", "gateway", g_variant_new_string("192.168.1.1"));
        g_variant_builder_add(&d, "{sv}", "speed", g_variant_new_uint64(1000));
        g_variant_builder_add(&d, "{sv}", "mac", g_variant_new_string("00:11:22:33:44:55"));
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

static void pump(void)
{
    for (guint i = 0; i < 1000 && g_main_context_iteration(NULL, FALSE); i++)
        ;
}

static void emit_page(GtkWidget *page, const char *signal)
{
    g_autofree char *cb_key = g_strdup_printf("%s-cb", signal), *data_key = g_strdup_printf("%s-data", signal);
    GCallback cb = pointer_callback(g_object_get_data(G_OBJECT(page), cb_key));
    gpointer data = g_object_get_data(G_OBJECT(page), data_key);
    g_assert_nonnull(cb);
    ((void (*)(GtkWidget *, gpointer))(void *)cb)(page, data);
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
    GtkWidget *page = page_network_new();
    CHECK(calls == NULL || calls->len == 0, "Network page called ListWifi/ListDevices before it was mapped");

    emit_page(page, "map");
    CHECK(calls && calls->len == 2, "initial map should request Wi-Fi and devices once");
    CHECK(g_strcmp0(((FakeCall *)calls->pdata[0])->method, "ListWifi") == 0, "first request is not ListWifi");
    CHECK(g_strcmp0(((FakeCall *)calls->pdata[1])->method, "ListDevices") == 0, "second request is not ListDevices");
    deliver(0, make_wifi_list(2));
    deliver(1, make_devices_list(1));
    pump();
    Widget *wifi = find_group("Networks in range"), *devices = find_group("Adapters");
    CHECK(wifi && devices, "network groups were not created");
    CHECK(wifi->rows == 2 && wifi->clears == 1, "initial Wi-Fi rows were not built once");
    CHECK(devices->rows == 1 && devices->clears == 1, "initial device rows were not built once");

    emit_page(page, "unmap");
    if (wifi_signal) wifi_signal(NULL, wifi_signal_data);
    if (wifi_signal) wifi_signal(NULL, wifi_signal_data);
    if (wifi_signal) wifi_signal(NULL, wifi_signal_data);
    if (device_signal) device_signal(NULL, device_signal_data);
    if (device_signal) device_signal(NULL, device_signal_data);
    pump();
    CHECK(calls->len == 2, "hidden WifiChanged/DevicesChanged issued List calls");
    CHECK(wifi->clears == 1 && wifi->rows == 2, "hidden signals rebuilt Wi-Fi rows");
    CHECK(devices->clears == 1 && devices->rows == 1, "hidden signals rebuilt device rows");

    emit_page(page, "map");
    CHECK(calls->len == 4, "remapping after hidden signals must make one fresh request per list");
    CHECK(g_strcmp0(((FakeCall *)calls->pdata[2])->method, "ListWifi") == 0, "remap Wi-Fi request missing");
    CHECK(g_strcmp0(((FakeCall *)calls->pdata[3])->method, "ListDevices") == 0, "remap device request missing");

    GCancellable *wifi_cancel = g_task_get_cancellable(((FakeCall *)calls->pdata[2])->task);
    GCancellable *device_cancel = g_task_get_cancellable(((FakeCall *)calls->pdata[3])->task);
    emit_page(page, "unmap");
    CHECK(g_cancellable_is_cancelled(wifi_cancel), "unmap did not cancel in-flight ListWifi");
    CHECK(g_cancellable_is_cancelled(device_cancel), "unmap did not cancel in-flight ListDevices");
    CHECK(wifi->clears == 1 && devices->clears == 1, "unmap rebuilt hidden rows");

    emit_page(page, "map");
    CHECK(calls->len == 6, "remapping after a cancelled load must retry once per list");
    deliver(4, make_wifi_list(1));
    deliver(5, make_devices_list(2));
    pump();
    CHECK(wifi->clears == 2 && wifi->rows == 1, "latest Wi-Fi list was not installed");
    CHECK(devices->clears == 2 && devices->rows == 2, "latest device list was not installed");
    return 0;
}
"""


class SettingsNetworkVisibility(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-network.")
        root = Path(cls.tmp.name)
        source = PAGE.read_text().replace('#include "settings.h"\n', "", 1)
        harness = root / "network.c"
        harness.write_text(STUBS + source + MAIN)
        cls.binary = root / "network"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Network settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_hidden_network_page_does_not_reload_or_rebuild_rows(self):
        result = subprocess.run([str(self.binary)], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
