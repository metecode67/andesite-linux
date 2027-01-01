/* The taskbar: Start, pinned and running programs, status, clock, show desktop.
 * And the dock, which has the same programs without the rest; the menu bar has that. */
#include "shell.h"

typedef struct Bar Bar;

/* tray.c: StatusNotifierItem icons from other programs. */
void tray_init(void);
GtkWidget *tray_new(int size);

typedef struct {
    Bar *bar;
    char *key;                 /* desktop ID, or the app ID of a window without one */
    GDesktopAppInfo *app;      /* may be NULL */
    GtkWidget *button, *image, *mark;
    GPtrArray *windows;        /* ShellWindow */
    GtkWidget *preview;        /* popover while open */
    GCancellable *cancel;
    guint hover_id, launch_id;
    gboolean label;            /* the popover has only the name */
    gboolean initialized, running, several, active, has_tooltip;
} Task;

struct Bar {
    GtkWindow *window;
    GdkMonitor *monitor;
    GtkWidget *box, *start, *tasks;
    GHashTable *by_key;        /* key -> Task */
    gboolean dock, fullscreen; /* fullscreen: a window is */
    int height;                /* of the window */
    guint reveal_id;
};

static GPtrArray *bars;

/* App lookups search the installed list; keep the answers until installed apps
 * change. The browser pin's default-handler fallback can change without an
 * app-info monitor signal, so that result is not cached. */
static GHashTable *pin_apps, *window_apps;
static char no_app;

static void cache_release(gpointer value)
{
    if (value != &no_app)
        g_object_unref(value);
}

static void clear_app_cache(GAppInfoMonitor *monitor, gpointer data)
{
    g_clear_pointer(&pin_apps, g_hash_table_unref);
    g_clear_pointer(&window_apps, g_hash_table_unref);
}

static GDesktopAppInfo *pin_app(const char *id)
{
    if (!pin_apps)
        pin_apps = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cache_release);
    gpointer value = g_hash_table_lookup(pin_apps, id);
    if (value)
        return value == &no_app ? NULL : value;
    GDesktopAppInfo *app = apps_get(id);
    gboolean exact = app && g_str_equal(g_app_info_get_id(G_APP_INFO(app)), id);
    gboolean browser = g_str_equal(id, "org.andesite.Browser.desktop");
    if (exact || (!app && !browser))
        g_hash_table_insert(pin_apps, g_strdup(id), exact ? (gpointer)g_object_ref(app) : (gpointer)&no_app);
    return app;
}

static GDesktopAppInfo *window_app(const char *app_id)
{
    if (!*app_id)
        return NULL;
    if (!window_apps)
        window_apps = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, cache_release);
    else if (g_hash_table_size(window_apps) >= 256)
        g_hash_table_remove_all(window_apps);
    gpointer value = g_hash_table_lookup(window_apps, app_id);
    if (value)
        return value == &no_app ? NULL : value;
    GDesktopAppInfo *app = apps_for_window(app_id);
    g_hash_table_insert(window_apps, g_strdup(app_id), app ? (gpointer)g_object_ref(app) : (gpointer)&no_app);
    return app;
}

/* The dock's window is higher than what is drawn, so that icons can grow out of it. */
enum { DOCK_ROOM = 30, DOCK_EDGES = 28 };
static int dock_size(void) { return g_settings_get_int(andesite_settings(), "dock-size"); }
int dock_zone(void) { return dock_size() + DOCK_EDGES; }

static void set_class(GtkWidget *w, const char *class, gboolean on)
{
    if (on) gtk_widget_add_css_class(w, class);
    else gtk_widget_remove_css_class(w, class);
}

/* --- Window previews ------------------------------------------------------ */

static void preview_close(Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    if (t->cancel) {
        g_cancellable_cancel(t->cancel);
        g_clear_object(&t->cancel);
    }
    if (t->preview) {
        GtkWidget *p = g_steal_pointer(&t->preview);
        gtk_popover_popdown(GTK_POPOVER(p));
        gtk_widget_unparent(p);
    }
}

static void preview_close_others(Task *keep)
{
    for (guint b = 0; b < bars->len; b++) {
        GHashTableIter it;
        gpointer v;
        g_hash_table_iter_init(&it, ((Bar *)bars->pdata[b])->by_key);
        while (g_hash_table_iter_next(&it, NULL, &v))
            if (v != keep)
                preview_close(v);
    }
}

static gboolean on_leave_timeout(gpointer data)
{
    Task *t = data;
    t->hover_id = 0;
    preview_close(t);
    return G_SOURCE_REMOVE;
}

static void on_leave(GtkEventControllerMotion *c, Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    if (t->preview)
        t->hover_id = g_timeout_add(260, on_leave_timeout, t);
}

static void on_preview_enter(GtkEventControllerMotion *c, double x, double y, Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
}

static void on_preview_click(GtkButton *b, ShellWindow *w)
{
    shell_window_activate(w);
    preview_close_others(NULL);
}

static void on_preview_x(GtkButton *b, ShellWindow *w) { shell_window_close(w); }

enum { PREVIEW_WIDTH = 208, PREVIEW_HEIGHT = 124 };

static GtkWidget *clamp(GtkWidget *child, GtkOrientation orientation, int size)
{
    return g_object_new(ADW_TYPE_CLAMP, "orientation", orientation, "maximum-size", size, "tightening-threshold", size, "child", child, NULL);
}

static void on_thumbnail(GdkTexture *texture, gpointer data)
{
    if (!texture)
        return;
    GtkWidget *picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
    gtk_widget_set_size_request(picture, PREVIEW_WIDTH, PREVIEW_HEIGHT);
    /* By itself it asks for as much room as the picture has pixels. */
    GtkWidget *flat = clamp(picture, GTK_ORIENTATION_VERTICAL, PREVIEW_HEIGHT);
    gtk_box_append(GTK_BOX(data), clamp(flat, GTK_ORIENTATION_HORIZONTAL, PREVIEW_WIDTH));
}

static const char *task_name(Task *t) { return t->app ? g_app_info_get_display_name(G_APP_INFO(t->app)) : t->key; }

/* The same windows as before: only their titles and which one is active can be new. Programs change their title
 * as often as they like, and each picture is a process. */
static gboolean preview_refresh(Task *t)
{
    GtkWidget *row = gtk_popover_get_child(GTK_POPOVER(t->preview));
    if (t->label) {
        const char *name = task_name(t);
        if (g_strcmp0(gtk_label_get_text(GTK_LABEL(row)), name) != 0)
            gtk_label_set_text(GTK_LABEL(row), name);
        return TRUE;
    }
    guint i = 0;
    GtkWidget *c = gtk_widget_get_first_child(row);
    for (; c && i < t->windows->len && g_object_get_data(G_OBJECT(c), "window") == t->windows->pdata[i]; i++)
        c = gtk_widget_get_next_sibling(c);
    if (c || i < t->windows->len)
        return FALSE;
    for (c = gtk_widget_get_first_child(row), i = 0; c; c = gtk_widget_get_next_sibling(c), i++) {
        GtkWidget *label = g_object_get_data(G_OBJECT(c), "title");
        const char *title = shell_window_title(t->windows->pdata[i]);
        if (g_strcmp0(gtk_label_get_text(GTK_LABEL(label)), title) != 0)
            gtk_label_set_text(GTK_LABEL(label), title);
        GtkWidget *button = gtk_overlay_get_child(GTK_OVERLAY(c));
        gboolean active = shell_window_is_active(t->windows->pdata[i]);
        if (gtk_widget_has_css_class(button, "active") != active)
            set_class(button, "active", active);
    }
    return TRUE;
}

static void preview_fill(Task *t)
{
    if (t->label) {
        gtk_popover_set_child(GTK_POPOVER(t->preview), gtk_label_new(task_name(t)));
        return;
    }
    GtkWidget *row = gtk_box_new(t->windows->len > 5 ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 6);
    g_autoptr(GCancellable) old = t->cancel;
    if (old)
        g_cancellable_cancel(old);
    t->cancel = g_cancellable_new();
    for (guint i = 0; i < t->windows->len; i++) {
        ShellWindow *w = t->windows->pdata[i];
        GtkWidget *overlay = gtk_overlay_new(), *button = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
        GtkWidget *label = gtk_label_new(shell_window_title(w)), *x = gtk_button_new_from_icon_name("window-close-symbolic");
        gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_label_set_max_width_chars(GTK_LABEL(label), 24);
        gtk_widget_set_margin_end(label, 26);
        gtk_widget_set_size_request(box, PREVIEW_WIDTH, -1);
        gtk_box_append(GTK_BOX(box), label);
        gtk_button_set_child(GTK_BUTTON(button), box);
        gtk_widget_add_css_class(button, "flat");
        gtk_widget_add_css_class(button, "preview");
        if (shell_window_is_active(w))
            gtk_widget_add_css_class(button, "active");
        gtk_widget_add_css_class(x, "flat");
        gtk_widget_add_css_class(x, "circular");
        gtk_widget_add_css_class(x, "preview-close");
        gtk_widget_set_halign(x, GTK_ALIGN_END);
        gtk_widget_set_valign(x, GTK_ALIGN_START);
        gtk_widget_set_tooltip_text(x, "Close");
        gtk_overlay_set_child(GTK_OVERLAY(overlay), button);
        gtk_overlay_add_overlay(GTK_OVERLAY(overlay), x);
        g_signal_connect_object(button, "clicked", G_CALLBACK(on_preview_click), w, 0);
        g_signal_connect_object(x, "clicked", G_CALLBACK(on_preview_x), w, 0);
        g_object_set_data_full(G_OBJECT(overlay), "window", g_object_ref(w), g_object_unref);
        g_object_set_data(G_OBJECT(overlay), "title", label);
        gtk_box_append(GTK_BOX(row), overlay);
        if (t->windows->len <= 5)
            screenshot_window(w, PREVIEW_WIDTH * gtk_widget_get_scale_factor(t->button), t->cancel, on_thumbnail, box);
    }
    gtk_popover_set_child(GTK_POPOVER(t->preview), row);
}

static void preview_open(Task *t, gboolean label)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    if (t->preview || (!t->windows->len && !label))
        return;
    preview_close_others(t);
    t->label = label;
    t->preview = gtk_popover_new();
    gtk_widget_add_css_class(t->preview, label ? "dock-label" : "previews");
    gtk_popover_set_autohide(GTK_POPOVER(t->preview), FALSE);
    gtk_popover_set_has_arrow(GTK_POPOVER(t->preview), FALSE);
    gtk_popover_set_position(GTK_POPOVER(t->preview), GTK_POS_TOP);
    gtk_popover_set_offset(GTK_POPOVER(t->preview), 0, t->bar->dock ? -DOCK_ROOM / 2 : -6);
    gtk_widget_set_parent(t->preview, t->button);
    preview_fill(t);
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_preview_enter), t);
    g_signal_connect(motion, "leave", G_CALLBACK(on_leave), t);
    gtk_widget_add_controller(t->preview, motion);
    gtk_popover_popup(GTK_POPOVER(t->preview));
}

static gboolean on_hover_timeout(gpointer data)
{
    Task *t = data;
    t->hover_id = 0;
    if (!start_is_open() && !quick_is_open() && !center_is_open())
        preview_open(t, t->bar->dock);
    return G_SOURCE_REMOVE;
}

static void on_enter(GtkEventControllerMotion *c, double x, double y, Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    if (!t->preview && (t->windows->len || t->bar->dock))
        t->hover_id = g_timeout_add(t->bar->dock ? 60 : 420, on_hover_timeout, t);
}

/* --- Programs ------------------------------------------------------------- */

static gboolean launch_over(gpointer data)
{
    Task *t = data;
    t->launch_id = 0;
    gtk_widget_remove_css_class(t->button, "launching");
    return G_SOURCE_REMOVE;
}

/* The icon hops in the dock until there is a window. */
static void launch(Task *t)
{
    if (!t->app)
        return;
    g_clear_handle_id(&t->launch_id, g_source_remove);
    gtk_widget_add_css_class(t->button, "launching");
    t->launch_id = g_timeout_add_seconds(8, launch_over, t);
    apps_launch(t->app, NULL);
}

static void on_task(GtkButton *b, Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    panels_close_all();
    if (!t->windows->len) {
        launch(t);
        return;
    }
    if (t->windows->len > 1) {
        gboolean open = t->preview && !t->label;
        preview_close(t);
        if (!open)
            preview_open(t, FALSE);
        return;
    }
    preview_close(t);
    ShellWindow *w = t->windows->pdata[0];
    if (shell_window_is_active(w))
        shell_window_minimize(w, TRUE);
    else
        shell_window_activate(w);
}

static void on_task_middle(GtkGestureClick *g, int n, double x, double y, Task *t)
{
    if (t->app)
        apps_launch(t->app, NULL);
}

static void on_task_menu(GtkGestureClick *g, int n, double x, double y, Task *t)
{
    preview_close(t);
    if (t->app)
        apps_popup_menu(t->button, t->app, gtk_widget_get_width(t->button) / 2.0, 0);
}

static GdkContentProvider *on_drag_prepare(GtkDragSource *s, double x, double y, Task *t)
{
    preview_close(t);
    return t->app && apps_is_pinned("taskbar-pins", t->key) ? gdk_content_provider_new_typed(G_TYPE_STRING, t->key) : NULL;
}

static void on_drag_begin(GtkDragSource *s, GdkDrag *drag, Task *t)
{
    g_autoptr(GdkPaintable) p = gtk_widget_paintable_new(t->image);
    gtk_drag_source_set_icon(s, p, 14, 14);
}

/* Put the dragged pin where this one is. */
static gboolean on_drop(GtkDropTarget *target, const GValue *value, double x, double y, Task *t)
{
    const char *moved = g_value_get_string(value);
    if (!moved || g_str_equal(moved, t->key) || !apps_is_pinned("taskbar-pins", moved))
        return FALSE;
    g_auto(GStrv) pins = g_settings_get_strv(andesite_settings(), "taskbar-pins");
    g_autoptr(GStrvBuilder) next = g_strv_builder_new();
    gboolean after = FALSE, placed = FALSE;
    for (char **p = pins; *p; p++) {
        if (g_str_equal(*p, moved)) {
            after = TRUE; /* moving right: goes behind the target */
            continue;
        }
        if (g_str_equal(*p, t->key)) {
            if (after) g_strv_builder_add_many(next, *p, moved, NULL);
            else g_strv_builder_add_many(next, moved, *p, NULL);
            placed = TRUE;
        } else {
            g_strv_builder_add(next, *p);
        }
    }
    if (!placed)
        g_strv_builder_add(next, moved);
    g_auto(GStrv) out = g_strv_builder_end(next);
    g_settings_set_strv(andesite_settings(), "taskbar-pins", (const char *const *)out);
    return TRUE;
}

static void task_free(gpointer data)
{
    Task *t = data;
    preview_close(t);
    g_clear_handle_id(&t->launch_id, g_source_remove);
    if (gtk_widget_get_parent(t->button)) /* else its window is closing */
        gtk_box_remove(GTK_BOX(gtk_widget_get_parent(t->button)), t->button);
    g_object_unref(t->button);
    g_ptr_array_unref(t->windows);
    g_clear_object(&t->app);
    g_free(t->key);
    g_free(t);
}

static void add_click(GtkWidget *w, guint button, GCallback fn, gpointer data)
{
    GtkGesture *g = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(g), button);
    g_signal_connect(g, "pressed", fn, data);
    gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(g));
}

static Task *task_new(Bar *bar, const char *key)
{
    Task *t = g_new0(Task, 1);
    t->bar = bar;
    t->key = g_strdup(key);
    t->windows = g_ptr_array_new_with_free_func(g_object_unref);
    t->button = g_object_ref_sink(gtk_button_new());
    gtk_widget_add_css_class(t->button, "task");
    gtk_widget_add_css_class(t->button, "flat");
    GtkWidget *overlay = gtk_overlay_new();
    t->image = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(t->image), bar->dock ? dock_size() : 28);
    gtk_widget_add_css_class(t->image, "icon");
    t->mark = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(t->mark, "mark");
    gtk_widget_set_halign(t->mark, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(t->mark, GTK_ALIGN_END);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), t->image);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), t->mark);
    gtk_button_set_child(GTK_BUTTON(t->button), overlay);
    g_signal_connect(t->button, "clicked", G_CALLBACK(on_task), t);
    add_click(t->button, GDK_BUTTON_MIDDLE, G_CALLBACK(on_task_middle), t);
    add_click(t->button, GDK_BUTTON_SECONDARY, G_CALLBACK(on_task_menu), t);
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_enter), t);
    g_signal_connect(motion, "leave", G_CALLBACK(on_leave), t);
    gtk_widget_add_controller(t->button, motion);
    GtkDragSource *drag = gtk_drag_source_new();
    gtk_drag_source_set_actions(drag, GDK_ACTION_MOVE);
    g_signal_connect(drag, "prepare", G_CALLBACK(on_drag_prepare), t);
    g_signal_connect(drag, "drag-begin", G_CALLBACK(on_drag_begin), t);
    gtk_widget_add_controller(t->button, GTK_EVENT_CONTROLLER(drag));
    GtkDropTarget *drop = gtk_drop_target_new(G_TYPE_STRING, GDK_ACTION_MOVE);
    g_signal_connect(drop, "drop", G_CALLBACK(on_drop), t);
    gtk_widget_add_controller(t->button, GTK_EVENT_CONTROLLER(drop));
    gtk_box_append(GTK_BOX(bar->tasks), t->button);
    return t;
}

static Task *wanted_task(Bar *bar, GHashTable *want, GPtrArray *order, GPtrArray *order_apps,
                         const char *key, GDesktopAppInfo *app)
{
    Task *t = g_hash_table_lookup(want, key);
    if (t)
        return t;
    t = g_hash_table_lookup(bar->by_key, key);
    if (!t) {
        t = task_new(bar, key);
        g_hash_table_insert(bar->by_key, t->key, t);
    }
    g_hash_table_insert(want, t->key, t);
    g_ptr_array_add(order, t);
    g_ptr_array_add(order_apps, app);
    return t;
}

static void set_layer(Bar *bar)
{
    gtk_layer_set_layer(bar->window, start_covers_screen() ? GTK_LAYER_SHELL_LAYER_OVERLAY
                                     : bar->fullscreen ? GTK_LAYER_SHELL_LAYER_BOTTOM : GTK_LAYER_SHELL_LAYER_TOP);
}

static void update_tasks(gpointer data)
{
    Bar *bar = data;
    g_autoptr(GHashTable) want = g_hash_table_new(g_str_hash, g_str_equal);
    g_autoptr(GPtrArray) order = g_ptr_array_new();
    g_autoptr(GPtrArray) order_apps = g_ptr_array_new();
    g_autoptr(GHashTable) wanted_windows =
        g_hash_table_new_full(g_direct_hash, g_direct_equal, NULL, (GDestroyNotify)g_ptr_array_unref);
    gboolean fullscreen = FALSE;
    g_auto(GStrv) pins = g_settings_get_strv(andesite_settings(), "taskbar-pins");
    for (char **p = pins; *p; p++) {
        GDesktopAppInfo *app = pin_app(*p);
        if (app)
            wanted_task(bar, want, order, order_apps, g_app_info_get_id(G_APP_INFO(app)), app);
    }
    GListModel *list = windows_list();
    guint count = g_list_model_get_n_items(list);
    for (guint i = 0; i < count; i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(list, i);
        const char *app_id = shell_window_app_id(w);
        GDesktopAppInfo *app = window_app(app_id);
        Task *t = wanted_task(bar, want, order, order_apps, app ? g_app_info_get_id(G_APP_INFO(app)) : *app_id ? app_id : "window", app);
        GPtrArray *wl = g_hash_table_lookup(wanted_windows, t);
        if (!wl) {
            wl = g_ptr_array_new();
            g_hash_table_insert(wanted_windows, t, wl);
        }
        g_ptr_array_add(wl, w); /* borrowed: the store keeps every window alive */
        fullscreen |= shell_window_is_fullscreen(w) && shell_window_is_active(w);
    }

    GtkWidget *last = NULL;
    gboolean membership_changed = FALSE;
    for (guint i = 0; i < order->len; i++) {
        Task *t = order->pdata[i];
        GDesktopAppInfo *app = order_apps->pdata[i];
        GPtrArray *wl = g_hash_table_lookup(wanted_windows, t);
        guint nwin = wl ? wl->len : 0;
        gboolean windows_changed = t->windows->len != nwin;
        if (!windows_changed && nwin)
            for (guint j = 0; j < nwin; j++)
                if (t->windows->pdata[j] != wl->pdata[j]) {
                    windows_changed = TRUE;
                    break;
                }
        gboolean app_changed = !t->initialized || t->app != app;
        gboolean active = FALSE;
        for (guint j = 0; j < nwin; j++)
            active |= shell_window_is_active(wl->pdata[j]);
        gboolean running = nwin > 0, several = nwin > 1;

        if (gtk_widget_get_prev_sibling(t->button) != last)
            gtk_box_reorder_child_after(GTK_BOX(bar->tasks), t->button, last);
        last = t->button;

        if (!t->initialized)
            membership_changed = TRUE;
        if (windows_changed) {
            g_ptr_array_set_size(t->windows, 0);
            for (guint j = 0; j < nwin; j++)
                g_ptr_array_add(t->windows, g_object_ref(wl->pdata[j]));
        }
        if (app_changed) {
            g_set_object(&t->app, app);
            apps_set_image(GTK_IMAGE(t->image), t->app);
        }
        if (running && t->launch_id) {
            g_source_remove(t->launch_id);
            launch_over(t);
        }
        if (t->running != running) {
            set_class(t->button, "running", running);
            t->running = running;
        }
        if (t->several != several) {
            set_class(t->button, "several", several);
            t->several = several;
        }
        if (t->active != active) {
            set_class(t->button, "active", active);
            t->active = active;
        }
        gboolean want_tooltip = !running && !bar->dock;
        if (t->has_tooltip != want_tooltip || (want_tooltip && app_changed)) {
            if (want_tooltip)
                gtk_widget_set_tooltip_text(t->button, task_name(t));
            else
                gtk_widget_set_has_tooltip(t->button, FALSE);
            t->has_tooltip = want_tooltip;
        }
        if (!t->initialized || app_changed)
            gtk_accessible_update_property(GTK_ACCESSIBLE(t->button), GTK_ACCESSIBLE_PROPERTY_LABEL, task_name(t), -1);
        t->initialized = TRUE;
        if (t->preview) {
            if (!t->label && !running)
                preview_close(t);
            else if (!t->label && windows_changed)
                preview_fill(t);
            else if (!preview_refresh(t))
                preview_fill(t);
        }
    }

    GHashTableIter it;
    gpointer key, task;
    g_hash_table_iter_init(&it, bar->by_key);
    while (g_hash_table_iter_next(&it, &key, &task)) {
        if (!g_hash_table_contains(want, key)) {
            membership_changed = TRUE;
            g_hash_table_iter_remove(&it);
        }
    }

    if (bar->fullscreen != fullscreen) {
        bar->fullscreen = fullscreen;
        set_layer(bar);
    }
    if (bar->dock && membership_changed) /* as wide as it needs, also with fewer programs than before */
        gtk_window_set_default_size(bar->window, 1, bar->height);
}

/* --- The bar -------------------------------------------------------------- */

static void on_start(GtkButton *b, Bar *bar) { start_toggle(bar->monitor); }
static void on_corner(GtkButton *b, Bar *bar) { windows_show_desktop(); }
static void on_trash(GtkButton *b, Bar *bar) { panels_close_all(); andesite_launch("org.andesite.Files.desktop", "trash:///"); }
static void on_empty(GtkGestureClick *g, int n, double x, double y, Bar *bar) { panels_close_all(); }

static void update_open(gpointer data)
{
    Bar *bar = data;
    set_class(bar->start, "open", start_is_open());
    set_layer(bar);
}

static void layout(Bar *bar)
{
    set_class(GTK_WIDGET(bar->window), "opaque", !g_settings_get_boolean(andesite_settings(), "transparency"));
    set_class(GTK_WIDGET(bar->window), "magnify", g_settings_get_boolean(andesite_settings(), "dock-magnify"));
    if (bar->dock)
        return;
    g_autofree char *align = g_settings_get_string(andesite_settings(), "taskbar-align");
    gboolean center = g_str_equal(align, "center");
    GtkWidget *middle = gtk_widget_get_parent(bar->tasks);
    g_object_ref(middle);
    gtk_center_box_set_start_widget(GTK_CENTER_BOX(bar->box), NULL);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar->box), NULL);
    if (center) gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar->box), middle);
    else gtk_center_box_set_start_widget(GTK_CENTER_BOX(bar->box), middle);
    g_object_unref(middle);
}

/* --- Automatic hiding: the bar slides below the edge and leaves two pixels --- */

static void set_hidden(Bar *bar, gboolean hidden)
{
    gtk_layer_set_margin(bar->window, GTK_LAYER_SHELL_EDGE_BOTTOM, hidden ? -(bar->height - 2) : 0);
}

static gboolean hide_now(gpointer data)
{
    Bar *bar = data;
    bar->reveal_id = 0;
    if (start_is_open() || quick_is_open() || center_is_open())
        bar->reveal_id = g_timeout_add(500, hide_now, bar);
    else
        set_hidden(bar, TRUE);
    return G_SOURCE_REMOVE;
}

static void on_bar_enter(GtkEventControllerMotion *c, double x, double y, Bar *bar)
{
    g_clear_handle_id(&bar->reveal_id, g_source_remove);
    set_hidden(bar, FALSE);
}

static void on_bar_leave(GtkEventControllerMotion *c, Bar *bar)
{
    if (g_settings_get_boolean(andesite_settings(), "taskbar-autohide") && !bar->reveal_id)
        bar->reveal_id = g_timeout_add(600, hide_now, bar);
}

static void autohide(Bar *bar)
{
    gboolean hide = g_settings_get_boolean(andesite_settings(), "taskbar-autohide");
    gtk_layer_set_exclusive_zone(bar->window, hide ? 0 : bar->dock ? dock_zone() : bar->height);
    set_hidden(bar, hide);
}

/* The icon before the one under the pointer; what comes after it, the stylesheet finds by itself. */
static void on_shelf_motion(GtkEventControllerMotion *c, double x, double y, Bar *bar)
{
    GtkWidget *hit = gtk_widget_pick(bar->box, x, y, GTK_PICK_DEFAULT), *before = NULL;
    while (hit && !gtk_widget_has_css_class(hit, "task"))
        hit = gtk_widget_get_parent(hit);
    if (hit)
        before = gtk_widget_get_prev_sibling(hit);
    for (GtkWidget *b = gtk_widget_get_first_child(bar->tasks); b; b = gtk_widget_get_next_sibling(b))
        set_class(b, "near", b == before);
}

static void on_shelf_leave(GtkEventControllerMotion *c, Bar *bar) { on_shelf_motion(c, -1, -1, bar); }

static void on_setting(GSettings *s, const char *key, Bar *bar)
{
    if (g_str_equal(key, "taskbar-pins")) update_tasks(bar);
    else if (g_str_equal(key, "taskbar-align") || g_str_equal(key, "transparency") || g_str_equal(key, "dock-magnify")) layout(bar);
    else if (g_str_equal(key, "taskbar-autohide")) autohide(bar);
}

static void bar_free(gpointer data, GObject *window)
{
    Bar *bar = data;
    g_clear_handle_id(&bar->reveal_id, g_source_remove);
    g_hash_table_unref(bar->by_key);
    g_ptr_array_remove(bars, bar);
}

static void on_window_destroy(GtkWidget *w, Bar *bar)
{
    g_signal_handlers_disconnect_by_data(andesite_settings(), bar);
    g_hash_table_remove_all(bar->by_key);
}

/* The dock names its icons above them: a tooltip would lie on the icon and take the click. */
static GtkWidget *side_label;

static void on_side_leave(GtkEventControllerMotion *c, gpointer data)
{
    GtkWidget *p = g_steal_pointer(&side_label);
    if (p)
        gtk_widget_unparent(p);
}

static void on_side_unmap(GtkWidget *button, gpointer data)
{
    if (side_label && gtk_widget_get_parent(side_label) == button)
        on_side_leave(NULL, NULL);
}

static void on_side_enter(GtkEventControllerMotion *c, double x, double y, const char *name)
{
    on_side_leave(NULL, NULL);
    preview_close_others(NULL);
    side_label = gtk_popover_new();
    gtk_widget_add_css_class(side_label, "dock-label");
    gtk_popover_set_child(GTK_POPOVER(side_label), gtk_label_new(name));
    gtk_popover_set_autohide(GTK_POPOVER(side_label), FALSE);
    gtk_popover_set_has_arrow(GTK_POPOVER(side_label), FALSE);
    gtk_popover_set_position(GTK_POPOVER(side_label), GTK_POS_TOP);
    gtk_popover_set_offset(GTK_POPOVER(side_label), 0, -DOCK_ROOM / 2);
    gtk_widget_set_parent(side_label, gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(c)));
    gtk_popover_popup(GTK_POPOVER(side_label));
}

static GtkWidget *side_button(Bar *bar, const char *icon, const char *name, GCallback clicked)
{
    GtkWidget *b = gtk_button_new(), *image = gtk_image_new_from_icon_name(icon);
    gtk_image_set_pixel_size(GTK_IMAGE(image), bar->dock ? dock_size() : 28);
    gtk_widget_add_css_class(image, "icon");
    gtk_button_set_child(GTK_BUTTON(b), image);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_add_css_class(b, "task");
    if (bar->dock) {
        GtkEventController *motion = gtk_event_controller_motion_new();
        g_signal_connect(motion, "enter", G_CALLBACK(on_side_enter), (gpointer)name);
        g_signal_connect(motion, "leave", G_CALLBACK(on_side_leave), NULL);
        gtk_widget_add_controller(b, motion);
        g_signal_connect(b, "unmap", G_CALLBACK(on_side_unmap), NULL);
    } else {
        gtk_widget_set_tooltip_text(b, name);
    }
    andesite_label(b, name);
    g_signal_connect(b, "clicked", clicked, bar);
    return b;
}

static void taskbar_fill(Bar *bar)
{
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    bar->height = TASKBAR_HEIGHT;
    bar->box = gtk_center_box_new();
    GtkWidget *middle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    bar->start = side_button(bar, "org.andesite.Start", "Start", G_CALLBACK(on_start));
    gtk_widget_add_css_class(bar->start, "start-button");
    bar->tasks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(middle), bar->start);
    gtk_box_append(GTK_BOX(middle), bar->tasks);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar->box), middle);

    GtkWidget *end = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2), *corner = gtk_button_new();
    gtk_widget_add_css_class(corner, "flat");
    gtk_widget_add_css_class(corner, "corner");
    gtk_widget_set_tooltip_text(corner, "Show desktop");
    g_signal_connect(corner, "clicked", G_CALLBACK(on_corner), bar);
    gtk_box_append(GTK_BOX(end), tray_new(18));
    gtk_box_append(GTK_BOX(end), status_new(bar->monitor, FALSE));
    gtk_box_append(GTK_BOX(end), corner);
    gtk_center_box_set_end_widget(GTK_CENTER_BOX(bar->box), end);
}

static void dock_fill(Bar *bar)
{
    bar->height = dock_zone() + DOCK_ROOM;
    bar->box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(bar->box, "shelf");
    gtk_widget_set_valign(bar->box, GTK_ALIGN_END);
    bar->start = side_button(bar, "org.andesite.Launcher", "All apps", G_CALLBACK(on_start));
    bar->tasks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_append(GTK_BOX(bar->box), bar->start);
    gtk_box_append(GTK_BOX(bar->box), bar->tasks);
    gtk_box_append(GTK_BOX(bar->box), tray_new(dock_size()));
    gtk_box_append(GTK_BOX(bar->box), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    gtk_box_append(GTK_BOX(bar->box), side_button(bar, "user-trash", "Trash", G_CALLBACK(on_trash)));
    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_shelf_motion), bar);
    g_signal_connect(motion, "motion", G_CALLBACK(on_shelf_motion), bar);
    g_signal_connect(motion, "leave", G_CALLBACK(on_shelf_leave), bar);
    gtk_widget_add_controller(bar->box, motion);
}

static void bar_new(GdkMonitor *monitor)
{
    Bar *bar = g_new0(Bar, 1);
    bar->monitor = monitor;
    bar->dock = andesite_is_dock_style();
    bar->by_key = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, task_free);
    bar->window = layer_window_new(bar->dock ? "dock" : "taskbar", bar->dock ? "Dock" : "Taskbar", GTK_LAYER_SHELL_LAYER_TOP, monitor);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    if (bar->dock) dock_fill(bar);
    else taskbar_fill(bar);
    gtk_widget_set_size_request(GTK_WIDGET(bar->window), -1, bar->height);
    gtk_window_set_child(bar->window, bar->box);
    add_click(GTK_WIDGET(bar->window), GDK_BUTTON_PRIMARY, G_CALLBACK(on_empty), bar);

    GtkEventController *motion = gtk_event_controller_motion_new();
    g_signal_connect(motion, "enter", G_CALLBACK(on_bar_enter), bar);
    g_signal_connect(motion, "leave", G_CALLBACK(on_bar_leave), bar);
    gtk_widget_add_controller(GTK_WIDGET(bar->window), motion);

    g_ptr_array_add(bars, bar);
    g_signal_connect(bar->window, "destroy", G_CALLBACK(on_window_destroy), bar);
    g_object_weak_ref(G_OBJECT(bar->window), bar_free, bar);
    layout(bar);
    autohide(bar);
    g_signal_connect(andesite_settings(), "changed", G_CALLBACK(on_setting), bar);
    windows_watch(bar->window, update_tasks, bar);
    apps_watch(bar->window, update_tasks, bar);
    panels_watch(bar->window, update_open, bar);
    gtk_window_present(bar->window);
}

/* Another style, or another size of the dock: new bars on the same screens. */
static void rebuild(void)
{
    g_autoptr(GPtrArray) old = g_ptr_array_new();
    for (guint i = 0; i < bars->len; i++)
        g_ptr_array_add(old, ((Bar *)bars->pdata[i])->window);
    for (guint i = 0; i < old->len; i++)
        gtk_window_destroy(old->pdata[i]);
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    for (guint i = 0; i < g_list_model_get_n_items(monitors); i++) {
        g_autoptr(GdkMonitor) m = g_list_model_get_item(monitors, i);
        bar_new(m);
    }
}

static void on_style(GSettings *s, const char *key, gpointer data) { rebuild(); }

static gboolean on_size_settled(gpointer id)
{
    *(guint *)id = 0;
    if (andesite_is_dock_style())
        rebuild();
    return G_SOURCE_REMOVE;
}

static void on_size(GSettings *s, const char *key, gpointer data)
{
    static guint id; /* a slider sends many */
    g_clear_handle_id(&id, g_source_remove);
    id = g_timeout_add(150, on_size_settled, &id);
}

void taskbar_init(void)
{
    bars = g_ptr_array_new_with_free_func(g_free);
    tray_init();
    g_signal_connect(g_app_info_monitor_get(), "changed", G_CALLBACK(clear_app_cache), NULL);
    monitors_each(bar_new);
    g_signal_connect(andesite_settings(), "changed::desktop-style", G_CALLBACK(on_style), NULL);
    g_signal_connect(andesite_settings(), "changed::dock-size", G_CALLBACK(on_size), NULL);
}
