/* The wallpaper, one window for each monitor, and the menu of the empty desktop. */
#include "shell.h"

#define WALLPAPERS ANDESITE_DATADIR "/backgrounds/andesite/"
#define DIMMED ANDESITE_DATADIR "/andesite/greeter/background.png"  /* shared with greeter and boot */

/* --- A widget that fits a picture in one of four ways ---------------------- */

#define SHELL_TYPE_WALLPAPER (shell_wallpaper_get_type())
G_DECLARE_FINAL_TYPE(ShellWallpaper, shell_wallpaper, SHELL, WALLPAPER, GtkWidget)
struct _ShellWallpaper { GtkWidget parent; };
G_DEFINE_FINAL_TYPE(ShellWallpaper, shell_wallpaper, GTK_TYPE_WIDGET)

static GdkTexture *texture;
static char *texture_path;
static gboolean loading;       /* the texture is not the one of texture_path yet */
static GSList *widgets;

static void wallpaper_snapshot(GtkWidget *w, GtkSnapshot *s)
{
    float width = gtk_widget_get_width(w), height = gtk_widget_get_height(w);
    gtk_snapshot_append_color(s, &(GdkRGBA){ 0.078f, 0.090f, 0.110f, 1 }, &GRAPHENE_RECT_INIT(0, 0, width, height));
    if (!texture)
        return;
    float tw = gdk_texture_get_width(texture), th = gdk_texture_get_height(texture);
    g_autofree char *fit = g_settings_get_string(andesite_settings(), "wallpaper-fit");
    float scale = 1;
    if (g_str_equal(fit, "fill")) scale = MAX(width / tw, height / th);
    else if (g_str_equal(fit, "fit")) scale = MIN(width / tw, height / th);
    else scale = 1.0f / gtk_widget_get_scale_factor(w);
    tw *= scale;
    th *= scale;
    gtk_snapshot_push_clip(s, &GRAPHENE_RECT_INIT(0, 0, width, height));
    if (g_str_equal(fit, "tile")) {
        gtk_snapshot_push_repeat(s, &GRAPHENE_RECT_INIT(0, 0, width, height), &GRAPHENE_RECT_INIT(0, 0, tw, th));
        gtk_snapshot_append_texture(s, texture, &GRAPHENE_RECT_INIT(0, 0, tw, th));
        gtk_snapshot_pop(s);
    } else {
        gtk_snapshot_append_scaled_texture(s, texture, GSK_SCALING_FILTER_TRILINEAR,
                                           &GRAPHENE_RECT_INIT((width - tw) / 2, (height - th) / 2, tw, th));
    }
    gtk_snapshot_pop(s);
}

static void shell_wallpaper_class_init(ShellWallpaperClass *class) { GTK_WIDGET_CLASS(class)->snapshot = wallpaper_snapshot; }
static void shell_wallpaper_init(ShellWallpaper *self) {}

/* --- Which picture --------------------------------------------------------- */

static char *desktop_wallpaper(gboolean dim)
{
    g_autofree char *own = g_settings_get_string(andesite_settings(), "wallpaper");
    gboolean dark = adw_style_manager_get_dark(adw_style_manager_get_default());
    if (*own && g_file_test(own, G_FILE_TEST_IS_REGULAR))
        return g_strdup(own);
    if (dim)
        return g_strdup(DIMMED);
    const char *set = andesite_is_dock_style() ? "dock" : "default";
    return g_strdup_printf(WALLPAPERS "%s-%s.png", set, dark ? "dark" : "light");
}

static void redraw(void)
{
    for (GSList *l = widgets; l; l = l->next)
        gtk_widget_queue_draw(l->data);
}

static void on_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    GdkTexture *t = g_task_propagate_pointer(G_TASK(result), &error);
    const char *path = g_task_get_task_data(G_TASK(result));
    if (g_strcmp0(path, texture_path) != 0) { /* changed again meanwhile */
        g_clear_object(&t);
        return;
    }
    if (error)
        g_message("wallpaper: %s", error->message);
    loading = FALSE;
    g_clear_object(&texture);
    texture = t;
    redraw();
}

static void load_thread(GTask *task, gpointer source, gpointer path, GCancellable *c)
{
    GError *error = NULL;
    GdkTexture *t = gdk_texture_new_from_filename(path, &error);
    if (t) g_task_return_pointer(task, t, g_object_unref);
    else g_task_return_error(task, error);
}

static void load_file(const char *path, GAsyncReadyCallback fn, gpointer data)
{
    g_autoptr(GTask) task = g_task_new(NULL, NULL, fn, data);
    g_task_set_task_data(task, g_strdup(path), g_free);
    g_task_run_in_thread(task, load_thread);
}

static void load(void)
{
    g_autofree char *path = desktop_wallpaper(FALSE);
    if (g_strcmp0(path, texture_path) == 0)
        return;
    g_set_str(&texture_path, path);
    loading = TRUE;
    load_file(path, on_loaded, NULL);
}

static void on_dimmed(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkPicture) picture = data;
    g_autoptr(GdkTexture) t = g_task_propagate_pointer(G_TASK(result), NULL);
    gtk_picture_set_paintable(picture, GDK_PAINTABLE(t));
}

void desktop_show_dimmed(GtkPicture *picture)
{
    g_autofree char *path = desktop_wallpaper(TRUE);
    if (texture && !loading && g_strcmp0(path, texture_path) == 0)
        gtk_picture_set_paintable(picture, GDK_PAINTABLE(texture));
    else
        load_file(path, on_dimmed, g_object_ref(picture));
}

static void on_setting(GSettings *s, const char *key, gpointer data)
{
    if (g_str_equal(key, "wallpaper") || g_str_equal(key, "desktop-style")) load();
    else if (g_str_equal(key, "wallpaper-fit")) redraw();
}

/* --- Menu ----------------------------------------------------------------- */

static void act(GSimpleAction *a, GVariant *v, gpointer data)
{
    const char *what = g_variant_get_string(v, NULL);
    if (g_str_equal(what, "terminal")) andesite_launch("org.andesite.Terminal.desktop", NULL);
    else if (g_str_equal(what, "files")) andesite_launch("org.andesite.Files.desktop", NULL);
    else andesite_open_settings(what);
}

static void on_menu(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
    GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
    g_autoptr(GMenu) menu = g_menu_new(), open = g_menu_new(), change = g_menu_new();
    g_menu_append(open, "Files", "desk.open::files");
    g_menu_append(open, "Terminal", "desk.open::terminal");
    g_menu_append(change, "Change wallpaper…", "desk.open::look");
    g_menu_append(change, "Display settings", "desk.open::display");
    g_menu_append(change, andesite_is_dock_style() ? "Dock settings" : "Taskbar settings", "desk.open::taskbar");
    g_menu_append_section(menu, NULL, G_MENU_MODEL(open));
    g_menu_append_section(menu, NULL, G_MENU_MODEL(change));
    static const GActionEntry entries[] = { { "open", act, "s" } };
    g_autoptr(GSimpleActionGroup) group = g_simple_action_group_new();
    g_action_map_add_action_entries(G_ACTION_MAP(group), entries, 1, NULL);
    menu_popup(w, G_MENU_MODEL(menu), "desk", G_ACTION_GROUP(group), x, y);
}

static void on_press(GtkGestureClick *g, int n, double x, double y, gpointer data) { panels_close_all(); }
static void on_destroy(GtkWidget *w, gpointer data) { widgets = g_slist_remove(widgets, w); }

static void window_for(GdkMonitor *monitor)
{
    GtkWindow *window = layer_window_new("wallpaper", "Desktop", GTK_LAYER_SHELL_LAYER_BACKGROUND, monitor);
    for (int e = 0; e < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; e++)
        gtk_layer_set_anchor(window, e, TRUE);
    gtk_layer_set_exclusive_zone(window, -1);
    GtkWidget *w = g_object_new(SHELL_TYPE_WALLPAPER, NULL);
    widgets = g_slist_prepend(widgets, w);
    g_signal_connect(w, "destroy", G_CALLBACK(on_destroy), NULL);
    gtk_window_set_child(window, w);
    GtkGesture *menu = gtk_gesture_click_new(), *press = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(menu), GDK_BUTTON_SECONDARY);
    g_signal_connect(menu, "pressed", G_CALLBACK(on_menu), NULL);
    g_signal_connect(press, "pressed", G_CALLBACK(on_press), NULL);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(menu));
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(press));
    gtk_window_present(window);
}

void desktop_init(void)
{
    g_signal_connect(andesite_settings(), "changed", G_CALLBACK(on_setting), NULL);
    g_signal_connect(adw_style_manager_get_default(), "notify::dark", G_CALLBACK(load), NULL);
    monitors_each(window_for);
    load();
}
