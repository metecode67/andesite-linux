/* The menu bar of the desktop with a dock: system menu, the program in front with its windows, search, status.
 * Programs keep their own menus in their windows; here is what can be done with any of them. */
#include "shell.h"

typedef struct {
    GtkWindow *window;
    GdkMonitor *monitor;
    GtkWidget *system, *program, *name, *windows, *search;
} MenuBar;

static GPtrArray *bars;
static ShellWindow *front;     /* the window that has the focus, or had it when a menu opened */
static guint menu_open;        /* a menu is open, or closed just now: its action comes after that */

/* --- The program in front -------------------------------------------------- */

static GDesktopAppInfo *front_app(void) { return front ? apps_for_window(shell_window_app_id(front)) : NULL; }

static const char *front_name(void)
{
    GDesktopAppInfo *app = front_app();
    return app ? g_app_info_get_display_name(G_APP_INFO(app)) : front ? shell_window_title(front) : "Desktop";
}

/* Is `w` a window of the program in front? */
static gboolean belongs(ShellWindow *w)
{
    GDesktopAppInfo *app = front_app();
    return front && (app ? apps_for_window(shell_window_app_id(w)) == app : g_str_equal(shell_window_app_id(w), shell_window_app_id(front)));
}

typedef void (*WindowFunc)(ShellWindow *w);

static void each_window(gboolean own, WindowFunc fn)
{
    GListModel *list = windows_list();
    g_autoptr(GPtrArray) picked = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < g_list_model_get_n_items(list); i++) {
        ShellWindow *w = g_list_model_get_item(list, i);
        g_ptr_array_add(picked, w);
    }
    for (guint i = 0; i < picked->len; i++)
        if (belongs(picked->pdata[i]) == own)
            fn(picked->pdata[i]);
}

static void minimize(ShellWindow *w) { shell_window_minimize(w, TRUE); }

/* --- Menus ----------------------------------------------------------------- */

static void act(GSimpleAction *a, GVariant *v, gpointer data)
{
    const char *what = g_variant_get_string(v, NULL);
    if (g_str_equal(what, "about")) andesite_open_settings("about");
    else if (g_str_equal(what, "settings")) andesite_open_settings(NULL);
    else if (g_str_equal(what, "software")) andesite_launch("org.andesite.Software.desktop", NULL);
    else if (g_str_equal(what, "monitor")) andesite_launch("org.andesite.Monitor.desktop", NULL);
    else if (g_str_equal(what, "run")) start_run();
    else if (g_str_equal(what, "sleep")) power_suspend();
    else if (g_str_equal(what, "restart")) power_ask(POWER_RESTART);
    else if (g_str_equal(what, "off")) power_ask(POWER_OFF);
    else if (g_str_equal(what, "log-out")) power_ask(POWER_LOG_OUT);
    else if (g_str_equal(what, "lock")) lock_screen();
    else if (g_str_equal(what, "files")) andesite_launch("org.andesite.Files.desktop", NULL);
    else if (g_str_equal(what, "terminal")) andesite_launch("org.andesite.Terminal.desktop", NULL);
    else if (g_str_equal(what, "wallpaper")) andesite_open_settings("look");
    else if (g_str_equal(what, "show")) windows_show_desktop();
}

static void launch(GSimpleAction *a, GVariant *v, gpointer data)
{
    const char *action = g_variant_get_string(v, NULL);
    GDesktopAppInfo *app = front_app();
    if (app)
        apps_launch(app, *action ? action : NULL);
}

static void window_act(GSimpleAction *a, GVariant *v, gpointer data)
{
    const char *what = g_variant_get_string(v, NULL);
    if (!front)
        return;
    if (g_str_equal(what, "hide")) each_window(TRUE, minimize);
    else if (g_str_equal(what, "hide-others")) each_window(FALSE, minimize);
    else if (g_str_equal(what, "quit")) each_window(TRUE, shell_window_close);
    else if (g_str_equal(what, "minimize")) minimize(front);
    else if (g_str_equal(what, "zoom")) shell_window_maximize(front, !shell_window_is_maximized(front));
    else if (g_str_equal(what, "close")) shell_window_close(front);
}

/* The number is the window's place in the list when the menu opened. */
static GPtrArray *listed;

static void activate_window(GSimpleAction *a, GVariant *v, gpointer data)
{
    guint i = g_variant_get_uint32(v);
    if (listed && i < listed->len)
        shell_window_activate(listed->pdata[i]);
}

static void update_all(void);

static gboolean menu_over(gpointer data)
{
    menu_open = 0;
    update_all();
    return G_SOURCE_REMOVE;
}

static void on_menu_closed(GtkPopover *p, GtkWidget *button)
{
    gtk_widget_remove_css_class(button, "open");
    g_clear_handle_id(&menu_open, g_source_remove);
    menu_open = g_timeout_add(250, menu_over, NULL);
}

static void popup(GtkWidget *button, GMenu *menu)
{
    static const GActionEntry entries[] = {
        { "do", act, "s" }, { "launch", launch, "s" }, { "window", window_act, "s" }, { "raise", activate_window, "u" } };
    g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(group), entries, G_N_ELEMENTS(entries), NULL);
    panels_close_all();
    GtkWidget *popover = menu_popup(button, G_MENU_MODEL(menu), "bar", G_ACTION_GROUP(group), -1, -1);
    gtk_widget_add_css_class(button, "open");
    g_clear_handle_id(&menu_open, g_source_remove);
    menu_open = g_timeout_add_seconds(3600, menu_over, NULL); /* until it closes */
    g_signal_connect_object(popover, "closed", G_CALLBACK(on_menu_closed), button, 0);
}

static void section(GMenu *menu, const char *const *items)
{
    g_autoptr(GMenu) part = g_menu_new();
    for (; *items; items += 2)
        g_menu_append(part, items[0], items[1]);
    g_menu_append_section(menu, NULL, G_MENU_MODEL(part));
}
#define SECTION(menu, ...) section(menu, (const char *const[]){ __VA_ARGS__, NULL })

static void open_system_menu(gpointer data)
{
    GtkButton *b = data;
    g_autoptr(GMenu) menu = g_menu_new();
    SECTION(menu, "About this computer", "bar.do::about");
    SECTION(menu, "Settings…", "bar.do::settings", "Software…", "bar.do::software");
    SECTION(menu, "System monitor…", "bar.do::monitor", "Run a command…", "bar.do::run");
    if (andesite_get_bool("Power", "CanSuspend", FALSE))
        SECTION(menu, "Sleep", "bar.do::sleep", "Restart…", "bar.do::restart", "Power off…", "bar.do::off");
    else
        SECTION(menu, "Restart…", "bar.do::restart", "Power off…", "bar.do::off");
    SECTION(menu, "Lock screen", "bar.do::lock", "Log out…", "bar.do::log-out");
    popup(GTK_WIDGET(b), menu);
}

static void on_system(GtkButton *b, gpointer data)
{
    andesite_when_ready("Power", b, open_system_menu, b, NULL);
}

static void on_program(GtkButton *b, gpointer data)
{
    g_autoptr(GMenu) menu = g_menu_new();
    GDesktopAppInfo *app = front_app();
    if (!front) {
        SECTION(menu, "Files", "bar.do::files", "Terminal", "bar.do::terminal");
        SECTION(menu, "Change wallpaper…", "bar.do::wallpaper");
        popup(GTK_WIDGET(b), menu);
        return;
    }
    if (app) {
        g_autoptr(GMenu) top = g_menu_new();
        const char *const *actions = g_desktop_app_info_list_actions(app);
        g_menu_append(top, "New window", "bar.launch::");
        for (int i = 0; actions[i] && i < 6; i++) {
            g_autofree char *name = g_desktop_app_info_get_action_name(app, actions[i]);
            g_autoptr(GMenuItem) item = g_menu_item_new(name, NULL);
            g_menu_item_set_action_and_target(item, "bar.launch", "s", actions[i]);
            g_menu_append_item(top, item);
        }
        g_menu_append_section(menu, NULL, G_MENU_MODEL(top));
    }
    g_autofree char *hide = g_strdup_printf("Hide %s", front_name()), *quit = g_strdup_printf("Quit %s", front_name());
    SECTION(menu, hide, "bar.window::hide", "Hide others", "bar.window::hide-others");
    SECTION(menu, quit, "bar.window::quit");
    popup(GTK_WIDGET(b), menu);
}

static void on_windows(GtkButton *b, gpointer data)
{
    g_autoptr(GMenu) menu = g_menu_new(), open = g_menu_new();
    GListModel *list = windows_list();
    if (front) {
        SECTION(menu, "Minimize", "bar.window::minimize", shell_window_is_maximized(front) ? "Restore" : "Maximize", "bar.window::zoom",
                "Close", "bar.window::close");
        SECTION(menu, "Show desktop", "bar.do::show");
    }
    g_clear_pointer(&listed, g_ptr_array_unref);
    listed = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < g_list_model_get_n_items(list) && i < 20; i++) {
        ShellWindow *w = g_list_model_get_item(list, i);
        g_autofree char *title = g_utf8_strlen(shell_window_title(w), -1) > 48 ? g_utf8_substring(shell_window_title(w), 0, 47) : NULL;
        g_autofree char *label = title ? g_strconcat(title, "…", NULL) : g_strdup(shell_window_title(w));
        g_autoptr(GMenuItem) item = g_menu_item_new(NULL, NULL);
        g_menu_item_set_attribute(item, G_MENU_ATTRIBUTE_LABEL, "s", label);
        g_menu_item_set_action_and_target(item, "bar.raise", "u", i);
        g_menu_append_item(open, item);
        g_ptr_array_add(listed, w);
    }
    if (listed->len) g_menu_append_section(menu, NULL, G_MENU_MODEL(open));
    else g_menu_append(menu, "No windows are open", "bar.none");
    popup(GTK_WIDGET(b), menu);
}

static void on_search(GtkButton *b, MenuBar *bar) { start_search(bar->monitor); }

/* --- The bar --------------------------------------------------------------- */

static void update_front(void)
{
    if (menu_open)
        return;
    GListModel *list = windows_list();
    ShellWindow *now = NULL;
    for (guint i = 0; i < g_list_model_get_n_items(list); i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(list, i);
        if (shell_window_is_active(w))
            now = w; /* the list keeps it */
    }
    g_set_object(&front, now);
}

static void update(gpointer data)
{
    MenuBar *bar = data;
    update_front();
    gtk_label_set_text(GTK_LABEL(bar->name), front_name());
    andesite_describe(bar->program, "Menu of the program in front");
    gtk_layer_set_layer(bar->window, start_covers_screen() ? GTK_LAYER_SHELL_LAYER_OVERLAY
                                     : front && shell_window_is_fullscreen(front) ? GTK_LAYER_SHELL_LAYER_BOTTOM : GTK_LAYER_SHELL_LAYER_TOP);
}

static void update_all(void)
{
    for (guint i = 0; i < bars->len; i++)
        update(g_object_get_data(bars->pdata[i], "bar"));
}

static void on_transparency(GSettings *s, const char *key, MenuBar *bar)
{
    if (g_settings_get_boolean(andesite_settings(), "transparency")) gtk_widget_remove_css_class(GTK_WIDGET(bar->window), "opaque");
    else gtk_widget_add_css_class(GTK_WIDGET(bar->window), "opaque");
}

static void on_empty(GtkGestureClick *g, int n, double x, double y, gpointer data) { panels_close_all(); }
static void on_gone(gpointer data, GObject *window) { g_ptr_array_remove(bars, window); }
static void on_destroy(GtkWidget *w, MenuBar *bar) { g_signal_handlers_disconnect_by_data(andesite_settings(), bar); }

static GtkWidget *title(GtkWidget *box, GtkWidget *child, const char *name, GCallback clicked, gpointer data)
{
    GtkWidget *b = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(b), child);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_add_css_class(b, "menu-title");
    if (name)
        andesite_label(b, name);
    g_signal_connect(b, "clicked", clicked, data);
    gtk_box_append(GTK_BOX(box), b);
    return b;
}

static void bar_new(GdkMonitor *monitor)
{
    if (!andesite_is_dock_style())
        return;
    MenuBar *bar = g_new0(MenuBar, 1);
    bar->monitor = monitor;
    bar->window = layer_window_new("menubar", "Menu bar", GTK_LAYER_SHELL_LAYER_TOP, monitor);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_widget_set_size_request(GTK_WIDGET(bar->window), -1, MENUBAR_HEIGHT);
    gtk_layer_set_exclusive_zone(bar->window, MENUBAR_HEIGHT);

    GtkWidget *box = gtk_center_box_new(), *left = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *right = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    GtkWidget *logo = gtk_image_new_from_icon_name("org.andesite.Start");
    gtk_image_set_pixel_size(GTK_IMAGE(logo), 19);
    bar->system = title(left, logo, "System", G_CALLBACK(on_system), bar);
    bar->name = gtk_label_new(NULL);
    gtk_label_set_ellipsize(GTK_LABEL(bar->name), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(bar->name), 32);
    gtk_widget_add_css_class(bar->name, "program");
    bar->program = title(left, bar->name, NULL, G_CALLBACK(on_program), bar);
    bar->windows = title(left, gtk_label_new("Windows"), NULL, G_CALLBACK(on_windows), bar);
    bar->search = title(right, gtk_image_new_from_icon_name("system-search-symbolic"), "Search", G_CALLBACK(on_search), bar);
    gtk_widget_set_tooltip_text(bar->search, "Search");
    gtk_box_append(GTK_BOX(right), status_new(monitor, TRUE));
    gtk_center_box_set_start_widget(GTK_CENTER_BOX(box), left);
    gtk_center_box_set_end_widget(GTK_CENTER_BOX(box), right);
    gtk_window_set_child(bar->window, box);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(on_empty), NULL);
    gtk_widget_add_controller(GTK_WIDGET(bar->window), GTK_EVENT_CONTROLLER(click));
    g_object_set_data_full(G_OBJECT(bar->window), "bar", bar, g_free);
    g_ptr_array_add(bars, bar->window);
    g_object_weak_ref(G_OBJECT(bar->window), on_gone, NULL);
    g_signal_connect(bar->window, "destroy", G_CALLBACK(on_destroy), bar);
    g_signal_connect(andesite_settings(), "changed::transparency", G_CALLBACK(on_transparency), bar);
    on_transparency(NULL, NULL, bar);
    windows_watch(bar->window, update, bar);
    panels_watch(bar->window, update, bar);
    apps_watch(bar->window, update, bar);
    gtk_window_present(bar->window);
}

static void on_style(GSettings *s, const char *key, gpointer data)
{
    g_autoptr(GPtrArray) old = g_ptr_array_copy(bars, NULL, NULL);
    for (guint i = 0; i < old->len; i++)
        gtk_window_destroy(old->pdata[i]);
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    for (guint i = 0; i < g_list_model_get_n_items(monitors); i++) {
        g_autoptr(GdkMonitor) m = g_list_model_get_item(monitors, i);
        bar_new(m);
    }
}

void menubar_init(void)
{
    bars = g_ptr_array_new();
    monitors_each(bar_new);
    g_signal_connect(andesite_settings(), "changed::desktop-style", G_CALLBACK(on_style), NULL);
}
