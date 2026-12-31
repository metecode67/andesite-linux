/* Notifications about the machine itself: battery, updates, drives. */
#include "shell.h"

/* --- Battery -------------------------------------------------------------- */

static void on_battery_action(const char *action, gpointer data) { andesite_open_settings("power"); }

static void update_battery(gpointer data)
{
    static int warned; /* 0, 15 or 5 */
    double percent = andesite_get_double("Power", "BatteryPercent", 100);
    g_autofree char *state = andesite_get_string("Power", "BatteryState", "unknown");
    if (!andesite_get_bool("Power", "BatteryPresent", FALSE) || !g_str_equal(state, "discharging") || percent > 20) {
        warned = 0;
        return;
    }
    int level = percent <= 5 ? 5 : percent <= 15 ? 15 : 0;
    if (!level || (warned && level >= warned))
        return;
    warned = level;
    gint64 left = andesite_get_int("Power", "SecondsLeft", 0);
    g_autofree char *time = left > 0 ? andesite_format_duration(left) : NULL;
    g_autofree char *title = g_strdup_printf("%.0f%% battery left", percent);
    g_autofree char *body = time ? g_strdup_printf("About %s. Connect the charger soon.", time) : g_strdup("Connect the charger soon.");
    static const char *const actions[] = { "settings", "Power settings", NULL };
    notify_send("battery", "battery-caution-symbolic", title, body, actions, level == 5, on_battery_action, NULL, NULL);
}

/* --- Updates -------------------------------------------------------------- */

static void on_update_action(const char *action, gpointer data)
{
    if (g_str_equal(action, "restart"))
        andesite_call("Power", "Reboot", NULL, NULL, NULL, NULL, NULL);
    else if (!g_str_equal(action, "later"))
        andesite_launch("org.andesite.Software.desktop", "andesite-software:updates");
}

static void update_packages(gpointer data)
{
    static gint64 told;
    static gboolean told_reboot;
    if (andesite_get_bool("Packages", "Busy", FALSE))
        return; /* what changes during a job is reported when the job ends */
    gint64 updates = andesite_get_int("Packages", "Updates", 0);
    gboolean reboot = andesite_get_bool("Packages", "RebootNeeded", FALSE);
    if (updates > told) {
        static const char *const actions[] = { "show", "Show", "later", "Later", NULL };
        g_autofree char *title = updates == 1 ? g_strdup("One update is available") : g_strdup_printf("%d updates are available", (int)updates);
        notify_send("updates", "org.andesite.Software", title, "Software can install them now.", actions, FALSE, on_update_action, NULL, NULL);
    }
    told = updates;
    if (reboot && !told_reboot) {
        static const char *const actions[] = { "restart", "Restart", "later", "Later", NULL };
        notify_send("reboot", "system-reboot-symbolic", "Restart to finish updating", "The new version is used after the next start.",
                    actions, FALSE, on_update_action, NULL, NULL);
    }
    told_reboot = reboot;
}

/* --- Drives --------------------------------------------------------------- */

static void open_folder(const char *path)
{
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autofree char *uri = g_file_get_uri(file);
    andesite_launch("org.andesite.Files.desktop", uri);
}

static void on_ejected(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = reply ? NULL : andesite_error_text(error);
    if (reply)
        notify_send("drive", "media-eject-symbolic", "You can unplug the drive now", NULL, NULL, FALSE, NULL, NULL, NULL);
    else if (text)
        notify_send("drive", "dialog-error-symbolic", "The drive is still in use", text, NULL, FALSE, NULL, NULL, NULL);
}

static void on_mounted(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = reply ? NULL : andesite_error_text(error);
    const char *path;
    if (reply) {
        g_variant_get(reply, "(&s)", &path);
        open_folder(path);
    } else if (text) {
        notify_send("drive", "dialog-error-symbolic", "The drive cannot be opened", text, NULL, FALSE, NULL, NULL, NULL);
    }
}

static void on_drive_action(const char *action, gpointer device)
{
    gboolean eject = g_str_equal(action, "eject");
    andesite_call("Storage", eject ? "Eject" : "Mount", g_variant_new("(s)", device), NULL, NULL, eject ? on_ejected : on_mounted, NULL);
}

static void on_volume_added(GVariant *params, gpointer data)
{
    static const char *const actions[] = { "default", "Open", "open", "Open in Files", "eject", "Eject", NULL };
    g_autoptr(GVariant) v = g_variant_get_child_value(params, 0);
    if (!andesite_dict_bool(v, "removable") || andesite_dict_bool(v, "system"))
        return;
    const char *label = andesite_dict_string(v, "label"), *drive = andesite_dict_string(v, "drive");
    g_autofree char *size = g_format_size(andesite_dict_uint(v, "size"));
    notify_send("drive", "drive-removable-media-symbolic", *label ? label : *drive ? drive : "New drive", size, actions, FALSE,
                on_drive_action, g_strdup(andesite_dict_string(v, "device")), g_free);
}

void watch_init(void)
{
    andesite_watch("Power", shell_app(), update_battery, NULL);
    andesite_watch("Packages", shell_app(), update_packages, NULL);
    andesite_on_signal("Storage", "VolumeAdded", shell_app(), on_volume_added, NULL);
}
