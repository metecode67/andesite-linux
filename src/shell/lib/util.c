#include "private.h"
#include <gio/gdesktopappinfo.h>

const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *s = NULL;
    /* "&s" borrows from the dictionary's own data. */
    return g_variant_lookup(dict, key, "&s", &s) ? s : "";
}

gboolean andesite_dict_bool(GVariant *dict, const char *key)
{
    gboolean b = FALSE;
    g_variant_lookup(dict, key, "b", &b);
    return b;
}

guint64 andesite_dict_uint(GVariant *dict, const char *key)
{
    g_autoptr(GVariant) v = g_variant_lookup_value(dict, key, NULL);
    if (!v)
        return 0;
    switch (g_variant_classify(v)) {
    case G_VARIANT_CLASS_BYTE:   return g_variant_get_byte(v);
    case G_VARIANT_CLASS_UINT16: return g_variant_get_uint16(v);
    case G_VARIANT_CLASS_UINT32: return g_variant_get_uint32(v);
    case G_VARIANT_CLASS_UINT64: return g_variant_get_uint64(v);
    case G_VARIANT_CLASS_INT16:  return MAX(0, g_variant_get_int16(v));
    case G_VARIANT_CLASS_INT32:  return MAX(0, g_variant_get_int32(v));
    case G_VARIANT_CLASS_INT64:  return MAX(0, g_variant_get_int64(v));
    default: return 0;
    }
}

char **andesite_dict_strv(GVariant *dict, const char *key)
{
    char **strv = NULL;
    return g_variant_lookup(dict, key, "^as", &strv) ? strv : g_new0(char *, 1);
}

typedef struct {
    char *method;
    GVariant *params;
} ShellCall;

static void on_shell_bus(GDBusConnection *bus, gpointer data)
{
    ShellCall *c = data;
    if (bus)
        g_dbus_connection_call(bus, SHELL_NAME, SHELL_PATH, SHELL_NAME, c->method, c->params, NULL,
                               G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
    g_clear_pointer(&c->params, g_variant_unref);
    g_free(c->method);
    g_free(c);
}

void andesite_shell_call(const char *method, GVariant *params)
{
    ShellCall *c = g_new0(ShellCall, 1);
    c->method = g_strdup(method);
    c->params = params ? g_variant_ref_sink(params) : NULL;
    andesite_session_bus_async(on_shell_bus, c);
}

gboolean andesite_launch(const char *desktop_id, const char *uri)
{
    g_autoptr(GDesktopAppInfo) info = g_desktop_app_info_new(desktop_id);
    g_autoptr(GError) error = NULL;
    if (!info) {
        g_message("%s is not installed", desktop_id);
        return FALSE;
    }
    g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context(gdk_display_get_default());
    g_autoptr(GList) uris = uri ? g_list_append(NULL, (gpointer)uri) : NULL;
    if (!g_app_info_launch_uris(G_APP_INFO(info), uris, G_APP_LAUNCH_CONTEXT(context), &error)) {
        g_message("%s: %s", desktop_id, error->message);
        return FALSE;
    }
    return TRUE;
}

void andesite_open_settings(const char *page)
{
    g_autofree char *uri = g_strconcat("andesite-settings:", page ? page : "", NULL);
    andesite_launch("org.andesite.Settings.desktop", uri);
}

void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    g_autofree char *text = g_strdup_vprintf(format, args);
    va_end(args);

    GtkWidget *overlay = widget ? gtk_widget_get_ancestor(widget, ADW_TYPE_TOAST_OVERLAY) : NULL;
    if (!overlay) {
        g_message("%s", text);
        return;
    }
    AdwToast *toast = adw_toast_new("");
    adw_toast_set_use_markup(toast, FALSE);
    adw_toast_set_title(toast, text);
    adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(overlay), toast);
}

void andesite_label(gpointer widget, const char *text)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_LABEL, text, -1);
}

void andesite_describe(gpointer widget, const char *text)
{
    gtk_accessible_update_property(GTK_ACCESSIBLE(widget), GTK_ACCESSIBLE_PROPERTY_DESCRIPTION, text, -1);
}

void andesite_say(gpointer widget, const char *text)
{
    /* Without an accessibility bus GTK has a context for tests, and before our patch announcing with it crashed. */
    g_autoptr(GtkATContext) context = gtk_accessible_get_at_context(GTK_ACCESSIBLE(widget));
    if (text && *text && gtk_widget_get_mapped(widget) && context && !g_str_equal(G_OBJECT_TYPE_NAME(context), "GtkTestATContext"))
        gtk_accessible_announce(GTK_ACCESSIBLE(widget), text, GTK_ACCESSIBLE_ANNOUNCEMENT_PRIORITY_MEDIUM);
}

GtkWidget *andesite_option_new(const char *label)
{
    GtkWidget *b = g_object_new(GTK_TYPE_BUTTON, "accessible-role", GTK_ACCESSIBLE_ROLE_RADIO, NULL);
    andesite_label(b, label);
    andesite_option_mark(b, FALSE, NULL);
    return b;
}

void andesite_option_mark(GtkWidget *option, gboolean chosen, GtkWidget *look)
{
    if (chosen) gtk_widget_add_css_class(look ? look : option, "selected");
    else gtk_widget_remove_css_class(look ? look : option, "selected");
    gtk_accessible_update_state(GTK_ACCESSIBLE(option), GTK_ACCESSIBLE_STATE_CHECKED,
                                chosen ? GTK_ACCESSIBLE_TRISTATE_TRUE : GTK_ACCESSIBLE_TRISTATE_FALSE, -1);
}

const char *andesite_wifi_icon(guint strength, gboolean secured)
{
    static const char *const open[] = { "network-wireless-signal-none-symbolic", "network-wireless-signal-weak-symbolic",
        "network-wireless-signal-ok-symbolic", "network-wireless-signal-good-symbolic", "network-wireless-signal-excellent-symbolic" };
    return open[strength >= 80 ? 4 : strength >= 55 ? 3 : strength >= 30 ? 2 : strength >= 5 ? 1 : 0];
}

const char *andesite_battery_icon(double percent, const char *state)
{
    static char name[64];
    int level = CLAMP((int)(percent / 10 + 0.5) * 10, 0, 100);
    if (g_strcmp0(state, "full") == 0 || (g_strcmp0(state, "charging") == 0 && level == 100))
        return "battery-level-100-charged-symbolic";
    g_snprintf(name, sizeof name, "battery-level-%d%s-symbolic", level, g_strcmp0(state, "charging") == 0 ? "-charging" : "");
    return name;
}

const char *andesite_volume_icon(double volume, gboolean muted)
{
    return muted || volume <= 0 ? "audio-volume-muted-symbolic" : volume < 0.34 ? "audio-volume-low-symbolic"
         : volume < 0.67 ? "audio-volume-medium-symbolic" : "audio-volume-high-symbolic";
}

char *andesite_format_duration(gint64 seconds)
{
    gint64 minutes = MAX(seconds, 0) / 60, hours = minutes / 60;
    if (hours >= 48)
        return g_strdup_printf("%" G_GINT64_FORMAT " days", hours / 24);
    if (hours && minutes % 60)
        return g_strdup_printf("%" G_GINT64_FORMAT " h %" G_GINT64_FORMAT " min", hours, minutes % 60);
    if (hours)
        return g_strdup_printf("%" G_GINT64_FORMAT " h", hours);
    return g_strdup_printf("%" G_GINT64_FORMAT " min", minutes);
}
