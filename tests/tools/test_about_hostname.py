#!/usr/bin/env python3
"""Exercise Settings About's device-name entry without GTK or a display."""
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-about.c"

# Minimal Gtk/Adw recorders around the real About page. Only GLib is needed,
# so this runs in the checks job; callbacks behave as GTK widgets would here.
STUBS = r"""
#include <glib.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct Row Row;
typedef Row GtkWidget;
typedef Row GtkLabel;
typedef Row GtkImage;
typedef Row GtkBox;
typedef Row GtkButton;
typedef Row GtkEditable;
typedef Row GdkClipboard;
typedef Row AdwEntryRow;
typedef Row AdwPreferencesRow;
typedef Row AdwPreferencesPage;
typedef Row AdwPreferencesGroup;
typedef Row GObject;
typedef struct { int dummy; } GParamSpec;
typedef struct { int dummy; } GAsyncResult;
typedef struct { int dummy; } GCancellable;
typedef void (*GCallback)(void);
typedef void (*GAsyncReadyCallback)(GObject *, GAsyncResult *, gpointer);
typedef void (*AndesiteFunc)(gpointer user_data);

#define G_CALLBACK(f) ((GCallback)(f))
#define GTK_ORIENTATION_VERTICAL 1
#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_LABEL(w) ((GtkLabel *)(w))
#define GTK_IMAGE(w) ((GtkImage *)(w))
#define GTK_BOX(w) ((GtkBox *)(w))
#define GTK_BUTTON(w) ((GtkButton *)(w))
#define GTK_EDITABLE(w) ((GtkEditable *)(w))
#define ADW_ENTRY_ROW(w) ((AdwEntryRow *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define G_OBJECT(o) ((GObject *)(o))

typedef struct { const char *key; gpointer value; } Data;
struct Row {
    char *text;
    gboolean focus_within; /* Keyboard focus belongs to the row's GtkText child. */
    const char *title;
    gboolean show_apply;
    gboolean sensitive;
    GCallback apply_cb, focus_cb, clicked_cb;
    gpointer apply_data, focus_data, clicked_data;
    Data data[4];
    guint n_data;
};

static void g_object_unref(gpointer p) { (void)p; }
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

static gpointer g_object_ref(gpointer p) { return p; }
static void g_object_set_data(gpointer p, const char *key, gpointer value)
{
    Row *r = p;
    for (guint i = 0; i < r->n_data; i++)
        if (!strcmp(r->data[i].key, key)) {
            r->data[i].value = value;
            return;
        }
    if (r->n_data < G_N_ELEMENTS(r->data)) {
        r->data[r->n_data].key = key;
        r->data[r->n_data].value = value;
        r->n_data++;
    }
}
static void g_object_set_data_full(gpointer p, const char *key, gpointer value, GDestroyNotify destroy)
{
    (void)destroy;
    g_object_set_data(p, key, value);
}
static gpointer g_object_get_data(gpointer p, const char *key)
{
    Row *r = p;
    for (guint i = 0; i < r->n_data; i++)
        if (!strcmp(r->data[i].key, key))
            return r->data[i].value;
    return NULL;
}

static Row *new_row(void)
{
    Row *r = g_new0(Row, 1);
    r->text = g_strdup("");
    return r;
}
static AdwPreferencesPage *page_new(void) { return new_row(); }
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *desc)
{
    (void)page; (void)title; (void)desc;
    return new_row();
}
static GtkWidget *gtk_box_new(int orientation, int spacing) { (void)orientation; (void)spacing; return (GtkWidget *)new_row(); }
static GtkWidget *gtk_image_new_from_icon_name(const char *name) { (void)name; return (GtkWidget *)new_row(); }
static GtkWidget *gtk_label_new(const char *text)
{
    Row *r = new_row();
    g_free(r->text);
    r->text = g_strdup(text ? text : "");
    return (GtkWidget *)r;
}
static void gtk_image_set_pixel_size(GtkImage *image, int size) { (void)image; (void)size; }
static void gtk_widget_add_css_class(GtkWidget *widget, const char *name) { (void)widget; (void)name; }
static void gtk_box_append(GtkBox *box, GtkWidget *child) { (void)box; (void)child; }
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row) { (void)group; (void)row; }
static void adw_preferences_group_set_header_suffix(AdwPreferencesGroup *group, GtkWidget *suffix) { (void)group; (void)suffix; }
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title) { row->title = title; }
static void adw_entry_row_set_show_apply_button(AdwEntryRow *row, gboolean show) { row->show_apply = show; }
static char *host_name;
static Row *entry_row;
typedef struct { AndesiteFunc fn; gpointer data; } Watch;
static Watch watches[16];
static guint n_watches;

static GtkWidget *adw_entry_row_new(void)
{
    Row *r = new_row();
    r->title = "entry";
    entry_row = r;
    return (GtkWidget *)r;
}
static void gtk_label_set_label(GtkLabel *label, const char *text)
{
    g_free(label->text);
    label->text = g_strdup(text ? text : "");
}
static void gtk_editable_set_text(GtkEditable *editable, const char *text)
{
    g_free(editable->text);
    editable->text = g_strdup(text ? text : "");
}
static const char *gtk_editable_get_text(GtkEditable *editable) { return editable->text ? editable->text : ""; }
typedef guint GtkStateFlags;
#define GTK_STATE_FLAG_FOCUS_WITHIN (1U << 14)
static gboolean gtk_widget_has_focus(GtkWidget *widget) { (void)widget; return FALSE; }
static GtkStateFlags gtk_widget_get_state_flags(GtkWidget *row)
{
    return row->focus_within ? GTK_STATE_FLAG_FOCUS_WITHIN : 0;
}
static GdkClipboard *gtk_widget_get_clipboard(GtkWidget *widget) { (void)widget; return NULL; }
static void gdk_clipboard_set_text(GdkClipboard *clipboard, const char *text) { (void)clipboard; (void)text; }
static GtkWidget *row_info(AdwPreferencesGroup *group, const char *title, const char *value)
{
    (void)group; (void)title; (void)value;
    return (GtkWidget *)new_row();
}
static void row_info_set(GtkWidget *row, const char *value) { (void)row; (void)value; }
static GtkWidget *row_system_info(AdwPreferencesGroup *group, const char *title, const char *iface, const char *prop)
{
    (void)group; (void)title; (void)iface; (void)prop;
    return (GtkWidget *)new_row();
}
static GtkWidget *flat_button(const char *what, const char *tooltip, gboolean is_icon)
{
    (void)what; (void)tooltip; (void)is_icon;
    return (GtkWidget *)new_row();
}
static char *format_size(guint64 bytes) { return g_strdup_printf("%" G_GUINT64_FORMAT " B", bytes); }

static char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    (void)iface;
    if (!strcmp(prop, "Hostname") && host_name)
        return g_strdup(host_name);
    return g_strdup(fallback);
}
static gint64 andesite_get_int(const char *iface, const char *prop, gint64 fallback)
{
    (void)iface; (void)prop;
    return fallback;
}
static void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{
    (void)iface; (void)lifetime;
    if (n_watches < G_N_ELEMENTS(watches)) {
        watches[n_watches].fn = fn;
        watches[n_watches].data = user_data;
        n_watches++;
    }
    fn(user_data);
}
static void andesite_when_ready(const char *iface, gpointer lifetime, AndesiteFunc fn,
                                gpointer user_data, GDestroyNotify destroy)
{
    (void)iface; (void)lifetime; (void)destroy;
    fn(user_data);
}
static void fire_host(void)
{
    for (guint i = 0; i < n_watches; i++)
        watches[i].fn(watches[i].data);
}

static int run_called;
static int call_issued;
static GAsyncReadyCallback call_cb;
static gpointer call_data;
static char *call_method;
static gboolean call_ok;

static void __attribute__((unused)) andesite_run(GtkWidget *widget, const char *iface, const char *method,
                                                 GVariant *params, const char *reason)
{
    (void)widget; (void)iface; (void)reason;
    run_called++;
    g_free(call_method);
    call_method = g_strdup(method);
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
}
static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    (void)iface; (void)reason; (void)cancellable;
    call_issued = 1;
    g_free(call_method);
    call_method = g_strdup(method);
    call_cb = callback;
    call_data = user_data;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
}
static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result;
    if (call_ok)
        return g_variant_ref_sink(g_variant_new_boolean(TRUE));
    if (error)
        *error = g_error_new_literal(g_quark_from_static_string("about-test"), 1, "rejected host name");
    return NULL;
}
static char *andesite_error_text(const GError *error)
{
    return g_strdup(error && error->message ? error->message : "");
}
static char *last_toast;
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list ap;
    va_start(ap, format);
    g_free(last_toast);
    last_toast = g_strdup_vprintf(format, ap);
    va_end(ap);
}
static gulong test_connect(Row *row, const char *signal, GCallback callback, gpointer data)
{
    if (!strcmp(signal, "apply")) {
        row->apply_cb = callback;
        row->apply_data = data;
    } else if (!strcmp(signal, "state-flags-changed")) {
        row->focus_cb = callback;
        row->focus_data = data;
    } else if (!strcmp(signal, "clicked")) {
        row->clicked_cb = callback;
        row->clicked_data = data;
    }
    return 0;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    test_connect((Row *)(instance), (signal), (GCallback)(callback), (data))
"""

MAIN = r"""
typedef void (*ApplyFunc)(AdwEntryRow *, gpointer);
typedef void (*FocusFunc)(GtkWidget *, GtkStateFlags, gpointer);

static Row *find_entry(Row *page)
{
    (void)page;
    return entry_row;
}

static int check(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "%s\n", what);
        return 0;
    }
    return 1;
}

static int scenario_focus(void)
{
    host_name = g_strdup("andesite");
    page_about_new();
    Row *row = find_entry(NULL);
    if (!check(row && row->apply_cb, "entry row was not created"))
        return 1;
    if (!check(!strcmp(gtk_editable_get_text((GtkEditable *)row), "andesite"), "initial name is wrong"))
        return 1;

    row->focus_within = TRUE;
    if (!check(row->focus_cb != NULL, "no focus handler is connected"))
        return 1;
    gtk_editable_set_text((GtkEditable *)row, "unsaved-name");
    g_free(host_name);
    host_name = g_strdup("granite");
    fire_host();
    if (!check(!strcmp(gtk_editable_get_text((GtkEditable *)row), "unsaved-name"), "focused field was overwritten"))
        return 1;

    row->focus_within = FALSE;
    ((FocusFunc)row->focus_cb)((GtkWidget *)row, GTK_STATE_FLAG_FOCUS_WITHIN, row->focus_data);
    while (g_main_context_iteration(NULL, FALSE))
        ;
    if (!check(!strcmp(gtk_editable_get_text((GtkEditable *)row), "granite"), "focus-out did not show the real name"))
        return 1;
    return 0;
}

static int scenario_failed_apply(void)
{
    host_name = g_strdup("granite");
    page_about_new();
    Row *row = find_entry(NULL);
    if (!check(row && row->apply_cb, "entry row was not created"))
        return 1;

    gtk_editable_set_text((GtkEditable *)row, "bad name");
    row->focus_within = TRUE;
    ((ApplyFunc)row->apply_cb)((AdwEntryRow *)row, row->apply_data);
    if (!check(call_issued && call_method && !strcmp(call_method, "SetHostname"), "apply did not call SetHostname"))
        return 1;
    if (!check(!run_called, "apply still used fire-and-forget andesite_run"))
        return 1;
    call_ok = FALSE;
    call_issued = 0;
    GAsyncResult result = { 0 };
    if (!check(call_cb != NULL, "SetHostname has no completion callback"))
        return 1;
    call_cb(NULL, &result, call_data);
    if (!check(!strcmp(gtk_editable_get_text((GtkEditable *)row), "granite"), "failed apply left the rejected name"))
        return 1;
    if (!check(last_toast && strstr(last_toast, "rejected host name"), "failed apply did not show the error"))
        return 1;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    if (!strcmp(argv[1], "focus"))
        return scenario_focus();
    if (!strcmp(argv[1], "failed-apply"))
        return scenario_failed_apply();
    return 2;
}
"""


class AboutHostname(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "glib-2.0"]).returncode:
            raise unittest.SkipTest("needs the GLib development files")
        source = PAGE.read_text()
        source = source.replace('#include "settings.h"\n', "").replace("#include <sys/statvfs.h>\n", "")
        cls.tmp = tempfile.TemporaryDirectory()
        harness = Path(cls.tmp.name) / "about.c"
        cls.binary = Path(cls.tmp.name) / "about"
        harness.write_text(STUBS + source + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "glib-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function",
                        "-Werror", "-o", str(cls.binary), str(harness), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_scenario(self, name):
        result = subprocess.run([str(self.binary), name], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_focus_out_shows_a_name_changed_elsewhere(self):
        self.run_scenario("focus")

    def test_failed_apply_restores_the_real_name(self):
        self.run_scenario("failed-apply")


if __name__ == "__main__":
    unittest.main()
