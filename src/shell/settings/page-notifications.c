#include "settings.h"
#include <gio/gdesktopappinfo.h>

static gboolean muted(const char *id)
{
    g_auto(GStrv) list = g_settings_get_strv(andesite_settings(), "muted-apps");
    return g_strv_contains((const char *const *)list, id);
}

static void on_app(GtkWidget *row, GParamSpec *pspec, const char *id)
{
    gboolean on = adw_switch_row_get_active(ADW_SWITCH_ROW(row));
    if (on != muted(id))
        return;
    g_auto(GStrv) list = g_settings_get_strv(andesite_settings(), "muted-apps");
    g_autoptr(GStrvBuilder) builder = g_strv_builder_new();
    for (int i = 0; list[i]; i++)
        if (!g_str_equal(list[i], id))
            g_strv_builder_add(builder, list[i]);
    if (!on)
        g_strv_builder_add(builder, id);
    g_auto(GStrv) result = g_strv_builder_end(builder);
    g_settings_set_strv(andesite_settings(), "muted-apps", (const char *const *)result);
}

static int by_name(gconstpointer a, gconstpointer b)
{
    return g_utf8_collate(g_app_info_get_display_name((GAppInfo *)a), g_app_info_get_display_name((GAppInfo *)b));
}

GtkWidget *page_notifications_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *general = group_new(page, NULL, NULL);
    row_switch(general, "Do not disturb", "Collect notifications quietly; urgent ones still appear", "do-not-disturb");
    row_switch(general, "Sounds", NULL, "sounds");
    row_switch(general, "Show on the lock screen", "Only the name of the app, never the text", "lock-screen-notifications");

    AdwPreferencesGroup *apps = group_new(page, "Apps", NULL);
    GList *all = g_list_sort(g_app_info_get_all(), by_name);
    for (GList *l = all; l; l = l->next) {
        const char *id = g_app_info_get_id(l->data);
        if (!id || !g_app_info_should_show(l->data))
            continue;
        GtkWidget *row = adw_switch_row_new(), *icon = gtk_image_new_from_gicon(g_app_info_get_icon(l->data));
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), g_app_info_get_display_name(l->data));
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), icon);
        adw_switch_row_set_active(ADW_SWITCH_ROW(row), !muted(id));
        g_signal_connect_data(row, "notify::active", G_CALLBACK(on_app), g_strdup(id), (GClosureNotify)(void (*)(void))g_free, 0);
        adw_preferences_group_add(apps, row);
    }
    g_list_free_full(all, g_object_unref);
    return GTK_WIDGET(page);
}
