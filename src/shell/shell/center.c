/* Calendar and notification history, opened from the clock. */
#include "shell.h"

static Panel *panel;
static GtkWidget *list, *empty, *clear_button, *calendar, *day, *date, *quiet;
static gboolean history_bound;
static guint bind_id;

gboolean center_is_open(void) { return panel && panel_is_open(panel); }
void center_toggle(GdkMonitor *monitor) { panel_toggle(panel, monitor); }

static GtkWidget *card(gpointer item, gpointer data)
{
    GtkWidget *row = gtk_list_box_row_new(), *c = notify_card_new(item, FALSE);
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), c);
    andesite_label(row, g_object_get_data(G_OBJECT(c), "spoken"));
    return row;
}

static void refresh_cards(void)
{
    for (guint i = 0; i < g_list_model_get_n_items(notify_history()); i++) {
        g_autoptr(ShellNotification) n = g_list_model_get_item(notify_history(), i);
        notify_card_refresh(gtk_list_box_row_get_child(gtk_list_box_get_row_at_index(GTK_LIST_BOX(list), (int)i)), n);
    }
}

/* The rows (and their cards) only exist while the panel is open, and are built when the panel
 * has been shown rather than before its first frame. */
static gboolean bind_history(gpointer data)
{
    bind_id = 0;
    if (!center_is_open() || history_bound)
        return G_SOURCE_REMOVE;
    gtk_list_box_bind_model(GTK_LIST_BOX(list), notify_history(), card, NULL, NULL);
    history_bound = TRUE;
    refresh_cards();
    return G_SOURCE_REMOVE;
}

static void on_closed(gpointer p)
{
    g_clear_handle_id(&bind_id, g_source_remove);
    if (history_bound) {
        gtk_list_box_bind_model(GTK_LIST_BOX(list), NULL, NULL, NULL, NULL);
        history_bound = FALSE;
    }
}

static void on_items(GListModel *m, guint at, guint removed, guint added, gpointer data)
{
    gboolean any = g_list_model_get_n_items(m) > 0;
    gtk_widget_set_visible(empty, !any);
    gtk_widget_set_visible(gtk_widget_get_ancestor(list, GTK_TYPE_SCROLLED_WINDOW), any);
    gtk_widget_set_sensitive(clear_button, any);
}

static void on_clear(GtkButton *b, gpointer data) { notify_clear(); }
static void show_today(GDateTime *now)
{
#if GTK_CHECK_VERSION(4, 20, 0)
    gtk_calendar_set_date(GTK_CALENDAR(calendar), now);
#else
    gtk_calendar_select_day(GTK_CALENDAR(calendar), now);
#endif
}

/* GTK's calendar tells a screen reader nothing: neither what it is, nor which day or month is chosen in it. */
static void say_date(const char *format)
{
    if (!gtk_widget_has_focus(calendar))
        return;
    g_autoptr(GDateTime) chosen = gtk_calendar_get_date(GTK_CALENDAR(calendar));
    g_autofree char *text = g_date_time_format(chosen, format);
    andesite_say(calendar, text);
}

static void on_day(void) { say_date("%A, %-d %B %Y"); }
static void on_month(void) { say_date("%B %Y"); }
static void on_calendar(void) { say_date("Calendar, %A, %-d %B %Y"); }

static void on_today(GtkButton *b, gpointer data)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    show_today(now);
}

static void on_opened(gpointer p)
{
    if (history_bound)
        refresh_cards();
    else if (!bind_id)
        bind_id = g_idle_add_full(G_PRIORITY_DEFAULT, bind_history, NULL, NULL);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *d = g_date_time_format(now, "%A"), *full = g_date_time_format(now, "%-d %B %Y");
    gtk_label_set_text(GTK_LABEL(day), d);
    gtk_label_set_text(GTK_LABEL(date), full);
    show_today(now);
    notify_mark_read();
}

void center_init(void)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *top = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_widget_set_size_request(root, 384, -1);
    gtk_widget_add_css_class(root, "center");
    gtk_widget_add_css_class(top, "center-body");

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *title = gtk_label_new("Notifications");
    gtk_label_set_xalign(GTK_LABEL(title), 0);
    gtk_widget_set_hexpand(title, TRUE);
    gtk_widget_add_css_class(title, "heading");
    quiet = gtk_toggle_button_new();
    gtk_button_set_icon_name(GTK_BUTTON(quiet), "notifications-disabled-symbolic");
    gtk_widget_add_css_class(quiet, "flat");
    gtk_widget_add_css_class(quiet, "circular");
    gtk_widget_set_tooltip_text(quiet, "Do not disturb");
    g_settings_bind(andesite_settings(), "do-not-disturb", quiet, "active", G_SETTINGS_BIND_DEFAULT);
    clear_button = gtk_button_new_with_label("Clear all");
    gtk_widget_add_css_class(clear_button, "flat");
    g_signal_connect(clear_button, "clicked", G_CALLBACK(on_clear), NULL);
    gtk_box_append(GTK_BOX(head), title);
    gtk_box_append(GTK_BOX(head), quiet);
    gtk_box_append(GTK_BOX(head), clear_button);
    gtk_box_append(GTK_BOX(top), head);

    empty = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    GtkWidget *icon = gtk_image_new_from_icon_name("preferences-system-notifications-symbolic"), *text = gtk_label_new("No new notifications");
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
    gtk_box_append(GTK_BOX(empty), icon);
    gtk_box_append(GTK_BOX(empty), text);
    gtk_widget_add_css_class(empty, "dim-label");
    gtk_widget_set_margin_top(empty, 28);
    gtk_widget_set_margin_bottom(empty, 28);
    gtk_box_append(GTK_BOX(top), empty);

    list = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(list, "history");
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 340);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    gtk_box_append(GTK_BOX(top), scroll);
    gtk_box_append(GTK_BOX(root), top);

    GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    GtkWidget *names = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *today = gtk_button_new_with_label("Today");
    gtk_widget_add_css_class(bottom, "footer");
    gtk_widget_add_css_class(bottom, "calendar-box");
    day = gtk_label_new(NULL);
    date = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(day), 0);
    gtk_label_set_xalign(GTK_LABEL(date), 0);
    gtk_widget_add_css_class(day, "dim-label");
    gtk_widget_add_css_class(date, "title-3");
    gtk_box_append(GTK_BOX(names), day);
    gtk_box_append(GTK_BOX(names), date);
    gtk_widget_set_hexpand(names, TRUE);
    gtk_widget_add_css_class(today, "flat");
    gtk_widget_set_valign(today, GTK_ALIGN_CENTER);
    g_signal_connect(today, "clicked", G_CALLBACK(on_today), NULL);
    gtk_box_append(GTK_BOX(line), names);
    gtk_box_append(GTK_BOX(line), today);
    calendar = gtk_calendar_new();
    andesite_label(calendar, "Calendar");
    g_signal_connect(calendar, "day-selected", G_CALLBACK(on_day), NULL);
    g_signal_connect(calendar, "notify::month", G_CALLBACK(on_month), NULL);
    g_signal_connect(calendar, "notify::year", G_CALLBACK(on_month), NULL);
    g_signal_connect(calendar, "notify::has-focus", G_CALLBACK(on_calendar), NULL);
    gtk_box_append(GTK_BOX(bottom), line);
    gtk_box_append(GTK_BOX(bottom), calendar);
    gtk_box_append(GTK_BOX(root), bottom);

    g_signal_connect(notify_history(), "items-changed", G_CALLBACK(on_items), NULL);
    on_items(notify_history(), 0, 0, 0, NULL);
    panel = panel_new("center", "Notifications and calendar", root, GTK_ALIGN_END, GTK_ALIGN_END, on_opened, on_closed);
}
