"""Settings system info and switch rows: watch updates, requests, rollback and lifetime."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/rows.c"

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
    char *title, *subtitle, *label_text;
    gboolean sensitive, active;
    Widget *suffix;
    GCallback notify_cb;
    gpointer notify_data;
};
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)
static void widget_finalize(GObject *object)
{
    Widget *widget = (Widget *)object;
    g_free(widget->title);
    g_free(widget->subtitle);
    g_free(widget->label_text);
    g_clear_object(&widget->suffix);
    G_OBJECT_CLASS(widget_parent_class)->finalize(object);
}
static void widget_class_init(WidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = widget_finalize;
}
static void widget_init(Widget *widget)
{
    widget->sensitive = TRUE;
}
static Widget *widget_new(void)
{
    return g_object_new(widget_get_type(), NULL);
}

typedef Widget GtkWidget;
typedef Widget GtkLabel;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesRow;
typedef Widget AdwSwitchRow;
typedef Widget AdwPreferencesGroup;
typedef void (*AndesiteFunc)(gpointer);

G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_LABEL(w) ((GtkLabel *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_SWITCH_ROW(w) ((AdwSwitchRow *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define PANGO_ELLIPSIZE_END 3

static void row_text(gpointer row, const char *title, const char *subtitle)
{
    Widget *widget = row;
    g_free(widget->title);
    widget->title = g_strdup(title);
    g_free(widget->subtitle);
    widget->subtitle = g_strdup(subtitle);
}
static GtkWidget *adw_action_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *adw_switch_row_new(void) { return (GtkWidget *)widget_new(); }
static GtkWidget *gtk_label_new(const char *text)
{
    Widget *widget = widget_new();
    widget->label_text = g_strdup(text ? text : "");
    return (GtkWidget *)widget;
}
static void gtk_label_set_label(GtkLabel *label, const char *text)
{
    Widget *widget = (Widget *)label;
    g_free(widget->label_text);
    widget->label_text = g_strdup(text ? text : "");
}
static void gtk_label_set_selectable(GtkLabel *label, gboolean selectable)
{
    (void)label;
    (void)selectable;
}
static void gtk_label_set_ellipsize(GtkLabel *label, int mode)
{
    (void)label;
    (void)mode;
}
static void gtk_label_set_xalign(GtkLabel *label, float align)
{
    (void)label;
    (void)align;
}
static void gtk_widget_set_can_focus(GtkWidget *widget, gboolean can_focus)
{
    (void)widget;
    (void)can_focus;
}
static void gtk_widget_add_css_class(GtkWidget *widget, const char *name)
{
    (void)widget;
    (void)name;
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *suffix)
{
    Widget *widget = (Widget *)row;
    g_clear_object(&widget->suffix);
    widget->suffix = g_object_ref(suffix);
}
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    (void)group;
    (void)row;
}
static void gtk_widget_set_sensitive(GtkWidget *widget, gboolean sensitive)
{
    ((Widget *)widget)->sensitive = sensitive;
}
static gboolean adw_switch_row_get_active(AdwSwitchRow *row)
{
    return ((Widget *)row)->active;
}
static void adw_switch_row_set_active(AdwSwitchRow *row, gboolean active)
{
    Widget *widget = (Widget *)row;
    if (widget->active == active)
        return;
    widget->active = active;
    if (widget->notify_cb) {
        void (*callback)(GtkWidget *, GParamSpec *, gpointer) =
            (void (*)(GtkWidget *, GParamSpec *, gpointer))(void *)widget->notify_cb;
        callback((GtkWidget *)widget, NULL, widget->notify_data);
    }
}
static guint test_connect(gpointer instance, const char *signal, GCallback callback, gpointer data)
{
    if (g_strcmp0(signal, "notify::active") == 0) {
        Widget *widget = instance;
        widget->notify_cb = callback;
        widget->notify_data = data;
    }
    return 1;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    test_connect((instance), (signal), (GCallback)(callback), (data))

typedef struct {
    const char *iface;
    gpointer row;
    AndesiteFunc fn;
    gpointer data;
} Watch;
static Watch watches[32];
static guint n_watches;

static void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{
    if (n_watches < G_N_ELEMENTS(watches)) {
        watches[n_watches].iface = iface;
        watches[n_watches].row = lifetime;
        watches[n_watches].fn = fn;
        watches[n_watches].data = user_data;
        n_watches++;
    }
    fn(user_data);
}

static const char *fixture_string = "";
static gboolean fixture_bool = FALSE;
static gboolean fixture_system = TRUE;
static const char *last_string_iface, *last_string_prop;
static const char *last_bool_iface, *last_bool_prop;

static char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    last_string_iface = iface;
    last_string_prop = prop;
    return fixture_string ? g_strdup(fixture_string) : g_strdup(fallback);
}
static gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback)
{
    last_bool_iface = iface;
    last_bool_prop = prop;
    return fixture_bool;
}
static gboolean andesite_system_available(void) { return fixture_system; }

typedef struct { guint index; char *method; GTask *task; } FakeCall;
static FakeCall calls[32];
static guint n_calls;

static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    (void)iface;
    (void)reason;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    if (n_calls >= G_N_ELEMENTS(calls))
        return;
    FakeCall *call = &calls[n_calls];
    call->index = n_calls;
    call->method = g_strdup(method);
    call->task = g_task_new(NULL, cancel, callback, data);
    n_calls++;
}
static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
static char *andesite_error_text(const GError *error)
{
    return error ? g_strdup(error->message) : NULL;
}

static char *last_toast;
static guint toast_count;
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
"""

MAIN = r"""
static void pump(void)
{
    for (guint i = 0; i < 1000 && g_main_context_iteration(NULL, FALSE); i++)
        ;
}

static void fire_watch(Widget *row)
{
    for (guint i = 0; i < n_watches; i++)
        if (watches[i].row == row) {
            watches[i].fn(watches[i].data);
            return;
        }
    g_assert_not_reached();
}

static void deliver_ok(guint index)
{
    FakeCall *call = &calls[index];
    g_task_return_pointer(call->task, g_variant_ref_sink(g_variant_new_boolean(TRUE)),
                          (GDestroyNotify)g_variant_unref);
    pump();
}

static void deliver_error(guint index, const char *message)
{
    FakeCall *call = &calls[index];
    g_task_return_new_error(call->task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", message);
    pump();
}

static void toggle(Widget *row, gboolean active)
{
    adw_switch_row_set_active((AdwSwitchRow *)row, active);
}

#define CHECK(cond, msg) do { if (!(cond)) { fprintf(stderr, "%s\n", msg); return 1; } } while (0)

int main(void)
{
    /* System info rows update from their watch and show Unknown for empty or NULL values. */
    fixture_string = "ThinkPad X1";
    GtkWidget *info = row_system_info(NULL, "Model", "Host", "Model");
    CHECK(info != NULL, "row_system_info returned NULL");
    Widget *iw = (Widget *)info;
    CHECK(g_strcmp0(iw->title, "Model") == 0, "system info row title is wrong");
    CHECK(iw->suffix != NULL && g_strcmp0(iw->suffix->label_text, "ThinkPad X1") == 0,
          "initial system info value did not reach the row");
    CHECK(g_strcmp0(last_string_iface, "Host") == 0 && g_strcmp0(last_string_prop, "Model") == 0,
          "system info row queried the wrong interface or property");
    CHECK(n_watches == 1 && g_strcmp0(watches[0].iface, "Host") == 0 && watches[0].row == iw,
          "system info row did not watch Host with its row lifetime");
    fixture_string = "Updated Model";
    fire_watch(iw);
    CHECK(g_strcmp0(iw->suffix->label_text, "Updated Model") == 0,
          "system info row did not update from its watch");
    fixture_string = "";
    fire_watch(iw);
    CHECK(g_strcmp0(iw->suffix->label_text, "Unknown") == 0,
          "empty system info did not fall back to Unknown");
    fixture_string = NULL;
    fire_watch(iw);
    CHECK(g_strcmp0(iw->suffix->label_text, "Unknown") == 0,
          "NULL system info did not fall back to Unknown");
    g_object_unref(info);

    /* Switch rows reflect watched state without sending calls, and stay in sync with availability. */
    fixture_bool = FALSE;
    fixture_system = TRUE;
    GtkWidget *sw = row_system_switch(NULL, "Wi-Fi", "Turn it on", "Network", "WifiEnabled",
                                      "SetWifiEnabled", "Change Wi-Fi");
    CHECK(sw != NULL, "row_system_switch returned NULL");
    Widget *w = (Widget *)sw;
    CHECK(g_strcmp0(w->title, "Wi-Fi") == 0 && g_strcmp0(w->subtitle, "Turn it on") == 0,
          "switch row text is wrong");
    CHECK(!w->active, "switch did not start from the watched false value");
    CHECK(w->sensitive, "available system switch row is insensitive");
    CHECK(n_calls == 0, "initial watch update sent a service call");
    CHECK(g_strcmp0(last_bool_iface, "Network") == 0 && g_strcmp0(last_bool_prop, "WifiEnabled") == 0,
          "switch row queried the wrong interface or property");

    fixture_bool = TRUE;
    fire_watch(w);
    CHECK(w->active, "switch did not follow a watched true value");
    CHECK(n_calls == 0, "watch update sent a service call");
    fixture_system = FALSE;
    fire_watch(w);
    CHECK(!w->sensitive, "unavailable system switch row stayed sensitive");
    fixture_system = TRUE;
    fire_watch(w);
    CHECK(w->sensitive, "switch row did not become sensitive when the system returned");
    CHECK(n_calls == 0, "watch updates sent a service call");

    /* A user toggle sends one request; success keeps the new value. */
    toast_count = 0;
    toggle(w, FALSE);
    CHECK(n_calls == 1, "user toggle did not send exactly one request");
    CHECK(g_strcmp0(calls[0].method, "SetWifiEnabled") == 0, "user toggle sent the wrong method");
    deliver_ok(0);
    CHECK(toast_count == 0, "successful switch change showed an error toast");
    CHECK(!w->active, "successful switch change was reverted");
    CHECK(n_calls == 1, "successful response sent another request");

    /* A failed toggle shows the error and reverts without generating another call. */
    fixture_bool = TRUE;
    fire_watch(w);
    CHECK(w->active, "switch did not restore fixture state");
    toggle(w, FALSE);
    CHECK(n_calls == 2, "failed-toggle test did not send a request");
    deliver_error(1, "Could not change Wi-Fi");
    CHECK(toast_count == 1, "failed switch change did not show an error toast");
    CHECK(g_strcmp0(last_toast, "Could not change Wi-Fi") == 0, "error toast has the wrong text");
    CHECK(w->active, "failed switch change was not reverted to the watched value");
    CHECK(w->sensitive, "failed switch change left the row insensitive");
    CHECK(n_calls == 2, "rollback sent another service call");
    g_object_unref(sw);

    /* Closing the page while a toggle is pending keeps the row until the callback returns, then releases it. */
    fixture_bool = FALSE;
    GtkWidget *closing = row_system_switch(NULL, "Bluetooth", NULL, "Bluetooth", "Powered",
                                           "SetPowered", "Change Bluetooth");
    Widget *cw = (Widget *)closing;
    toggle(cw, TRUE);
    CHECK(n_calls == 3, "closing-row test did not send a request");
    GWeakRef weak;
    g_weak_ref_init(&weak, closing);
    g_object_unref(closing);
    g_autoptr(GObject) alive = g_weak_ref_get(&weak);
    CHECK(alive != NULL, "pending switch callback dropped its row reference too early");
    g_clear_object(&alive);
    deliver_error(2, "late failure");
    g_autoptr(GObject) gone = g_weak_ref_get(&weak);
    CHECK(gone == NULL, "switch callback leaked the row after completing");
    g_weak_ref_clear(&weak);
    return 0;
}
"""


class SystemRows(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-system-rows.")
        root = Path(cls.tmp.name)
        source = PAGE.read_text()
        start = source.index("/* --- Bound to andesited")
        end = source.index("/* --- Buttons and lists")
        harness = root / "rows.c"
        harness.write_text(STUBS + source[start:end] + MAIN)
        cls.binary = root / "rows"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the system rows harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_system_info_and_switch_rows(self):
        result = subprocess.run([str(self.binary)], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
