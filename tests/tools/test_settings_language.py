"""Exercise Settings' Language page request lifetime and locale mapping."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-language.c"

# Minimal Gtk/Adw and andesited stubs around the real page_language_new().
STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GTK_INVALID_LIST_POSITION ((guint)-1)
#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define ADW_COMBO_ROW(w) ((AdwComboRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define G_LIST_MODEL(w) ((GtkStringList *)(w))
#define GTK_TYPE_STRING_OBJECT G_TYPE_OBJECT

typedef struct { GObject parent; char **labels; } GtkStringList;
typedef struct { GObjectClass parent_class; } GtkStringListClass;
G_DEFINE_TYPE(GtkStringList, gtk_string_list, G_TYPE_OBJECT)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkStringList, g_object_unref)
static void gtk_string_list_finalize(GObject *o)
{
    g_strfreev(((GtkStringList *)o)->labels);
    G_OBJECT_CLASS(gtk_string_list_parent_class)->finalize(o);
}
static void gtk_string_list_class_init(GtkStringListClass *k)
{
    G_OBJECT_CLASS(k)->finalize = gtk_string_list_finalize;
}
static void gtk_string_list_init(GtkStringList *s) { (void)s; }
static GtkStringList *gtk_string_list_new(const char *const *labels)
{
    GtkStringList *s = g_object_new(gtk_string_list_get_type(), NULL);
    s->labels = labels ? g_strdupv((char **)labels) : NULL;
    return s;
}

typedef struct _Widget Widget;
typedef Widget GtkWidget;
typedef Widget AdwComboRow;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesRow;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwPreferencesPage;
typedef void (*NotifyFunc)(AdwComboRow *, GParamSpec *, gpointer);
typedef void (*ButtonFunc)(GtkWidget *, gpointer);

struct _Widget {
    GObject parent;
    char *title, *subtitle;
    guint selected;
    gboolean search;
    GtkStringList *model;
    NotifyFunc notify;
    gpointer notify_data;
    ButtonFunc button_cb;
    gpointer button_data;
};
typedef struct { GObjectClass parent_class; } WidgetClass;
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

static void widget_finalize(GObject *o)
{
    Widget *w = (Widget *)o;
    g_free(w->title);
    g_free(w->subtitle);
    g_clear_object(&w->model);
    G_OBJECT_CLASS(widget_parent_class)->finalize(o);
}
static void widget_class_init(WidgetClass *k) { G_OBJECT_CLASS(k)->finalize = widget_finalize; }
static void widget_init(Widget *w) { w->selected = GTK_INVALID_LIST_POSITION; }
static Widget *widget_new(void) { return g_object_new(widget_get_type(), NULL); }

static Widget *combo_rows[8];
static guint n_combo_rows;
static Widget *buttons[8];
static guint n_buttons;

static AdwPreferencesPage *page_new(void) { return (AdwPreferencesPage *)widget_new(); }
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page; (void)title; (void)description;
    return (AdwPreferencesGroup *)widget_new();
}
static AdwComboRow *adw_combo_row_new(void)
{
    Widget *row = widget_new();
    if (n_combo_rows < G_N_ELEMENTS(combo_rows))
        combo_rows[n_combo_rows++] = row;
    return (AdwComboRow *)row;
}
static void set_text(char **field, const char *text)
{
    g_free(*field);
    *field = g_strdup(text);
}
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title) { set_text(&row->title, title); }
static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle) { set_text(&row->subtitle, subtitle); }
static void adw_combo_row_set_model(AdwComboRow *row, GtkStringList *model)
{
    g_clear_object(&row->model);
    row->model = model ? g_object_ref(model) : NULL;
}
static guint adw_combo_row_get_selected(AdwComboRow *row) { return row->selected; }
static void adw_combo_row_set_selected(AdwComboRow *row, guint selected)
{
    if (row->selected == selected)
        return;
    row->selected = selected;
    if (row->notify)
        row->notify(row, NULL, row->notify_data);
}
static void adw_combo_row_set_enable_search(AdwComboRow *row, gboolean search) { row->search = search; }
static void adw_combo_row_set_expression(AdwComboRow *row, gpointer expression) { (void)row; (void)expression; }
static gpointer gtk_property_expression_new(GType type, gpointer closure, const char *property)
{
    (void)type; (void)closure;
    return (gpointer)property;
}
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row) { (void)group; (void)row; }
static GtkWidget *row_button(AdwPreferencesGroup *group, const char *title, const char *subtitle, GCallback cb, gpointer data)
{
    (void)group;
    Widget *row = widget_new();
    set_text(&row->title, title);
    set_text(&row->subtitle, subtitle);
    row->button_cb = (ButtonFunc)cb;
    row->button_data = data;
    if (n_buttons < G_N_ELEMENTS(buttons))
        buttons[n_buttons++] = row;
    return row;
}
static gulong test_connect(gpointer instance, const char *signal, GCallback cb, gpointer data)
{
    Widget *row = instance;
    if (g_str_equal(signal, "notify::selected")) {
        row->notify = (NotifyFunc)cb;
        row->notify_data = data;
    }
    return 1;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    test_connect((instance), (signal), (GCallback)(callback), (data))

static char *host_locale = "C.UTF-8";
static char **test_layouts;
static char *last_toast;
static guint toast_count;

typedef void (*AndesiteFunc)(gpointer);
static AndesiteFunc watch_fn;
static gpointer watch_data;

static void set_locale(const char *locale) { host_locale = (char *)locale; }
static char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    (void)iface; (void)prop;
    return g_strdup(host_locale ? host_locale : fallback);
}
static void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    (void)iface; (void)lifetime;
    watch_fn = fn;
    watch_data = data;
    fn(data);
}
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list args;
    va_start(args, format);
    g_free(last_toast);
    last_toast = g_strdup_vprintf(format, args);
    va_end(args);
    toast_count++;
}
static GSettings *andesite_settings(void) { return NULL; }
static char **test_get_strv(const char *key)
{
    (void)key;
    return test_layouts ? g_strdupv(test_layouts) : g_new0(char *, 1);
}
#undef g_settings_get_strv
#define g_settings_get_strv(settings, key) test_get_strv(key)

typedef struct {
    char *iface, *method;
    GVariant *params;
    GCancellable *cancel;
    GAsyncReadyCallback cb;
    gpointer data;
} Call;
static Call calls[8];
static guint n_calls;

static void clear_calls(void)
{
    for (guint i = 0; i < n_calls; i++) {
        g_free(calls[i].iface);
        g_free(calls[i].method);
        g_clear_pointer(&calls[i].params, g_variant_unref);
        g_clear_object(&calls[i].cancel);
    }
    memset(calls, 0, sizeof calls);
    n_calls = 0;
}
static void record_call(const char *iface, const char *method, GVariant *params, GCancellable *cancel,
                        GAsyncReadyCallback cb, gpointer data)
{
    if (n_calls >= G_N_ELEMENTS(calls))
        return;
    Call *c = &calls[n_calls++];
    c->iface = g_strdup(iface);
    c->method = g_strdup(method);
    c->params = params ? g_variant_ref_sink(params) : NULL;
    c->cancel = cancel ? g_object_ref(cancel) : NULL;
    c->cb = cb;
    c->data = data;
}
static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback cb, gpointer data)
{
    (void)reason;
    record_call(iface, method, params, cancel, cb, data);
}
static void __attribute__((unused)) andesite_run(GtkWidget *widget, const char *iface, const char *method,
                                                 GVariant *params, const char *reason)
{
    (void)widget; (void)reason;
    record_call(iface, method, params, NULL, NULL, NULL);
}
typedef struct { GVariant *reply; GError *error; } Result;
static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    Result *r = (Result *)result;
    if (r->error) {
        if (error)
            *error = g_error_copy(r->error);
        return NULL;
    }
    return r->reply ? g_variant_ref(r->reply) : g_variant_ref_sink(g_variant_new_boolean(TRUE));
}
static char *andesite_error_text(const GError *error)
{
    if (!error || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return NULL;
    return g_strdup(error->message);
}
"""

MAIN = r"""
static int row_alive;
static void on_row_weak(gpointer data, GObject *object)
{
    (void)data; (void)object;
    row_alive = 0;
}
static void activate(Widget *button)
{
    if (button && button->button_cb)
        button->button_cb((GtkWidget *)button, button->button_data);
}
static void select_language(guint index)
{
    adw_combo_row_set_selected((AdwComboRow *)combo_rows[0], index);
}
static void finish_call(guint index, gboolean ok)
{
    Call *c = &calls[index];
    if (!c->cb)
        return;
    Result r = { 0 };
    if (ok)
        r.reply = g_variant_ref_sink(g_variant_new_boolean(TRUE));
    else
        r.error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Request failed");
    c->cb(NULL, (GAsyncResult *)&r, c->data);
    g_clear_pointer(&r.reply, g_variant_unref);
    g_clear_error(&r.error);
}
static guint active_calls(void)
{
    guint active = 0;
    for (guint i = 0; i < n_calls; i++)
        if (!calls[i].cancel || !g_cancellable_is_cancelled(calls[i].cancel))
            active++;
    return active;
}
static const char *params_string(guint index, char *out, gsize size)
{
    const char *a = "", *b = NULL;
    if (!calls[index].params)
        return "-";
    if (g_variant_n_children(calls[index].params) == 1)
        g_variant_get(calls[index].params, "(&s)", &a);
    else
        g_variant_get(calls[index].params, "(&s&s)", &a, &b);
    if (b)
        g_snprintf(out, size, "%s|%s", a, b);
    else
        g_snprintf(out, size, "%s", a);
    return out;
}
int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    char params[256];
    if (g_str_equal(argv[1], "mapping") && argc == 3) {
        set_locale(argv[2]);
        page_language_new();
        Widget *r = combo_rows[0];
        guint n = 0;
        while (r->model && r->model->labels && r->model->labels[n])
            n++;
        printf("selected=%u\nsubtitle=%s\nlabels=%u\nfirst=%s\nlast=%s\nsearch=%d\n",
               r->selected, r->subtitle ? r->subtitle : "-", n,
               r->model && r->model->labels && r->model->labels[0] ? r->model->labels[0] : "-",
               r->model && r->model->labels && n ? r->model->labels[n - 1] : "-", r->search);
        return 0;
    }
    if (g_str_equal(argv[1], "select-two")) {
        set_locale("C.UTF-8");
        page_language_new();
        clear_calls();
        select_language(1);
        select_language(10);
        printf("calls=%u\nactive=%u\n", n_calls, active_calls());
        printf("first_cancel=%d\nfirst_cancelled=%d\n",
               calls[0].cancel != NULL, calls[0].cancel && g_cancellable_is_cancelled(calls[0].cancel));
        printf("second_cancel=%d\nsecond_cancelled=%d\n",
               calls[1].cancel != NULL, calls[1].cancel && g_cancellable_is_cancelled(calls[1].cancel));
        printf("second_method=%s\nsecond_locale=%s\n", calls[1].method ? calls[1].method : "-",
               params_string(1, params, sizeof params));
        printf("first_iface=%s\n", calls[0].iface ? calls[0].iface : "-");
        return 0;
    }
    if (g_str_equal(argv[1], "language-reply")) {
        set_locale("C.UTF-8");
        page_language_new();
        clear_calls();
        select_language(1);
        finish_call(0, FALSE);
        printf("failed_selected=%u\nfailed_toast=%s\n", combo_rows[0]->selected, last_toast ? last_toast : "-");
        select_language(1);
        set_locale("en_US.UTF-8");
        finish_call(1, TRUE);
        printf("success_selected=%u\nsuccess_toast=%s\n", combo_rows[0]->selected, last_toast ? last_toast : "-");
        return 0;
    }
    if (g_str_equal(argv[1], "close-language")) {
        set_locale("C.UTF-8");
        page_language_new();
        clear_calls();
        select_language(1);
        Widget *row = combo_rows[0];
        row_alive = 1;
        g_object_weak_ref(G_OBJECT(row), on_row_weak, NULL);
        combo_rows[0] = NULL;
        g_object_unref(row);
        printf("alive_after_unref=%d\ncancel=%d\ncancelled=%d\n", row_alive,
               calls[0].cancel != NULL, calls[0].cancel && g_cancellable_is_cancelled(calls[0].cancel));
        finish_call(0, TRUE);
        printf("alive_after_reply=%d\ntoast=%u\nlast_toast=%s\n", row_alive, toast_count,
               last_toast ? last_toast : "-");
        return 0;
    }
    if (g_str_equal(argv[1], "keyboard-twice")) {
        set_locale("C.UTF-8");
        test_layouts = (char *[]) { "us(intl)", "de", NULL };
        page_language_new();
        Widget *button = buttons[0];
        clear_calls();
        activate(button);
        activate(button);
        printf("calls=%u\ncancel=%d\nmethod=%s\nparams=%s\n", n_calls,
               n_calls && calls[0].cancel != NULL, n_calls ? calls[0].method : "-",
               n_calls ? params_string(0, params, sizeof params) : "-");
        finish_call(0, TRUE);
        activate(button);
        printf("after_retry=%u\n", n_calls);
        return 0;
    }
    if (g_str_equal(argv[1], "keyboard-empty")) {
        set_locale("C.UTF-8");
        test_layouts = (char *[]) { NULL };
        page_language_new();
        Widget *button = buttons[0];
        clear_calls();
        activate(button);
        printf("calls=%u\ntoast=%u\nlast_toast=%s\n", n_calls, toast_count, last_toast ? last_toast : "-");
        return 0;
    }
    if (g_str_equal(argv[1], "keyboard-failed")) {
        set_locale("C.UTF-8");
        test_layouts = (char *[]) { "us", NULL };
        page_language_new();
        Widget *button = buttons[0];
        clear_calls();
        activate(button);
        finish_call(0, FALSE);
        printf("toast=%u\nlast_toast=%s\n", toast_count, last_toast ? last_toast : "-");
        activate(button);
        printf("retry=%u\n", n_calls);
        return 0;
    }
    if (g_str_equal(argv[1], "close-keyboard")) {
        set_locale("C.UTF-8");
        test_layouts = (char *[]) { "us", NULL };
        page_language_new();
        Widget *button = buttons[0];
        clear_calls();
        activate(button);
        row_alive = 1;
        g_object_weak_ref(G_OBJECT(button), on_row_weak, NULL);
        buttons[0] = NULL;
        g_object_unref(button);
        printf("alive_after_unref=%d\ncancel=%d\ncancelled=%d\n", row_alive,
               calls[0].cancel != NULL, calls[0].cancel && g_cancellable_is_cancelled(calls[0].cancel));
        finish_call(0, TRUE);
        printf("alive_after_reply=%d\ntoast=%u\n", row_alive, toast_count);
        return 0;
    }
    return 2;
}
"""


class SettingsLanguage(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-language.")
        root = Path(cls.tmp.name)
        source = PAGE.read_text().replace('#include "settings.h"\n', "", 1)
        harness = root / "language.c"
        harness.write_text(STUBS + "\n" + source + "\n" + MAIN)
        cls.binary = root / "language"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Language settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_harness(self, *args):
        result = subprocess.run([str(self.binary), *args], env=dict(os.environ),
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return dict(line.split("=", 1) for line in result.stdout.splitlines())

    def test_locale_choices_and_mapping(self):
        cases = {
            "C.UTF-8": ("0", "-"),
            "C": ("0", "-"),
            "POSIX": ("0", "-"),
            "en_US.UTF-8": ("1", "-"),
            "xx_YY.UTF-8": (str((1 << 32) - 1), "Current locale: xx_YY.UTF-8"),
        }
        for locale, (selected, subtitle) in cases.items():
            with self.subTest(locale=locale):
                out = self.run_harness("mapping", locale)
                self.assertEqual(out["selected"], selected)
                self.assertEqual(out["subtitle"], subtitle)
                self.assertEqual(out["labels"], "52")
                self.assertEqual(out["first"], "System default (C.UTF-8)")
                self.assertEqual(out["last"], "繁體中文")
                self.assertEqual(out["search"], "1")

    def test_rapid_selection_cancels_previous_call(self):
        out = self.run_harness("select-two")
        self.assertEqual(out["calls"], "2")
        self.assertEqual(out["active"], "1")
        self.assertEqual(out["first_cancel"], "1")
        self.assertEqual(out["first_cancelled"], "1")
        self.assertEqual(out["second_cancelled"], "0")
        self.assertEqual(out["second_method"], "SetLanguage")
        self.assertEqual(out["first_iface"], "Locale")
        self.assertEqual(out["second_locale"], "de_DE.UTF-8")

    def test_closing_page_cancels_language_and_ignores_reply(self):
        out = self.run_harness("close-language")
        self.assertEqual(out["alive_after_unref"], "0")
        self.assertEqual(out["cancel"], "1")
        self.assertEqual(out["cancelled"], "1")
        self.assertEqual(out["alive_after_reply"], "0")
        self.assertEqual(out["toast"], "0")

    def test_language_reply_updates_selection_and_toasts(self):
        out = self.run_harness("language-reply")
        self.assertEqual(out["failed_selected"], "0")
        self.assertEqual(out["failed_toast"], "Request failed")
        self.assertEqual(out["success_selected"], "1")
        self.assertEqual(out["success_toast"], "Log out and in again to use it everywhere")

    def test_keyboard_button_ignores_double_activation_and_converts_layouts(self):
        out = self.run_harness("keyboard-twice")
        self.assertEqual(out["calls"], "1")
        self.assertEqual(out["cancel"], "1")
        self.assertEqual(out["method"], "SetKeyboard")
        self.assertEqual(out["params"], "us,de|intl,")
        self.assertEqual(out["after_retry"], "2")

    def test_keyboard_empty_layouts_toasts_without_call(self):
        out = self.run_harness("keyboard-empty")
        self.assertEqual(out["calls"], "0")
        self.assertEqual(out["toast"], "1")
        self.assertEqual(out["last_toast"], "It already is")

    def test_keyboard_failure_toasts_and_allows_retry(self):
        out = self.run_harness("keyboard-failed")
        self.assertEqual(out["toast"], "1")
        self.assertEqual(out["last_toast"], "Request failed")
        self.assertEqual(out["retry"], "2")

    def test_closing_page_cancels_keyboard_and_ignores_reply(self):
        out = self.run_harness("close-keyboard")
        self.assertEqual(out["alive_after_unref"], "0")
        self.assertEqual(out["cancel"], "1")
        self.assertEqual(out["cancelled"], "1")
        self.assertEqual(out["alive_after_reply"], "0")
        self.assertEqual(out["toast"], "0")


if __name__ == "__main__":
    unittest.main()
