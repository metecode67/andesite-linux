/* The taskbar: Start, pinned and running programs, status, clock, show desktop. */
#include "shell.h"

typedef struct Bar Bar;

typedef struct {
    Bar *bar;
    char *key;                 /* desktop ID, or the app ID of a window without one */
    GDesktopAppInfo *app;      /* may be NULL */
    GtkWidget *button, *image, *mark;
    GPtrArray *windows;        /* ShellWindow */
    GtkWidget *preview;        /* popover while open */
    GCancellable *cancel;
    guint hover_id;
} Task;

struct Bar {
    GtkWindow *window;
    GdkMonitor *monitor;
    GtkWidget *box, *start, *tasks, *status, *clock_button, *time, *date, *badge;
    GtkWidget *network, *volume, *battery, *battery_text, *dnd;
    GHashTable *by_key;        /* key -> Task */
    guint reveal_id;
};

static GPtrArray *bars;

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

static void on_thumbnail(GdkTexture *texture, gpointer data)
{
    if (!texture)
        return;
    GtkWidget *picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(texture));
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_CONTAIN);
    gtk_widget_set_size_request(picture, 208, 124);
    gtk_box_append(GTK_BOX(data), picture);
}

static void preview_fill(Task *t)
{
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
        gtk_widget_set_size_request(box, 208, -1);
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
        gtk_box_append(GTK_BOX(row), overlay);
        if (t->windows->len <= 5)
            screenshot_window(w, t->cancel, on_thumbnail, box);
    }
    gtk_popover_set_child(GTK_POPOVER(t->preview), row);
}

static void preview_open(Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    if (t->preview || !t->windows->len)
        return;
    preview_close_others(t);
    t->preview = gtk_popover_new();
    gtk_widget_add_css_class(t->preview, "previews");
    gtk_popover_set_autohide(GTK_POPOVER(t->preview), FALSE);
    gtk_popover_set_has_arrow(GTK_POPOVER(t->preview), FALSE);
    gtk_popover_set_position(GTK_POPOVER(t->preview), GTK_POS_TOP);
    gtk_popover_set_offset(GTK_POPOVER(t->preview), 0, -6);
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
        preview_open(t);
    return G_SOURCE_REMOVE;
}

static void on_enter(GtkEventControllerMotion *c, double x, double y, Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    if (!t->preview && t->windows->len)
        t->hover_id = g_timeout_add(420, on_hover_timeout, t);
}

/* --- Programs ------------------------------------------------------------- */

static void on_task(GtkButton *b, Task *t)
{
    g_clear_handle_id(&t->hover_id, g_source_remove);
    panels_close_all();
    if (!t->windows->len) {
        if (t->app)
            apps_launch(t->app, NULL);
        return;
    }
    if (t->windows->len > 1) {
        if (t->preview)
            preview_close(t);
        else
            preview_open(t);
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
    gtk_box_remove(GTK_BOX(t->bar->tasks), t->button);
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

static Task *task_new(Bar *bar, const char *key, GDesktopAppInfo *app)
{
    Task *t = g_new0(Task, 1);
    t->bar = bar;
    t->key = g_strdup(key);
    t->windows = g_ptr_array_new_with_free_func(g_object_unref);
    t->button = gtk_button_new();
    gtk_widget_add_css_class(t->button, "task");
    gtk_widget_add_css_class(t->button, "flat");
    GtkWidget *overlay = gtk_overlay_new();
    t->image = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(t->image), 28);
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

static void set_class(GtkWidget *w, const char *class, gboolean on)
{
    if (on) gtk_widget_add_css_class(w, class);
    else gtk_widget_remove_css_class(w, class);
}

static void task_update(Task *t, GDesktopAppInfo *app)
{
    gboolean active = FALSE;
    g_set_object(&t->app, app);
    apps_set_image(GTK_IMAGE(t->image), t->app);
    for (guint i = 0; i < t->windows->len; i++)
        active |= shell_window_is_active(t->windows->pdata[i]);
    set_class(t->button, "running", t->windows->len > 0);
    set_class(t->button, "several", t->windows->len > 1);
    set_class(t->button, "active", active);
    const char *name = t->app ? g_app_info_get_display_name(G_APP_INFO(t->app)) : t->key;
    if (!t->windows->len)
        gtk_widget_set_tooltip_text(t->button, name);
    else
        gtk_widget_set_has_tooltip(t->button, FALSE);
    gtk_accessible_update_property(GTK_ACCESSIBLE(t->button), GTK_ACCESSIBLE_PROPERTY_LABEL, name, -1);
    if (t->preview) {
        if (t->windows->len) preview_fill(t);
        else preview_close(t);
    }
}

static Task *bar_task(Bar *bar, GHashTable *seen, const char *key, GDesktopAppInfo *app, GtkWidget **last)
{
    Task *t = g_hash_table_lookup(bar->by_key, key);
    if (!t) {
        t = task_new(bar, key, app);
        g_hash_table_insert(bar->by_key, t->key, t);
    }
    if (g_hash_table_add(seen, t->key)) {
        g_ptr_array_set_size(t->windows, 0);
        g_set_object(&t->app, app);
        gtk_box_reorder_child_after(GTK_BOX(bar->tasks), t->button, *last);
        *last = t->button;
    }
    return t;
}

static void update_tasks(gpointer data)
{
    Bar *bar = data;
    g_autoptr(GHashTable) seen = g_hash_table_new(g_str_hash, g_str_equal);
    GtkWidget *last = NULL;
    gboolean fullscreen = FALSE;
    g_auto(GStrv) pins = g_settings_get_strv(andesite_settings(), "taskbar-pins");
    for (char **p = pins; *p; p++) {
        GDesktopAppInfo *app = apps_get(*p);
        if (app)
            bar_task(bar, seen, g_app_info_get_id(G_APP_INFO(app)), app, &last);
    }
    GListModel *list = windows_list();
    for (guint i = 0; i < g_list_model_get_n_items(list); i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(list, i);
        const char *app_id = shell_window_app_id(w);
        GDesktopAppInfo *app = apps_for_window(app_id);
        Task *t = bar_task(bar, seen, app ? g_app_info_get_id(G_APP_INFO(app)) : *app_id ? app_id : "window", app, &last);
        g_ptr_array_add(t->windows, g_object_ref(w));
        fullscreen |= shell_window_is_fullscreen(w) && shell_window_is_active(w);
    }
    GHashTableIter it;
    gpointer key, task;
    g_hash_table_iter_init(&it, bar->by_key);
    while (g_hash_table_iter_next(&it, &key, &task)) {
        if (g_hash_table_contains(seen, key))
            task_update(task, ((Task *)task)->app);
        else
            g_hash_table_iter_remove(&it);
    }
    gtk_layer_set_layer(bar->window, fullscreen ? GTK_LAYER_SHELL_LAYER_BOTTOM : GTK_LAYER_SHELL_LAYER_TOP);
}

/* --- Status and clock ----------------------------------------------------- */

static const char *network_icon(void)
{
    g_autofree char *state = andesite_get_string("Network", "State", "offline");
    g_autofree char *type = andesite_get_string("Network", "PrimaryType", "");
    if (g_str_equal(state, "connecting"))
        return "network-wireless-acquiring-symbolic";
    if (g_str_equal(type, "ethernet"))
        return g_str_equal(state, "limited") ? "network-wired-no-route-symbolic" : "network-wired-symbolic";
    if (g_str_equal(type, "wifi"))
        return andesite_wifi_icon((guint)andesite_get_int("Network", "Strength", 0), TRUE);
    return "network-offline-symbolic";
}

static void update_status(gpointer data)
{
    Bar *bar = data;
    gtk_image_set_from_icon_name(GTK_IMAGE(bar->network), network_icon());

    AndesiteAudioNode out;
    gboolean sound = andesite_audio_get_default(andesite_audio_get(), ANDESITE_AUDIO_OUTPUT, &out);
    gtk_widget_set_visible(bar->volume, sound);
    if (sound)
        gtk_image_set_from_icon_name(GTK_IMAGE(bar->volume), andesite_volume_icon(out.volume, out.muted));

    gboolean battery = andesite_get_bool("Power", "BatteryPresent", FALSE);
    gtk_widget_set_visible(bar->battery, battery);
    gtk_widget_set_visible(bar->battery_text, battery && g_settings_get_boolean(andesite_settings(), "show-battery-percent"));
    if (battery) {
        double percent = andesite_get_double("Power", "BatteryPercent", 0);
        g_autofree char *state = andesite_get_string("Power", "BatteryState", "unknown");
        g_autofree char *text = g_strdup_printf("%.0f%%", percent);
        gtk_image_set_from_icon_name(GTK_IMAGE(bar->battery), andesite_battery_icon(percent, state));
        gtk_label_set_text(GTK_LABEL(bar->battery_text), text);
        gboolean low = percent <= 10 && g_str_equal(state, "discharging");
        set_class(bar->battery, "error", low);
        set_class(bar->battery_text, "error", low);
    }
}

static void update_badge(gpointer data)
{
    Bar *bar = data;
    guint n = notify_unread();
    g_autofree char *text = n > 99 ? g_strdup("99+") : g_strdup_printf("%u", n);
    gtk_label_set_text(GTK_LABEL(bar->badge), text);
    gtk_widget_set_visible(bar->badge, n > 0);
    gtk_widget_set_visible(bar->dnd, g_settings_get_boolean(andesite_settings(), "do-not-disturb"));
}

static void update_clock(Bar *bar)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    gboolean h24 = g_settings_get_boolean(andesite_settings(), "clock-24h");
    gboolean seconds = g_settings_get_boolean(andesite_settings(), "clock-seconds");
    g_autofree char *time = g_date_time_format(now, h24 ? (seconds ? "%H:%M:%S" : "%H:%M") : (seconds ? "%-I:%M:%S %p" : "%-I:%M %p"));
    g_autofree char *date = g_date_time_format(now, "%a %-d %b");
    g_autofree char *full = g_date_time_format(now, "%A, %-d %B %Y");
    gtk_label_set_text(GTK_LABEL(bar->time), time);
    gtk_label_set_text(GTK_LABEL(bar->date), date);
    gtk_widget_set_tooltip_text(bar->clock_button, full);
}

/* Sleep until the next minute (or second) starts. */
static gboolean on_clock(gpointer data)
{
    for (guint i = 0; i < bars->len; i++)
        update_clock(bars->pdata[i]);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    guint ms = 1000 - g_date_time_get_microsecond(now) / 1000 + 5;
    if (!g_settings_get_boolean(andesite_settings(), "clock-seconds"))
        ms += (59 - g_date_time_get_second(now)) * 1000;
    static guint id;
    if (data) /* called for a changed setting: replace the pending timer */
        g_clear_handle_id(&id, g_source_remove);
    id = g_timeout_add(MIN(ms, 60000), on_clock, NULL);
    return G_SOURCE_REMOVE;
}

/* --- The bar -------------------------------------------------------------- */

static void on_start(GtkButton *b, Bar *bar) { start_toggle(bar->monitor); }
static void on_status(GtkButton *b, Bar *bar) { quick_toggle(bar->monitor); }
static void on_clock_button(GtkButton *b, Bar *bar) { center_toggle(bar->monitor); }
static void on_corner(GtkButton *b, Bar *bar) { windows_show_desktop(); }
static void on_empty(GtkGestureClick *g, int n, double x, double y, Bar *bar) { panels_close_all(); }

static gboolean on_volume_scroll(GtkEventControllerScroll *c, double dx, double dy, Bar *bar)
{
    AndesiteAudioNode out;
    if (!andesite_audio_get_default(andesite_audio_get(), ANDESITE_AUDIO_OUTPUT, &out))
        return FALSE;
    andesite_audio_set_volume(andesite_audio_get(), out.id, CLAMP(out.volume - dy * 0.05, 0, 1));
    return TRUE;
}

static void update_open(gpointer data)
{
    Bar *bar = data;
    set_class(bar->start, "open", start_is_open());
    set_class(bar->status, "open", quick_is_open());
    set_class(bar->clock_button, "open", center_is_open());
}

static void layout(Bar *bar)
{
    g_autofree char *align = g_settings_get_string(andesite_settings(), "taskbar-align");
    gboolean center = g_str_equal(align, "center");
    GtkWidget *middle = gtk_widget_get_parent(bar->tasks);
    g_object_ref(middle);
    gtk_center_box_set_start_widget(GTK_CENTER_BOX(bar->box), NULL);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar->box), NULL);
    if (center) gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar->box), middle);
    else gtk_center_box_set_start_widget(GTK_CENTER_BOX(bar->box), middle);
    g_object_unref(middle);
    set_class(GTK_WIDGET(bar->window), "opaque", !g_settings_get_boolean(andesite_settings(), "transparency"));
}

/* --- Automatic hiding: the bar slides below the edge and leaves two pixels --- */

static void set_hidden(Bar *bar, gboolean hidden)
{
    gtk_layer_set_margin(bar->window, GTK_LAYER_SHELL_EDGE_BOTTOM, hidden ? -(TASKBAR_HEIGHT - 2) : 0);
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
    gtk_layer_set_exclusive_zone(bar->window, hide ? 0 : TASKBAR_HEIGHT);
    set_hidden(bar, hide);
}

static void on_setting(GSettings *s, const char *key, Bar *bar)
{
    if (g_str_equal(key, "taskbar-pins")) update_tasks(bar);
    else if (g_str_equal(key, "taskbar-align") || g_str_equal(key, "transparency")) layout(bar);
    else if (g_str_equal(key, "taskbar-autohide")) autohide(bar);
    else if (g_str_equal(key, "show-battery-percent")) update_status(bar);
    else if (g_str_equal(key, "do-not-disturb")) update_badge(bar);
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
    g_signal_handlers_disconnect_by_data(andesite_audio_get(), bar);
    g_hash_table_remove_all(bar->by_key);
}

static GtkWidget *status_icon(GtkWidget *box)
{
    GtkWidget *i = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(i), 16);
    gtk_box_append(GTK_BOX(box), i);
    return i;
}

static void bar_new(GdkMonitor *monitor)
{
    Bar *bar = g_new0(Bar, 1);
    bar->monitor = monitor;
    bar->by_key = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, task_free);
    bar->window = layer_window_new("taskbar", "Taskbar", GTK_LAYER_SHELL_LAYER_TOP, monitor);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(bar->window, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_widget_set_size_request(GTK_WIDGET(bar->window), -1, TASKBAR_HEIGHT);

    bar->box = gtk_center_box_new();
    GtkWidget *middle = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    bar->start = gtk_button_new();
    GtkWidget *logo = gtk_image_new_from_icon_name("org.andesite.Start");
    gtk_image_set_pixel_size(GTK_IMAGE(logo), 28);
    gtk_button_set_child(GTK_BUTTON(bar->start), logo);
    gtk_widget_add_css_class(bar->start, "flat");
    gtk_widget_add_css_class(bar->start, "task");
    gtk_widget_add_css_class(bar->start, "start-button");
    gtk_widget_set_tooltip_text(bar->start, "Start");
    g_signal_connect(bar->start, "clicked", G_CALLBACK(on_start), bar);
    bar->tasks = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(middle), bar->start);
    gtk_box_append(GTK_BOX(middle), bar->tasks);
    gtk_center_box_set_center_widget(GTK_CENTER_BOX(bar->box), middle);

    GtkWidget *end = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
    GtkWidget *icons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    bar->network = status_icon(icons);
    bar->volume = status_icon(icons);
    GtkWidget *power = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    bar->battery = status_icon(power);
    bar->battery_text = gtk_label_new(NULL);
    gtk_widget_add_css_class(bar->battery_text, "numeric");
    gtk_box_append(GTK_BOX(power), bar->battery_text);
    gtk_box_append(GTK_BOX(icons), power);
    bar->status = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(bar->status), icons);
    gtk_widget_add_css_class(bar->status, "flat");
    gtk_widget_add_css_class(bar->status, "status");
    gtk_accessible_update_property(GTK_ACCESSIBLE(bar->status), GTK_ACCESSIBLE_PROPERTY_LABEL, "Quick settings", -1);
    g_signal_connect(bar->status, "clicked", G_CALLBACK(on_status), bar);
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_volume_scroll), bar);
    gtk_widget_add_controller(bar->status, scroll);

    GtkWidget *clock = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    bar->time = gtk_label_new(NULL);
    bar->date = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(bar->time), 1);
    gtk_label_set_xalign(GTK_LABEL(bar->date), 1);
    gtk_widget_add_css_class(bar->time, "time");
    gtk_widget_add_css_class(bar->date, "date");
    gtk_box_append(GTK_BOX(texts), bar->time);
    gtk_box_append(GTK_BOX(texts), bar->date);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    bar->dnd = gtk_image_new_from_icon_name("notifications-disabled-symbolic");
    bar->badge = gtk_label_new(NULL);
    gtk_widget_add_css_class(bar->badge, "badge");
    gtk_widget_set_valign(bar->badge, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(clock), texts);
    gtk_box_append(GTK_BOX(clock), bar->dnd);
    gtk_box_append(GTK_BOX(clock), bar->badge);
    bar->clock_button = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(bar->clock_button), clock);
    gtk_widget_add_css_class(bar->clock_button, "flat");
    gtk_widget_add_css_class(bar->clock_button, "status");
    g_signal_connect(bar->clock_button, "clicked", G_CALLBACK(on_clock_button), bar);

    GtkWidget *corner = gtk_button_new();
    gtk_widget_add_css_class(corner, "flat");
    gtk_widget_add_css_class(corner, "corner");
    gtk_widget_set_tooltip_text(corner, "Show desktop");
    g_signal_connect(corner, "clicked", G_CALLBACK(on_corner), bar);
    gtk_box_append(GTK_BOX(end), bar->status);
    gtk_box_append(GTK_BOX(end), bar->clock_button);
    gtk_box_append(GTK_BOX(end), corner);
    gtk_center_box_set_end_widget(GTK_CENTER_BOX(bar->box), end);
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
    andesite_watch("Network", bar->window, update_status, bar);
    andesite_watch("Power", bar->window, update_status, bar);
    g_signal_connect_swapped(andesite_audio_get(), "changed", G_CALLBACK(update_status), bar);
    notify_watch(bar->window, update_badge, bar);
    panels_watch(bar->window, update_open, bar);
    update_clock(bar);
    gtk_window_present(bar->window);
}

static void on_clock_setting(GSettings *s, const char *key, gpointer data)
{
    if (g_str_has_prefix(key, "clock-"))
        on_clock(s);
}

void taskbar_init(void)
{
    bars = g_ptr_array_new_with_free_func(g_free);
    monitors_each(bar_new);
    g_signal_connect(andesite_settings(), "changed", G_CALLBACK(on_clock_setting), NULL);
    on_clock(NULL);
}
