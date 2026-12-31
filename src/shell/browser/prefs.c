#include "browser.h"
#include <gio/gdesktopappinfo.h>

static const char *const web_types[] = { "x-scheme-handler/http", "x-scheme-handler/https", "text/html", "application/xhtml+xml" };

static gboolean is_ours(GAppInfo *app)
{
    return app && g_strcmp0(g_app_info_get_id(app), "org.andesite.Browser.desktop") == 0;
}

static GAppInfo *default_for(const char *type)
{
    const char *prefix = "x-scheme-handler/";
    return g_str_has_prefix(type, prefix) ? g_app_info_get_default_for_uri_scheme(type + strlen(prefix))
                                          : g_app_info_get_default_for_type(type, FALSE);
}

static gboolean is_default(void)
{
    for (gsize i = 0; i < G_N_ELEMENTS(web_types); i++) {
        g_autoptr(GAppInfo) app = default_for(web_types[i]);
        if (!is_ours(app))
            return FALSE;
    }
    return TRUE;
}

static void on_default(GtkButton *b, GtkWidget *row)
{
    g_autoptr(GDesktopAppInfo) app = g_desktop_app_info_new("org.andesite.Browser.desktop");
    g_autofree char *failure = NULL;
    for (gsize i = 0; app && i < G_N_ELEMENTS(web_types); i++) {
        g_autoptr(GError) error = NULL;
        if (!g_app_info_set_as_default_for_type(G_APP_INFO(app), web_types[i], &error) && !failure)
            failure = g_strdup(error->message);
    }
    if (failure)
        andesite_toast(GTK_WIDGET(b), "%s", failure);
    gtk_widget_set_visible(GTK_WIDGET(b), !is_default());
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), is_default() ? "Links open here" : "Another browser opens links");
}

static void on_engine(AdwComboRow *row, GParamSpec *spec, gpointer data) { pref_set("search", search_engines[adw_combo_row_get_selected(row)].id); }

static void on_switch(AdwSwitchRow *row, GParamSpec *spec, const char *key)
{
    gboolean on = adw_switch_row_get_active(row);
    pref_set(key, on ? "true" : "false");
    if (on && g_str_equal(key, "restore"))
        session_changed();
}

static void on_clear_data(GtkButton *b, gpointer data)
{
    browser_clear_website_data(GTK_WIDGET(b));
}

static void on_clear_sites(GtkButton *b, gpointer data)
{
    store_forget_sites();
    andesite_toast(GTK_WIDGET(b), "All sites have to ask again");
}

static GtkWidget *button_row(const char *title, const char *text, const char *label, GCallback fn)
{
    GtkWidget *row = adw_action_row_new(), *b = gtk_button_new_with_label(label);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
    g_signal_connect(b, "clicked", fn, row);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), b);
    g_object_set_data(G_OBJECT(row), "button", b);
    return row;
}

static GtkWidget *switch_row(const char *title, const char *text, const char *key)
{
    GtkWidget *row = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    adw_switch_row_set_active(ADW_SWITCH_ROW(row), pref_bool(key, TRUE));
    g_signal_connect(row, "notify::active", G_CALLBACK(on_switch), (gpointer)key);
    return row;
}

void prefs_show(BrowserWindow *window)
{
    AdwDialog *dialog = adw_preferences_dialog_new();
    AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
    AdwPreferencesGroup *general = ADW_PREFERENCES_GROUP(adw_preferences_group_new()), *privacy = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(privacy, "Privacy");
    GtkWidget *standard = button_row("Default browser", is_default() ? "Links open here" : "Another browser opens links", "Make default", G_CALLBACK(on_default));
    gtk_widget_set_visible(g_object_get_data(G_OBJECT(standard), "button"), !is_default());
    adw_preferences_group_add(general, standard);

    GtkWidget *engine = adw_combo_row_new();
    g_autoptr(GtkStringList) names = gtk_string_list_new(NULL);
    g_autofree char *chosen = pref_get("search", search_engines[0].id);
    guint at = 0;
    for (guint i = 0; search_engines[i].id; i++) {
        gtk_string_list_append(names, search_engines[i].name);
        if (g_str_equal(search_engines[i].id, chosen))
            at = i;
    }
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(engine), "Search with");
    adw_combo_row_set_model(ADW_COMBO_ROW(engine), G_LIST_MODEL(names));
    adw_combo_row_set_selected(ADW_COMBO_ROW(engine), at);
    g_signal_connect(engine, "notify::selected", G_CALLBACK(on_engine), NULL);
    adw_preferences_group_add(general, engine);
    adw_preferences_group_add(general, switch_row("Open the last tabs again", "Turning this off removes the saved list of tabs", "restore"));

    adw_preferences_group_add(privacy, switch_row("Block ads and trackers", "Turn it off for a single site from the lock in the address bar", "block"));
    adw_preferences_group_add(privacy, button_row("Cookies and site data", "Signs you out of all sites", "Clear", G_CALLBACK(on_clear_data)));
    adw_preferences_group_add(privacy, button_row("Site permissions", "Camera, microphone, location, notifications, clipboard, screen sharing, zoom", "Forget", G_CALLBACK(on_clear_sites)));
    adw_preferences_page_add(page, general);
    adw_preferences_page_add(page, privacy);
    adw_preferences_dialog_add(ADW_PREFERENCES_DIALOG(dialog), page);
    adw_dialog_set_title(dialog, "Browser settings");
    adw_dialog_present(dialog, GTK_WIDGET(window));
}
