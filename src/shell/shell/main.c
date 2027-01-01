/* andesite-shell: start-up and the org.andesite.Shell1 interface. */
#include "shell.h"
#include "shell-dbus.h"
#include <math.h>

static AdwApplication *app;
static AshShell1 *skeleton;
static GDBusConnection *bus;

GtkApplication *shell_app(void) { return GTK_APPLICATION(app); }
GDBusConnection *shell_bus(void) { return bus; }

void shell_set_locked(gboolean locked) { ash_shell1_set_locked(skeleton, locked); }

/* --- Shell1 --------------------------------------------------------------- */

#define SIMPLE(name, action) \
    static gboolean on_##name(AshShell1 *s, GDBusMethodInvocation *call, gpointer data) \
    { action; ash_shell1_complete_##name(s, call); return TRUE; }

SIMPLE(toggle_start, start_toggle(NULL))
SIMPLE(toggle_search, start_search(NULL))
SIMPLE(toggle_quick_settings, quick_toggle(NULL))
SIMPLE(toggle_notifications, center_toggle(NULL))
SIMPLE(show_run, start_run())
SIMPLE(show_power_menu, power_menu())
SIMPLE(show_desktop, windows_show_desktop())
SIMPLE(lock, lock_screen())
SIMPLE(log_out, power_ask(POWER_LOG_OUT))

static void granted(gboolean ok, gpointer data) { ash_shell1_complete_authenticate(skeleton, data, ok); }

typedef struct { GDBusMethodInvocation *call; char *name, *reason; } AuthCall;

/* The name and icon come from the program file of the caller, not from what it says. */
static void on_caller_pid(GObject *source, GAsyncResult *result, gpointer data)
{
    AuthCall *a = data;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, NULL);
    g_autofree char *program = NULL;
    GIcon *icon = NULL;
    guint pid = 0;
    if (reply) {
        g_variant_get(reply, "(u)", &pid);
        g_autofree char *link = g_strdup_printf("/proc/%u/exe", pid);
        g_autofree char *exe = g_file_read_link(link, NULL);
        g_autofree char *base = exe ? g_path_get_basename(exe) : NULL;
        GDesktopAppInfo *info = apps_for_window(base);
        program = info ? g_strdup(g_app_info_get_display_name(G_APP_INFO(info))) : g_steal_pointer(&base);
        icon = info ? g_app_info_get_icon(G_APP_INFO(info)) : NULL;
    }
    auth_ask(a->name, program, icon, a->reason, granted, a->call);
    g_free(a->name);
    g_free(a->reason);
    g_free(a);
}

static gboolean on_authenticate(AshShell1 *s, GDBusMethodInvocation *call, const char *name, const char *reason, gpointer data)
{
    if (!g_dbus_is_unique_name(name) || !*reason || strlen(reason) > 300 || !g_utf8_validate(reason, -1, NULL)) {
        g_dbus_method_invocation_return_error(call, G_DBUS_ERROR, G_DBUS_ERROR_INVALID_ARGS, "A bus name and a reason are needed");
        return TRUE;
    }
    AuthCall *a = g_new0(AuthCall, 1);
    *a = (AuthCall){ call, g_strdup(name), g_strdup(reason) };
    g_dbus_connection_call(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "GetConnectionUnixProcessID",
                           g_variant_new("(s)", g_dbus_method_invocation_get_sender(call)), G_VARIANT_TYPE("(u)"),
                           G_DBUS_CALL_FLAGS_NONE, 5000, NULL, on_caller_pid, a);
    return TRUE;
}

static gboolean on_show_osd(AshShell1 *s, GDBusMethodInvocation *call, const char *kind, double value, gpointer data)
{
    osd_show(kind, value, NULL);
    ash_shell1_complete_show_osd(s, call);
    return TRUE;
}

static gboolean on_adjust_volume(AshShell1 *s, GDBusMethodInvocation *call, double delta, gpointer data)
{
    AndesiteAudio *audio = andesite_audio_get();
    AndesiteAudioNode out;
    if (!andesite_audio_get_default(audio, ANDESITE_AUDIO_OUTPUT, &out)) {
        osd_show("mute", 0, "No sound output");
    } else if (delta == 0) {
        andesite_audio_set_muted(audio, out.id, !out.muted);
        osd_show(out.muted ? "volume" : "mute", out.volume, NULL);
    } else {
        double v = CLAMP(round((out.volume + delta) * 100) / 100, 0, 1);
        if (out.muted && delta > 0)
            andesite_audio_set_muted(audio, out.id, FALSE);
        andesite_audio_set_volume(audio, out.id, v);
        osd_show("volume", v, NULL);
    }
    ash_shell1_complete_adjust_volume(s, call);
    return TRUE;
}

static void adjust_brightness(gpointer data)
{
    double delta = *(double *)data;
    if (andesite_get_bool("Backlight", "Available", FALSE)) {
        double v = CLAMP(andesite_get_double("Backlight", "Brightness", 1) + delta, 0.05, 1);
        andesite_call("Backlight", "SetBrightness", g_variant_new("(d)", v), NULL, NULL, NULL, NULL);
        osd_show("brightness", v, NULL);
    }
}

static gboolean on_adjust_brightness(AshShell1 *s, GDBusMethodInvocation *call, double amount, gpointer data)
{
    double *delta = g_new(double, 1);
    *delta = amount;
    ash_shell1_complete_adjust_brightness(s, call);
    andesite_when_ready("Backlight", shell_app(), adjust_brightness, delta, g_free);
    return TRUE;
}

static void on_shot(const char *path, gpointer call) { ash_shell1_complete_screenshot(skeleton, call, path ? path : ""); }

static gboolean on_screenshot(AshShell1 *s, GDBusMethodInvocation *call, const char *mode, gpointer data)
{
    screenshot_take(mode, on_shot, call);
    return TRUE;
}

static gboolean on_pin_app(AshShell1 *s, GDBusMethodInvocation *call, const char *id, gboolean pinned, gpointer data)
{
    apps_set_pinned("taskbar-pins", id, pinned);
    ash_shell1_complete_pin_app(s, call);
    return TRUE;
}

static void export(void)
{
    g_autoptr(GError) error = NULL;
    skeleton = ash_shell1_skeleton_new();
    g_signal_connect(skeleton, "handle-toggle-start", G_CALLBACK(on_toggle_start), NULL);
    g_signal_connect(skeleton, "handle-toggle-search", G_CALLBACK(on_toggle_search), NULL);
    g_signal_connect(skeleton, "handle-toggle-quick-settings", G_CALLBACK(on_toggle_quick_settings), NULL);
    g_signal_connect(skeleton, "handle-toggle-notifications", G_CALLBACK(on_toggle_notifications), NULL);
    g_signal_connect(skeleton, "handle-show-run", G_CALLBACK(on_show_run), NULL);
    g_signal_connect(skeleton, "handle-show-power-menu", G_CALLBACK(on_show_power_menu), NULL);
    g_signal_connect(skeleton, "handle-show-desktop", G_CALLBACK(on_show_desktop), NULL);
    g_signal_connect(skeleton, "handle-lock", G_CALLBACK(on_lock), NULL);
    g_signal_connect(skeleton, "handle-log-out", G_CALLBACK(on_log_out), NULL);
    g_signal_connect(skeleton, "handle-authenticate", G_CALLBACK(on_authenticate), NULL);
    g_signal_connect(skeleton, "handle-show-osd", G_CALLBACK(on_show_osd), NULL);
    g_signal_connect(skeleton, "handle-adjust-volume", G_CALLBACK(on_adjust_volume), NULL);
    g_signal_connect(skeleton, "handle-adjust-brightness", G_CALLBACK(on_adjust_brightness), NULL);
    g_signal_connect(skeleton, "handle-screenshot", G_CALLBACK(on_screenshot), NULL);
    g_signal_connect(skeleton, "handle-pin-app", G_CALLBACK(on_pin_app), NULL);
    g_settings_bind(andesite_settings(), "do-not-disturb", skeleton, "do-not-disturb", G_SETTINGS_BIND_DEFAULT);
    if (!g_dbus_interface_skeleton_export(G_DBUS_INTERFACE_SKELETON(skeleton), bus, "/org/andesite/Shell1", &error))
        g_error("%s", error->message);
}

/* --- Start-up ------------------------------------------------------------- */

static void on_startup(GApplication *a, gpointer data)
{
    if (!gtk_layer_is_supported())
        g_error("this compositor has no layer shell; andesite-shell runs in labwc, started by andesite-session");
    g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/org/andesite/shell/shell.css");
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    bus = g_application_get_dbus_connection(a);
    g_application_hold(a);
    wl_init();
    notify_init();
    export();
    desktop_init();
    start_init();
    quick_init();
    center_init();
    taskbar_init();
    menubar_init();
    lock_init();
    idle_init();
    watch_init();
}

static void on_activate(GApplication *a, gpointer data) {}

int main(int argc, char **argv)
{
    app = andesite_application_new("org.andesite.Shell1", G_APPLICATION_DEFAULT_FLAGS);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    return g_application_run(G_APPLICATION(app), argc, argv);
}
