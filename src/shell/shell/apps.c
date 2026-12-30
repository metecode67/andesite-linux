/* Installed programs: list, matching with windows, pins, launching, context menu. */
#include "shell.h"

static GPtrArray *apps;
static Watchers watchers;

static int by_name(gconstpointer a, gconstpointer b)
{
    g_autofree char *x = g_utf8_casefold(g_app_info_get_display_name(*(GAppInfo **)a), -1);
    g_autofree char *y = g_utf8_casefold(g_app_info_get_display_name(*(GAppInfo **)b), -1);
    return g_utf8_collate(x, y);
}

static void load(void)
{
    g_clear_pointer(&apps, g_ptr_array_unref);
    apps = g_ptr_array_new_with_free_func(g_object_unref);
    GList *all = g_app_info_get_all();
    for (GList *l = all; l; l = l->next)
        if (G_IS_DESKTOP_APP_INFO(l->data) && g_app_info_should_show(l->data))
            g_ptr_array_add(apps, g_object_ref(l->data));
    g_list_free_full(all, g_object_unref);
    g_ptr_array_sort(apps, by_name);
}

static void on_changed(GAppInfoMonitor *m, gpointer data)
{
    load();
    watchers_notify(&watchers);
}

GPtrArray *apps_all(void)
{
    if (!apps) {
        g_signal_connect(g_app_info_monitor_get(), "changed", G_CALLBACK(on_changed), NULL);
        load();
    }
    return apps;
}

GDesktopAppInfo *apps_get(const char *id)
{
    apps_all();
    for (guint i = 0; i < apps->len; i++)
        if (g_strcmp0(g_app_info_get_id(apps->pdata[i]), id) == 0)
            return apps->pdata[i];
    /* "The browser" is whatever opens links, when ours is not installed. */
    if (g_strcmp0(id, "org.andesite.Browser.desktop") == 0) {
        g_autoptr(GAppInfo) other = g_app_info_get_default_for_uri_scheme("https");
        for (guint i = 0; other && i < apps->len; i++)
            if (g_strcmp0(g_app_info_get_id(apps->pdata[i]), g_app_info_get_id(other)) == 0)
                return apps->pdata[i];
    }
    return NULL;
}

GDesktopAppInfo *apps_for_window(const char *app_id)
{
    if (!app_id || !*app_id)
        return NULL;
    g_autofree char *exact = g_strconcat(app_id, ".desktop", NULL);
    GDesktopAppInfo *found = apps_get(exact);
    if (found)
        return found;
    /* Apps that do not appear in Start, such as the welcome window, have a name and an icon too. */
    static GHashTable *hidden;
    if (!hidden)
        hidden = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
    if (!(found = g_hash_table_lookup(hidden, exact)) && (found = g_desktop_app_info_new(exact)))
        g_hash_table_insert(hidden, g_strdup(exact), found);
    if (found)
        return found;
    for (guint i = 0; i < apps->len; i++) {
        GDesktopAppInfo *a = apps->pdata[i];
        const char *class = g_desktop_app_info_get_startup_wm_class(a);
        if (class && g_ascii_strcasecmp(class, app_id) == 0)
            return a;
    }
    for (guint i = 0; i < apps->len; i++) {
        const char *id = g_app_info_get_id(apps->pdata[i]);
        const char *exe = g_app_info_get_executable(apps->pdata[i]);
        g_autofree char *base = exe ? g_path_get_basename(exe) : NULL;
        if ((id && g_ascii_strcasecmp(id, exact) == 0) || (base && g_ascii_strcasecmp(base, app_id) == 0))
            return apps->pdata[i];
    }
    return NULL;
}

void apps_watch(gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    apps_all();
    watchers_add(&watchers, lifetime, fn, data);
}

void apps_launch(GDesktopAppInfo *app, const char *action)
{
    g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context(gdk_display_get_default());
    g_autoptr(GError) error = NULL;
    panels_close_all();
    if (action)
        g_desktop_app_info_launch_action(app, action, G_APP_LAUNCH_CONTEXT(context));
    else if (!g_app_info_launch(G_APP_INFO(app), NULL, G_APP_LAUNCH_CONTEXT(context), &error)) {
        g_autofree char *title = g_strdup_printf("%s did not start", g_app_info_get_display_name(G_APP_INFO(app)));
        notify_send("launch", "dialog-error-symbolic", title, error->message, NULL, FALSE, NULL, NULL, NULL);
    }
}

void apps_set_image(GtkImage *image, GDesktopAppInfo *app)
{
    GIcon *icon = app ? g_app_info_get_icon(G_APP_INFO(app)) : NULL;
    GtkIconTheme *theme = gtk_icon_theme_get_for_display(gdk_display_get_default());
    if (icon && gtk_icon_theme_has_gicon(theme, icon))
        gtk_image_set_from_gicon(image, icon);
    else if (icon && G_IS_FILE_ICON(icon))
        gtk_image_set_from_gicon(image, icon);
    else
        gtk_image_set_from_icon_name(image, "application-x-executable");
}

/* --- Pins ----------------------------------------------------------------- */

gboolean apps_is_pinned(const char *key, const char *id)
{
    g_auto(GStrv) pins = g_settings_get_strv(andesite_settings(), key);
    return g_strv_contains((const char *const *)pins, id);
}

void apps_set_pinned(const char *key, const char *id, gboolean pinned)
{
    g_auto(GStrv) pins = g_settings_get_strv(andesite_settings(), key);
    g_autoptr(GStrvBuilder) next = g_strv_builder_new();
    if (g_strv_contains((const char *const *)pins, id) == pinned)
        return;
    for (char **p = pins; *p; p++)
        if (!g_str_equal(*p, id))
            g_strv_builder_add(next, *p);
    if (pinned)
        g_strv_builder_add(next, id);
    g_auto(GStrv) out = g_strv_builder_end(next);
    g_settings_set_strv(andesite_settings(), key, (const char *const *)out);
}

/* --- Context menu --------------------------------------------------------- */

static void on_launch(GSimpleAction *a, GVariant *v, gpointer app)
{
    const char *action = g_variant_get_string(v, NULL);
    apps_launch(app, *action ? action : NULL);
}

static void on_pin(GSimpleAction *a, GVariant *v, gpointer app)
{
    const char *key = g_variant_get_string(v, NULL), *id = g_app_info_get_id(app);
    apps_set_pinned(key, id, !apps_is_pinned(key, id));
}

static void on_close(GSimpleAction *a, GVariant *v, gpointer app)
{
    GListModel *list = windows_list();
    for (guint i = 0; i < g_list_model_get_n_items(list); i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(list, i);
        if (apps_for_window(shell_window_app_id(w)) == app)
            shell_window_close(w);
    }
}

static void software(const char *verb, GDesktopAppInfo *app)
{
    g_autofree char *uri = g_strdup_printf("andesite-software:%s?app=%s", verb, g_app_info_get_id(G_APP_INFO(app)));
    panels_close_all();
    andesite_launch("org.andesite.Software.desktop", uri);
}

static void on_info(GSimpleAction *a, GVariant *v, gpointer app) { software("info", app); }
static void on_uninstall(GSimpleAction *a, GVariant *v, gpointer app) { software("remove", app); }

static gboolean destroy_later(gpointer widget)
{
    gtk_widget_unparent(widget);
    return G_SOURCE_REMOVE;
}

static void on_menu_closed(GtkPopover *popover, gpointer data) { g_idle_add(destroy_later, popover); }

void apps_popup_menu(GtkWidget *widget, GDesktopAppInfo *app, double x, double y)
{
    const char *id = g_app_info_get_id(G_APP_INFO(app));
    g_autoptr(GMenu) menu = g_menu_new(), top = g_menu_new(), pins = g_menu_new(), more = g_menu_new();
    guint open = 0;
    GListModel *list = windows_list();
    for (guint i = 0; i < g_list_model_get_n_items(list); i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(list, i);
        open += apps_for_window(shell_window_app_id(w)) == app;
    }
    const char *const *actions = g_desktop_app_info_list_actions(app);
    g_menu_append(top, open ? "New window" : "Open", "app.launch::");
    for (int i = 0; actions[i] && i < 6; i++) {
        g_autofree char *name = g_desktop_app_info_get_action_name(app, actions[i]);
        g_autoptr(GMenuItem) item = g_menu_item_new(name, NULL);
        g_menu_item_set_action_and_target(item, "app.launch", "s", actions[i]);
        g_menu_append_item(top, item);
    }
    g_menu_append(pins, apps_is_pinned("taskbar-pins", id) ? "Unpin from taskbar" : "Pin to taskbar", "app.pin::taskbar-pins");
    g_menu_append(pins, apps_is_pinned("start-pins", id) ? "Unpin from Start" : "Pin to Start", "app.pin::start-pins");
    g_menu_append(more, "App info", "app.info");
    g_menu_append(more, "Uninstall…", "app.uninstall");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(top));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(pins));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(more));
    if (open) {
        g_autoptr(GMenu) last = g_menu_new();
        g_menu_append(last, open > 1 ? "Close all windows" : "Close window", "app.close");
        g_menu_append_section(menu, NULL, G_MENU_MODEL(last));
    }

    static const GActionEntry entries[] = {
        { "launch", on_launch, "s" }, { "pin", on_pin, "s" }, { "info", on_info }, { "uninstall", on_uninstall }, { "close", on_close } };
    g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), app);
    GtkWidget *popover = gtk_popover_menu_new_from_model(G_MENU_MODEL(menu));
    gtk_widget_insert_action_group(popover, "app", G_ACTION_GROUP(group));
    g_object_set_data_full(G_OBJECT(popover), "app", g_object_ref(app), g_object_unref);
    gtk_widget_set_parent(popover, widget);
    gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
    gtk_popover_set_pointing_to(GTK_POPOVER(popover), &(GdkRectangle){ (int)x, (int)y, 1, 1 });
    g_signal_connect(popover, "closed", G_CALLBACK(on_menu_closed), NULL);
    gtk_popover_popup(GTK_POPOVER(popover));
}
