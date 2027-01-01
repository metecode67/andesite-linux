"""Settings Power: a rejected power-mode change returns to the daemon's profile."""
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-power.c"

# Minimal widget and andesited stubs around the real Power mode section of
# page-power.c, so the test only needs GIO and can run in the checks job.
STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _Widget Widget;
typedef struct { GObjectClass parent_class; } WidgetClass;
typedef Widget GtkWidget;
typedef Widget GtkCheckButton;
#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_CHECK_BUTTON(w) ((GtkCheckButton *)(w))

struct _Widget {
    GObject parent;
    gboolean active;
    gboolean visible;
};
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)
static void widget_finalize(GObject *object)
{
    G_OBJECT_CLASS(widget_parent_class)->finalize(object);
}
static void widget_class_init(WidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = widget_finalize;
}
static void widget_init(Widget *widget)
{
    widget->visible = TRUE;
}
static const char *daemon_profile = "balanced";
static const char *const all_modes[] = { "power-saver", "balanced", "performance", NULL };
static const char *const limited_modes[] = { "power-saver", "balanced", NULL };
static const char *const *daemon_modes = all_modes;
static GDBusProxy *andesite_system(const char *iface)
{
    (void)iface;
    return (GDBusProxy *)1; /* identity only: no real bus in this test */
}
static GVariant *cached_property(GDBusProxy *proxy, const char *property)
{
    (void)proxy;
    return !strcmp(property, "Profiles") && daemon_modes
        ? g_variant_ref_sink(g_variant_new_strv(daemon_modes, -1)) : NULL;
}
#define g_dbus_proxy_get_cached_property cached_property
static char *last_toast;
static gboolean finish_success;
static gboolean call_seen;
static gboolean run_seen;
static char *call_iface;
static char *call_method;
static char *call_profile;
static GAsyncReadyCallback call_callback;
static gpointer call_data;

static char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    (void)iface;
    (void)prop;
    return g_strdup(daemon_profile ? daemon_profile : fallback);
}
static void andesite_when_ready(const char *iface, gpointer lifetime, void (*fn)(gpointer),
                                gpointer user_data, GDestroyNotify destroy)
{
    (void)iface;
    (void)lifetime;
    (void)destroy;
    fn(user_data);
}
static gboolean gtk_check_button_get_active(GtkCheckButton *check)
{
    return check->active;
}
static void gtk_check_button_set_active(GtkCheckButton *check, gboolean active)
{
    check->active = active;
}
static void gtk_widget_set_visible(GtkWidget *widget, gboolean visible)
{
    widget->visible = visible;
}
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list args;
    va_start(args, format);
    g_free(last_toast);
    last_toast = g_strdup_vprintf(format, args);
    va_end(args);
}
static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    (void)reason;
    (void)cancel;
    g_free(call_iface);
    g_free(call_method);
    g_free(call_profile);
    call_iface = g_strdup(iface);
    call_method = g_strdup(method);
    call_profile = NULL;
    if (params) {
        g_variant_ref_sink(params);
        g_variant_get(params, "(s)", &call_profile);
        g_variant_unref(params);
    }
    call_callback = callback;
    call_data = data;
    call_seen = TRUE;
}
static void andesite_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    (void)widget;
    (void)iface;
    (void)method;
    (void)reason;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    run_seen = TRUE;
}
static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result;
    if (finish_success)
        return g_variant_ref_sink(g_variant_new_boolean(TRUE));
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "SetProfile failed");
    return NULL;
}
static char *andesite_error_text(const GError *error)
{
    if (!error || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return NULL;
    return g_strdup(error->message);
}
"""

MAIN = r"""
static int check_state(Widget *group, gboolean expected[3])
{
    for (guint i = 0; i < 3; i++) {
        Widget *check = g_object_get_data(G_OBJECT(group), profile_titles[i][0]);
        if (!check || check->active != expected[i])
            return 0;
    }
    return 1;
}
static Widget *click(Widget *group, int index)
{
    for (guint i = 0; i < 3; i++) {
        Widget *check = g_object_get_data(G_OBJECT(group), profile_titles[i][0]);
        gtk_check_button_set_active((GtkCheckButton *)check, (int)i == index);
    }
    g_clear_pointer(&call_iface, g_free);
    g_clear_pointer(&call_method, g_free);
    g_clear_pointer(&call_profile, g_free);
    call_callback = NULL;
    call_data = NULL;
    call_seen = FALSE;
    run_seen = FALSE;
    Widget *chosen = g_object_get_data(G_OBJECT(group), profile_titles[index][0]);
    on_profile((GtkCheckButton *)chosen, profile_titles[index][0]);
    return chosen;
}
static void finish_call(gboolean success)
{
    GAsyncReadyCallback cb = call_callback;
    gpointer data = call_data;
    finish_success = success;
    call_callback = NULL;
    call_data = NULL;
    if (cb)
        cb(NULL, NULL, data);
}
int main(void)
{
    Widget *group = g_object_new(widget_get_type(), NULL);
    for (guint i = 0; i < 3; i++) {
        Widget *check = g_object_new(widget_get_type(), NULL);
        g_object_set_data(G_OBJECT(group), profile_titles[i][0], check);
        g_object_set_data(G_OBJECT(check), "profile-nick", (gpointer)profile_titles[i][0]);
        g_object_set_data(G_OBJECT(check), "profile-group", group);
        g_object_set_data(G_OBJECT(check), "profile-row", g_object_new(widget_get_type(), NULL));
    }
    daemon_profile = "balanced";
    update_profiles(group);
    if (!check_state(group, (gboolean[3]){ FALSE, TRUE, FALSE })) {
        fprintf(stderr, "initial profile did not match the daemon\n");
        return 1;
    }
    daemon_profile = "";
    daemon_modes = limited_modes;
    update_profiles(group);
    Widget *performance = g_object_get_data(G_OBJECT(group), "performance");
    Widget *balanced = g_object_get_data(G_OBJECT(group), "balanced");
    Widget *perf_row = g_object_get_data(G_OBJECT(performance), "profile-row");
    Widget *balanced_row = g_object_get_data(G_OBJECT(balanced), "profile-row");
    if (!group->visible || !balanced_row->visible || perf_row->visible ||
        !check_state(group, (gboolean[3]){ FALSE, FALSE, FALSE })) {
        fprintf(stderr, "mixed profile hid supported modes or offered an unsupported mode\n");
        return 1;
    }
    daemon_modes = NULL;
    update_profiles(group);
    if (group->visible) {
        fprintf(stderr, "profile group stayed visible without supported modes\n");
        return 1;
    }
    daemon_modes = all_modes;
    daemon_profile = "balanced";
    update_profiles(group);
    if (!group->visible || !perf_row->visible)
        return 1;
    click(group, 2);
    if (call_seen) {
        if (strcmp(call_iface ? call_iface : "", "Power") ||
            strcmp(call_method ? call_method : "", "SetProfile") ||
            strcmp(call_profile ? call_profile : "", "performance")) {
            fprintf(stderr, "selecting performance sent %s.%s(%s)\n", call_iface ? call_iface : "-",
                    call_method ? call_method : "-", call_profile ? call_profile : "-");
            return 1;
        }
        finish_call(FALSE);
    } else if (run_seen) {
        g_free(last_toast);
        last_toast = g_strdup("SetProfile failed");
    } else {
        fprintf(stderr, "selecting a profile did not call Power.SetProfile\n");
        return 1;
    }
    if (!check_state(group, (gboolean[3]){ FALSE, TRUE, FALSE })) {
        fprintf(stderr, "rejected performance change stayed selected\n");
        return 1;
    }
    if (!last_toast || !strstr(last_toast, "SetProfile failed")) {
        fprintf(stderr, "rejection did not show the error toast\n");
        return 1;
    }
    click(group, 0);
    if (!call_seen) {
        fprintf(stderr, "selecting power-saver did not call Power.SetProfile asynchronously\n");
        return 1;
    }
    finish_call(TRUE);
    if (!check_state(group, (gboolean[3]){ TRUE, FALSE, FALSE })) {
        fprintf(stderr, "accepted power-saver change was reverted\n");
        return 1;
    }
    daemon_profile = "power-saver";
    update_profiles(group);
    if (!check_state(group, (gboolean[3]){ TRUE, FALSE, FALSE })) {
        fprintf(stderr, "daemon profile update did not stay selected\n");
        return 1;
    }
    return 0;
}
"""


class PowerProfile(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        probe = subprocess.run(["pkg-config", "--exists", "gio-2.0"])
        if probe.returncode:
            raise unittest.SkipTest("needs the GIO development files")
        source = PAGE.read_text()
        start = source.index("static const char *const profile_titles")
        end = source.index("static const char *const minutes")
        cls.tmp = tempfile.TemporaryDirectory()
        harness = Path(cls.tmp.name) / "power-profile.c"
        cls.binary = Path(cls.tmp.name) / "power-profile"
        harness.write_text(STUBS + source[start:end] + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
                        "-o", str(cls.binary), str(harness), *flags], check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_rejected_profile_returns_to_daemon_selection(self):
        result = subprocess.run([str(self.binary)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
