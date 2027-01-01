#include "settings.h"

static void update_battery(gpointer data)
{
    GtkWidget *row = data;
    double percent = andesite_get_double("Power", "BatteryPercent", 0);
    g_autofree char *state = andesite_get_string("Power", "BatteryState", "unknown");
    gint64 left = andesite_get_int("Power", "SecondsLeft", 0);
    g_autofree char *time = andesite_format_duration(left);
    g_autofree char *title = g_strdup_printf("%.0f %%", percent);
    g_autofree char *text =
        g_str_equal(state, "full") ? g_strdup("Fully charged") :
        g_str_equal(state, "charging") ? (left ? g_strdup_printf("Charging, full in %s", time) : g_strdup("Charging")) :
        left ? g_strdup_printf("About %s left", time) : g_strdup("On battery");
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    gtk_image_set_from_icon_name(g_object_get_data(G_OBJECT(row), "icon"), andesite_battery_icon(percent, state));
    gtk_level_bar_set_value(g_object_get_data(G_OBJECT(row), "bar"), percent / 100);
    gtk_widget_set_visible(row, andesite_get_bool("Power", "BatteryPresent", FALSE));
}

static const char *const profile_titles[][3] = {
    { "power-saver", "Save power", "Slower, quieter, longer on battery" },
    { "balanced", "Balanced", "Fast when needed" },
    { "performance", "Performance", "Always fast, uses more power" },
};

static void update_profiles(gpointer data)
{
    GtkWidget *group = data;
    g_autofree char *now = andesite_get_string("Power", "Profile", "");
    GDBusProxy *proxy = andesite_system("Power");
    g_autoptr(GVariant) modes = proxy ? g_dbus_proxy_get_cached_property(proxy, "Profiles") : NULL;
    g_auto(GStrv) available = modes && g_variant_is_of_type(modes, G_VARIANT_TYPE_STRING_ARRAY)
        ? g_variant_dup_strv(modes, NULL) : NULL;
    gboolean any = FALSE;
    for (guint i = 0; i < G_N_ELEMENTS(profile_titles); i++) {
        GtkWidget *check = g_object_get_data(G_OBJECT(group), profile_titles[i][0]);
        GtkWidget *row = g_object_get_data(G_OBJECT(check), "profile-row");
        gboolean offered = available && g_strv_contains((const char *const *)available, profile_titles[i][0]);
        gtk_check_button_set_active(GTK_CHECK_BUTTON(check), offered && g_str_equal(now, profile_titles[i][0]));
        gtk_widget_set_visible(row, offered);
        any |= offered;
    }
    /* A mixed or firmware-default CPU preference has no selected radio
     * button; the modes that can be chosen still need to stay visible. */
    gtk_widget_set_visible(group, any);
}

static void on_profile_called(GObject *source, GAsyncResult *result, gpointer data)
{
    GWeakRef *weak = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autoptr(GObject) group = g_weak_ref_get(weak);
    if (!reply) {
        g_autofree char *text = andesite_error_text(error);
        if (text && group)
            andesite_toast((GtkWidget *)group, "%s", text);
        else if (text)
            g_message("%s", text);
        if (group)
            update_profiles(group);
    }
    g_weak_ref_clear(weak);
    g_free(weak);
}

static void toggle_profile(gpointer data)
{
    GtkCheckButton *check = data;
    const char *nick = g_object_get_data(G_OBJECT(check), "profile-nick");
    g_autofree char *now = andesite_get_string("Power", "Profile", "");
    if (!gtk_check_button_get_active(check) || g_str_equal(now, nick))
        return;
    GtkWidget *group = g_object_get_data(G_OBJECT(check), "profile-group");
    if (!group)
        return;
    GWeakRef *weak = g_new0(GWeakRef, 1);
    g_weak_ref_init(weak, G_OBJECT(group));
    andesite_call("Power", "SetProfile", g_variant_new("(s)", nick), NULL, NULL, on_profile_called, weak);
}

static void on_profile(GtkCheckButton *check, const char *nick)
{
    andesite_when_ready("Power", check, toggle_profile, check, NULL);
}

static const char *const minutes[] = { "1", "3", "5", "10", "15", "30", "60", "0", NULL };
static const char *const minute_titles[] = { "1 minute", "3 minutes", "5 minutes", "10 minutes", "15 minutes", "30 minutes", "1 hour", "Never", NULL };
static const char *const sleeps[] = { "10", "20", "30", "60", "120", "0", NULL };
static const char *const sleep_titles[] = { "10 minutes", "20 minutes", "30 minutes", "1 hour", "2 hours", "Never", NULL };

GtkWidget *page_power_new(void)
{
    AdwPreferencesPage *page = page_new();

    AdwPreferencesGroup *battery = group_new(page, NULL, NULL);
    GtkWidget *row = adw_action_row_new(), *icon = gtk_image_new(), *bar = gtk_level_bar_new();
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
    gtk_widget_set_size_request(bar, 220, 8);
    gtk_widget_set_valign(bar, GTK_ALIGN_CENTER);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), icon);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), bar);
    g_object_set_data(G_OBJECT(row), "icon", icon);
    g_object_set_data(G_OBJECT(row), "bar", bar);
    adw_preferences_group_add(battery, row);
    andesite_watch("Power", row, update_battery, row);

    AdwPreferencesGroup *mode = group_new(page, "Power mode", NULL);
    GtkWidget *first = NULL;
    for (guint i = 0; i < G_N_ELEMENTS(profile_titles); i++) {
        GtkWidget *r = adw_action_row_new(), *check = gtk_check_button_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), profile_titles[i][1]);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(r), profile_titles[i][2]);
        gtk_check_button_set_group(GTK_CHECK_BUTTON(check), first ? GTK_CHECK_BUTTON(first) : NULL);
        first = first ? first : check;
        adw_action_row_add_prefix(ADW_ACTION_ROW(r), check);
        adw_action_row_set_activatable_widget(ADW_ACTION_ROW(r), check);
        g_object_set_data(G_OBJECT(mode), profile_titles[i][0], check);
        g_object_set_data(G_OBJECT(check), "profile-nick", (gpointer)profile_titles[i][0]);
        g_object_set_data(G_OBJECT(check), "profile-group", mode);
        g_object_set_data(G_OBJECT(check), "profile-row", r);
        g_signal_connect(check, "toggled", G_CALLBACK(on_profile), (gpointer)profile_titles[i][0]);
        adw_preferences_group_add(mode, r);
    }
    andesite_watch("Power", mode, update_profiles, mode);

    AdwPreferencesGroup *idle = group_new(page, "When nobody is there", NULL);
    row_choice(idle, "Turn off the screen after", NULL, "screen-off-after", minutes, minute_titles);
    row_choice(idle, "Lock the screen after", NULL, "lock-after", minutes, minute_titles);
    row_choice(idle, "Sleep on battery after", NULL, "suspend-after-battery", sleeps, sleep_titles);
    row_choice(idle, "Sleep when plugged in after", NULL, "suspend-after-ac", sleeps, sleep_titles);

    AdwPreferencesGroup *buttons = group_new(page, NULL, NULL);
    row_choice(buttons, "Power button", NULL, "power-button", (const char *[]){ "ask", "suspend", "power-off", "nothing", NULL },
               (const char *[]){ "Ask what to do", "Sleep", "Turn off", "Do nothing", NULL });
    return GTK_WIDGET(page);
}
