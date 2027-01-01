"""Exercise Settings' Services page loading only while mapped."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-services.c"

# Minimal Headless Adwaita recorders around the real page-services.c, with a
# fake Services interface and map/unmap events so only GIO is needed.
STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _Row Row;
typedef struct { GObjectClass parent_class; } RowClass;
typedef Row GtkWidget;
typedef Row GtkButton;
typedef Row AdwPreferencesPage;
typedef Row AdwPreferencesGroup;
typedef Row AdwPreferencesRow;
typedef Row AdwActionRow;
typedef Row AdwExpanderRow;
typedef Row AdwSwitchRow;
typedef Row AdwDialog;
typedef Row AdwToolbarView;
typedef Row AdwHeaderBar;
typedef Row GtkScrolledWindow;
typedef Row GtkTextView;
typedef Row GtkTextBuffer;
typedef Row GtkImage;
typedef Row GtkRoot;

struct _Row {
    GObject parent;
    char *title;
    char *subtitle;
    gboolean sensitive;
    gboolean active;
    GCallback map_cb;
    GCallback unmap_cb;
    gpointer map_data;
    gpointer unmap_data;
    GPtrArray *rows;
};
G_DEFINE_TYPE(Row, row, G_TYPE_OBJECT)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

static void row_finalize(GObject *object)
{
    Row *row = (Row *)object;
    g_free(row->title);
    g_free(row->subtitle);
    if (row->rows)
        g_ptr_array_unref(row->rows);
    G_OBJECT_CLASS(row_parent_class)->finalize(object);
}
static void row_class_init(RowClass *klass) { G_OBJECT_CLASS(klass)->finalize = row_finalize; }
static void row_init(Row *row) { row->sensitive = TRUE; }

static Row *row_new(void) { return g_object_new(row_get_type(), NULL); }

static AdwPreferencesPage *last_page;
static AdwPreferencesGroup *last_group;

static AdwPreferencesPage *page_new(void)
{
    last_page = (AdwPreferencesPage *)row_new();
    return last_page;
}
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page; (void)title; (void)description;
    last_group = (AdwPreferencesGroup *)row_new();
    return last_group;
}
static GtkWidget *flat_button(const char *what, const char *tooltip, gboolean is_icon)
{
    (void)what; (void)tooltip; (void)is_icon;
    return (GtkWidget *)row_new();
}
static void group_track(AdwPreferencesGroup *group, GtkWidget *row)
{
    if (!group->rows)
        group->rows = g_ptr_array_new_with_free_func(g_object_unref);
    g_ptr_array_add(group->rows, g_object_ref(row));
}
static void group_clear(AdwPreferencesGroup *group)
{
    if (group->rows)
        g_ptr_array_set_size(group->rows, 0);
}

static GtkWidget *adw_expander_row_new(void) { return (GtkWidget *)row_new(); }
static GtkWidget *adw_action_row_new(void) { return (GtkWidget *)row_new(); }
static GtkWidget *adw_switch_row_new(void) { return (GtkWidget *)row_new(); }
static GtkWidget *gtk_image_new_from_icon_name(const char *name) { (void)name; return (GtkWidget *)row_new(); }
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean use_markup)
{
    (void)row; (void)use_markup;
}
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title)
{
    g_free(row->title);
    row->title = g_strdup(title);
}
static void adw_expander_row_set_subtitle(AdwExpanderRow *row, const char *subtitle)
{
    g_free(row->subtitle);
    row->subtitle = g_strdup(subtitle);
}
static void adw_expander_row_add_prefix(AdwExpanderRow *row, GtkWidget *prefix)
{
    (void)row; (void)prefix;
}
static void adw_expander_row_add_row(AdwExpanderRow *row, GtkWidget *child)
{
    (void)row; (void)child;
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *suffix)
{
    (void)row; (void)suffix;
}
static gboolean adw_switch_row_get_active(AdwSwitchRow *row) { return row->active; }
static void adw_switch_row_set_active(AdwSwitchRow *row, gboolean active) { row->active = active; }
static void gtk_widget_set_sensitive(GtkWidget *widget, gboolean sensitive) { widget->sensitive = sensitive; }
static void gtk_widget_add_css_class(GtkWidget *widget, const char *name) { (void)widget; (void)name; }
static GtkRoot *gtk_widget_get_root(GtkWidget *widget) { return (GtkRoot *)widget; }

static AdwDialog *adw_dialog_new(void) { return (AdwDialog *)row_new(); }
static AdwToolbarView *adw_toolbar_view_new(void) { return (AdwToolbarView *)row_new(); }
static AdwHeaderBar *adw_header_bar_new(void) { return (AdwHeaderBar *)row_new(); }
static GtkScrolledWindow *gtk_scrolled_window_new(void) { return (GtkScrolledWindow *)row_new(); }
static GtkTextView *gtk_text_view_new(void) { return (GtkTextView *)row_new(); }
static GtkTextBuffer *gtk_text_view_get_buffer(GtkTextView *view) { return (GtkTextBuffer *)view; }
static void gtk_text_buffer_set_text(GtkTextBuffer *buffer, const char *text, int length)
{
    (void)buffer; (void)text; (void)length;
}
static void gtk_text_view_set_editable(GtkTextView *view, gboolean editable) { (void)view; (void)editable; }
static void gtk_text_view_set_monospace(GtkTextView *view, gboolean monospace) { (void)view; (void)monospace; }
static void gtk_text_view_set_left_margin(GtkTextView *view, int margin) { (void)view; (void)margin; }
static void gtk_text_view_set_top_margin(GtkTextView *view, int margin) { (void)view; (void)margin; }
static void gtk_scrolled_window_set_child(GtkScrolledWindow *window, GtkWidget *child)
{
    (void)window; (void)child;
}
static void adw_toolbar_view_add_top_bar(AdwToolbarView *view, GtkWidget *bar)
{
    (void)view; (void)bar;
}
static void adw_toolbar_view_set_content(AdwToolbarView *view, GtkWidget *content)
{
    (void)view; (void)content;
}
static void adw_dialog_set_title(AdwDialog *dialog, const char *title) { (void)dialog; (void)title; }
static void adw_dialog_set_content_width(AdwDialog *dialog, int width) { (void)dialog; (void)width; }
static void adw_dialog_set_content_height(AdwDialog *dialog, int height) { (void)dialog; (void)height; }
static void adw_dialog_set_child(AdwDialog *dialog, GtkWidget *child) { (void)dialog; (void)child; }
static void adw_dialog_present(AdwDialog *dialog, GtkWidget *parent) { (void)dialog; (void)parent; }

static void andesite_label(gpointer widget, const char *text) { (void)widget; (void)text; }
static void andesite_describe(gpointer widget, const char *text) { (void)widget; (void)text; }
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
}
static const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *value = NULL;
    if (g_variant_lookup(dict, key, "&s", &value))
        return value;
    return "";
}
static gboolean andesite_dict_bool(GVariant *dict, const char *key)
{
    gboolean value = FALSE;
    g_variant_lookup(dict, key, "b", &value);
    return value;
}

typedef void (*AndesiteSignalFunc)(GVariant *params, gpointer user_data);
static AndesiteSignalFunc changed_fn;
static gpointer changed_data;
static void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime,
                               AndesiteSignalFunc fn, gpointer user_data)
{
    (void)lifetime;
    if (g_str_equal(iface, "Services") && g_str_equal(signal, "ServicesChanged")) {
        changed_fn = fn;
        changed_data = user_data;
    }
}

typedef struct {
    char *iface;
    char *method;
    GCancellable *cancellable;
    GAsyncReadyCallback callback;
    gpointer user_data;
    GVariant *reply;
    GError *error;
    gboolean delivered;
} FakeCall;

static GPtrArray *calls;
static guint list_calls;

static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    (void)reason;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    FakeCall *call = g_new0(FakeCall, 1);
    call->iface = g_strdup(iface);
    call->method = g_strdup(method);
    call->cancellable = cancellable ? g_object_ref(cancellable) : NULL;
    call->callback = callback;
    call->user_data = user_data;
    if (!calls)
        calls = g_ptr_array_new();
    g_ptr_array_add(calls, call);
    if (g_str_equal(iface, "Services") && g_str_equal(method, "ListServices"))
        list_calls++;
}

static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    FakeCall *call = (FakeCall *)result;
    if (call->error) {
        if (error)
            *error = g_steal_pointer(&call->error);
        return NULL;
    }
    return call->reply ? g_variant_ref(call->reply) : NULL;
}

static char *andesite_error_text(const GError *error)
{
    if (!error || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return NULL;
    return g_strdup(error->message);
}

static void add_service(GVariantBuilder *list, const char *name, const char *description,
                        const char *state, gboolean enabled, gboolean protected)
{
    GVariantBuilder dict;
    g_variant_builder_init(&dict, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&dict, "{sv}", "name", g_variant_new_string(name));
    g_variant_builder_add(&dict, "{sv}", "description", g_variant_new_string(description));
    g_variant_builder_add(&dict, "{sv}", "state", g_variant_new_string(state));
    g_variant_builder_add(&dict, "{sv}", "enabled", g_variant_new_boolean(enabled));
    g_variant_builder_add(&dict, "{sv}", "protected", g_variant_new_boolean(protected));
    g_variant_builder_add_value(list, g_variant_builder_end(&dict));
}

static GVariant *reply_for(const char *which)
{
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    if (g_str_equal(which, "old")) {
        add_service(&list, "old", "Old service", "running", TRUE, FALSE);
    } else if (g_str_equal(which, "new")) {
        add_service(&list, "alpha", "Alpha service", "running", TRUE, FALSE);
        add_service(&list, "beta", "Beta service", "failed", FALSE, TRUE);
    }
    GVariant *choices = g_variant_ref_sink(g_variant_builder_end(&list));
    GVariant *reply = g_variant_ref_sink(g_variant_new("(@aa{sv})", choices));
    g_variant_unref(choices);
    return reply;
}

static gboolean deliver(guint index, const char *which)
{
    if (!calls || index >= calls->len)
        return FALSE;
    FakeCall *call = calls->pdata[index];
    if (call->delivered)
        return FALSE;
    call->delivered = TRUE;
    if (call->cancellable && g_cancellable_is_cancelled(call->cancellable))
        call->error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
    else
        call->reply = reply_for(which);
    call->callback(NULL, (GAsyncResult *)call, call->user_data);
    return TRUE;
}

G_GNUC_UNUSED static gulong test_connect(gpointer instance, const char *signal, GCallback callback, gpointer data)
{
    Row *row = (Row *)instance;
    if (g_str_equal(signal, "map")) {
        row->map_cb = callback;
        row->map_data = data;
    } else if (g_str_equal(signal, "unmap")) {
        row->unmap_cb = callback;
        row->unmap_data = data;
    }
    return 1;
}
static gulong test_connect_data(gpointer instance, const char *signal, GCallback callback,
                                gpointer data, GClosureNotify destroy, guint flags)
{
    (void)instance; (void)signal; (void)callback; (void)data; (void)destroy; (void)flags;
    return 1;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    test_connect((gpointer)(instance), (signal), (GCallback)(callback), (data))
#undef g_signal_connect_data
#define g_signal_connect_data(instance, signal, callback, data, destroy, flags) \
    test_connect_data((gpointer)(instance), (signal), (GCallback)(callback), (data), (destroy), (flags))

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_TEXT_VIEW(w) ((GtkTextView *)(w))
#define GTK_SCROLLED_WINDOW(w) ((GtkScrolledWindow *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_EXPANDER_ROW(w) ((AdwExpanderRow *)(w))
#define ADW_SWITCH_ROW(w) ((AdwSwitchRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_TOOLBAR_VIEW(w) ((AdwToolbarView *)(w))
"""

MAIN = r"""
static gboolean emit_map(gboolean map)
{
    Row *page = (Row *)last_page;
    if (!page)
        return FALSE;
    GCallback callback = map ? page->map_cb : page->unmap_cb;
    gpointer data = map ? page->map_data : page->unmap_data;
    if (!callback)
        return FALSE;
    ((void (*)(GtkWidget *, gpointer))callback)((GtkWidget *)page, data);
    return TRUE;
}

static gboolean is_call_cancelled(guint index)
{
    if (!calls || index >= calls->len)
        return FALSE;
    FakeCall *call = calls->pdata[index];
    return call->cancellable && g_cancellable_is_cancelled(call->cancellable);
}

static void print_rows(void)
{
    guint n = last_group && last_group->rows ? last_group->rows->len : 0;
    printf("rows=%u\n", n);
    for (guint i = 0; i < n; i++) {
        Row *row = last_group->rows->pdata[i];
        printf("row=%s|%s\n", row->title ? row->title : "", row->subtitle ? row->subtitle : "");
    }
}

int main(void)
{
    page_services_new();
    char line[256];
    while (fgets(line, sizeof line, stdin)) {
        g_strchomp(line);
        if (!*line)
            continue;
        if (g_str_equal(line, "map") || g_str_equal(line, "unmap")) {
            emit_map(g_str_equal(line, "map"));
        } else if (g_str_equal(line, "signal")) {
            if (!changed_fn) {
                fprintf(stderr, "no ServicesChanged handler\n");
                return 3;
            }
            changed_fn(NULL, changed_data);
        } else if (g_str_equal(line, "calls")) {
            printf("calls=%u\n", list_calls);
        } else if (g_str_equal(line, "rows")) {
            print_rows();
        } else if (g_str_has_prefix(line, "cancelled ")) {
            guint index = (guint)strtoul(line + strlen("cancelled "), NULL, 10);
            printf("cancelled%u=%d\n", index, is_call_cancelled(index) ? 1 : 0);
        } else if (g_str_has_prefix(line, "complete ")) {
            char *rest = line + strlen("complete ");
            char *end = NULL;
            guint index = (guint)strtoul(rest, &end, 10);
            while (end && *end == ' ')
                end++;
            if (!end || !*end || !deliver(index, end)) {
                fprintf(stderr, "cannot complete call %u\n", index);
                return 4;
            }
        } else {
            fprintf(stderr, "unknown command: %s\n", line);
            return 2;
        }
    }
    return 0;
}
"""


class SettingsServicesVisibility(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-services.")
        root = Path(cls.tmp.name)
        page = PAGE.read_text().replace('#include "settings.h"\n', "", 1)
        harness = root / "services-visibility.c"
        harness.write_text(STUBS + page + MAIN)
        cls.binary = root / "services-visibility"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Services settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_script(self, lines):
        result = subprocess.run([str(self.binary)], input="\n".join(lines) + "\n",
                                env=dict(os.environ, G_DEBUG="fatal-criticals"),
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout.splitlines()

    def test_unmapped_signals_issue_no_list_services_until_map(self):
        self.assertEqual(self.run_script([
            "signal", "signal", "signal",
            "calls",
            "map",
            "calls",
            "complete 0 old",
            "rows",
        ]), [
            "calls=0",
            "calls=1",
            "rows=1",
            "row=Old service|old · Running",
        ])

    def test_hidden_signals_are_coalesced_and_remap_reloads_latest_once(self):
        self.assertEqual(self.run_script([
            "map",
            "complete 0 old",
            "rows",
            "unmap",
            "signal", "signal", "signal",
            "calls",
            "map",
            "calls",
            "complete 1 new",
            "rows",
        ]), [
            "rows=1",
            "row=Old service|old · Running",
            "calls=1",
            "calls=2",
            "rows=2",
            "row=Alpha service|alpha · Running",
            "row=Beta service|beta · Failed",
        ])

    def test_unmap_cancels_inflight_load_and_ignores_its_late_reply(self):
        self.assertEqual(self.run_script([
            "map",
            "calls",
            "cancelled 0",
            "unmap",
            "cancelled 0",
            "signal", "signal",
            "calls",
            "map",
            "calls",
            "complete 0 old",
            "rows",
            "complete 1 new",
            "rows",
        ]), [
            "calls=1",
            "cancelled0=0",
            "cancelled0=1",
            "calls=1",
            "calls=2",
            "rows=0",
            "rows=2",
            "row=Alpha service|alpha · Running",
            "row=Beta service|beta · Failed",
        ])


if __name__ == "__main__":
    unittest.main()
