#include "settings.h"
#include "local-time.h"

static gboolean tick(gpointer label)
{
    g_autofree char *zone = andesite_get_string("Time", "Timezone", "UTC");
    g_autoptr(GTimeZone) tz = g_time_zone_new_identifier(zone);
    g_autoptr(GDateTime) now = tz ? g_date_time_new_now(tz) : g_date_time_new_now_local();
    g_autofree char *text = g_date_time_format(now, g_settings_get_boolean(andesite_settings(), "clock-24h") ? "%H:%M:%S" : "%l:%M:%S %p");
    g_autofree char *date = g_date_time_format(now, "%A, %e %B %Y");
    gtk_label_set_label(label, g_strstrip(text));
    gtk_label_set_label(g_object_get_data(label, "date"), date);
    return G_SOURCE_CONTINUE;
}

static void stop_clock_timer(GtkWidget *label)
{
    guint id = GPOINTER_TO_UINT(g_object_steal_data(G_OBJECT(label), "timer"));
    if (id)
        g_source_remove(id);
}

static void on_unmap_clock(GtkWidget *label, gpointer data)
{
    stop_clock_timer(label);
}

static void on_map_clock(GtkWidget *label, gpointer data)
{
    stop_clock_timer(label);
    tick(label);
    g_object_set_data(G_OBJECT(label), "timer", GUINT_TO_POINTER(g_timeout_add_seconds(1, tick, label)));
}

static void on_time_change(gpointer label)
{
    if (gtk_widget_get_mapped(label))
        tick(label);
}

static void on_clock_format(GSettings *settings, const char *key, gpointer label)
{
    (void)settings;
    (void)key;
    on_time_change(label);
}

static void update_ntp(gpointer row)
{
    adw_action_row_set_subtitle(row, !andesite_get_bool("Time", "Ntp", FALSE) ? "Off" :
        andesite_get_bool("Time", "Synchronized", FALSE) ? "The clock is right" : "Waiting for a time server");
    gtk_widget_set_visible(g_object_get_data(row, "manual"), !andesite_get_bool("Time", "Ntp", FALSE));
}

static void update_zone(gpointer row)
{
    g_autofree char *zone = andesite_get_string("Time", "Timezone", "UTC");
    adw_action_row_set_subtitle(row, g_strdelimit(zone, "_", ' '));
}

/* --- Time zone ------------------------------------------------------------ */

#define ZONE_TYPE_ITEM (zone_item_get_type())
G_DECLARE_FINAL_TYPE(ZoneItem, zone_item, ZONE, ITEM, GObject)
struct _ZoneItem {
    GObject parent_instance;
    char *zone;    /* "Europe/Berlin" */
    char *title;   /* "Berlin" */
    char *region;  /* "Europe" */
    char *fold;    /* casefolded shown name, for the search */
    char *offset;  /* "12:34 (+01:00)" */
    gboolean selected;
};
G_DEFINE_FINAL_TYPE(ZoneItem, zone_item, G_TYPE_OBJECT)

static void zone_item_finalize(GObject *object)
{
    ZoneItem *z = ZONE_ITEM(object);
    g_free(z->zone);
    g_free(z->title);
    g_free(z->region);
    g_free(z->fold);
    g_free(z->offset);
    G_OBJECT_CLASS(zone_item_parent_class)->finalize(object);
}

static void zone_item_class_init(ZoneItemClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = zone_item_finalize;
}

static void zone_item_init(ZoneItem *z) {}

/* The zone list is a long system file, so parse it in a thread and give the rows
 * to a list view that builds only the rows on screen, each working out its time
 * when it is shown. */
static void zone_load_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    const char *current = data;
    g_autofree char *text = NULL;
    if (!g_file_get_contents("/usr/share/zoneinfo/tzdata.zi", &text, NULL, NULL) &&
        !g_file_get_contents("/usr/share/zoneinfo/zone1970.tab", &text, NULL, NULL)) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The list of time zones is missing");
        return;
    }
    g_autoptr(GPtrArray) zones = g_ptr_array_new_with_free_func(g_free);
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        if ((i & 63) == 0 && g_task_return_error_if_cancelled(task))
            return;
        /* tzdata.zi: "Z Europe/Berlin ..." or "L TARGET LINK"; the .tab: "DE,DK\t+5230+01322\tEurope/Berlin" */
        g_auto(GStrv) f = g_strsplit(lines[i], strchr(lines[i], '\t') ? "\t" : " ", 4);
        const char *zone = g_strv_length(f) < 3 || *lines[i] == '#' ? NULL : f[0][0] == 'Z' && !f[0][1] ? f[1] : f[0][0] == 'L' && !f[0][1] ? f[2] : strchr(lines[i], '\t') ? f[2] : NULL;
        if (zone && (strchr(zone, '/') || g_str_equal(zone, "UTC")) && !g_str_has_prefix(zone, "Etc/") && !g_str_has_prefix(zone, "US/"))
            g_ptr_array_add(zones, g_strdup(zone));
    }
    g_ptr_array_sort_values(zones, (GCompareFunc)strcmp);
    GPtrArray *items = g_ptr_array_new_with_free_func(g_object_unref);
    for (guint i = 0; i < zones->len; i++) {
        if ((i & 15) == 0 && g_task_return_error_if_cancelled(task)) {
            g_ptr_array_unref(items);
            return;
        }
        const char *zone = zones->pdata[i];
        if (i && g_str_equal(zone, zones->pdata[i - 1]))
            continue;
        ZoneItem *item = g_object_new(ZONE_TYPE_ITEM, NULL);
        item->zone = g_strdup(zone);
        g_autofree char *shown = g_strdelimit(g_strdup(zone), "_", ' ');
        const char *slash = strrchr(shown, '/');
        item->title = g_strdup(slash ? slash + 1 : shown);
        item->region = slash ? g_strndup(shown, slash - shown) : g_strdup("");
        item->fold = g_utf8_casefold(shown, -1);
        item->selected = g_str_equal(zone, current);
        g_ptr_array_add(items, item);
    }
    g_task_return_pointer(task, items, (GDestroyNotify)g_ptr_array_unref);
}

typedef struct {
    GListStore *store;
    GtkFilter *filter;
    GtkSingleSelection *selection;
    char *needle;
} ZoneDialog;

static void zone_dialog_free(gpointer data)
{
    ZoneDialog *z = data;
    g_clear_object(&z->selection);
    g_clear_object(&z->filter);
    g_clear_object(&z->store);
    g_free(z->needle);
    g_free(z);
}

static gboolean zone_match(gpointer item, gpointer data)
{
    ZoneDialog *z = data;
    return !z->needle || !*z->needle || strstr(ZONE_ITEM(item)->fold, z->needle);
}

static void zone_search_changed(GtkSearchEntry *search, gpointer data)
{
    ZoneDialog *z = data;
    g_free(z->needle);
    const char *text = gtk_editable_get_text(GTK_EDITABLE(search));
    z->needle = *text ? g_utf8_casefold(text, -1) : NULL;
    gtk_filter_changed(z->filter, GTK_FILTER_CHANGE_DIFFERENT);
}

static void on_zone_row(GtkListView *view, guint position, gpointer dialog)
{
    ZoneDialog *z = g_object_get_data(G_OBJECT(dialog), "zone-dialog");
    g_autoptr(GObject) item = g_list_model_get_item(G_LIST_MODEL(z->selection), position);
    if (!item || !ZONE_IS_ITEM(item))
        return;
    GtkWidget *from = g_object_get_data(G_OBJECT(dialog), "from");
    andesite_run(from, "Time", "SetTimezone", g_variant_new("(s)", ZONE_ITEM(item)->zone), "Change the time zone");
    adw_dialog_close(dialog);
}

static void zone_row_update(GtkWidget *label, GtkListItem *item, ZoneItem *z, gboolean shown)
{
    if (shown && !z->offset) { /* only rows actually on screen need their time worked out */
        g_autoptr(GTimeZone) tz = g_time_zone_new_identifier(z->zone);
        g_autoptr(GDateTime) time = tz ? g_date_time_new_now(tz) : NULL;
        z->offset = time ? g_date_time_format(time, "%H:%M (%:z)") : g_strdup("");
    }
    g_autofree char *title = g_markup_escape_text(z->title, -1);
    g_autoptr(GString) detail = g_string_new(z->region);
    if (z->offset && *z->offset) {
        if (detail->len)
            g_string_append(detail, " · ");
        g_string_append(detail, z->offset);
    }
    if (z->selected)
        g_string_append(detail, " ✓");
    g_autofree char *escaped = g_markup_escape_text(detail->str, -1);
    g_autofree char *markup = g_strdup_printf("%s\n<span size=\"smaller\" alpha=\"70%%\">%s</span>", title, escaped);
    gtk_label_set_markup(GTK_LABEL(label), markup);
    g_autoptr(GString) spoken = g_string_new(z->title);
    if (*z->region)
        g_string_append_printf(spoken, ", %s", z->region);
    if (z->offset && *z->offset)
        g_string_append_printf(spoken, ", %s", z->offset);
    if (z->selected)
        g_string_append(spoken, ", selected");
    gtk_list_item_set_accessible_label(item, spoken->str);
}

static void zone_row_map(GtkWidget *label, gpointer data)
{
    ZoneItem *z = g_object_get_data(G_OBJECT(label), "zone");
    GtkListItem *item = g_object_get_data(G_OBJECT(label), "list-item");
    if (z && item)
        zone_row_update(label, item, z, TRUE);
}

static void zone_row_setup(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    GtkWidget *label = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_widget_set_margin_top(label, 8);
    gtk_widget_set_margin_bottom(label, 8);
    gtk_widget_set_margin_start(label, 12);
    gtk_widget_set_margin_end(label, 12);
    g_signal_connect(label, "map", G_CALLBACK(zone_row_map), NULL);
    gtk_list_item_set_child(item, label);
}

static void zone_row_bind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    ZoneItem *z = gtk_list_item_get_item(item);
    GtkWidget *label = gtk_list_item_get_child(item);
    g_object_set_data(G_OBJECT(label), "zone", z);
    g_object_set_data(G_OBJECT(label), "list-item", item);
    zone_row_update(label, item, z, gtk_widget_get_mapped(label));
}

static void zone_row_unbind(GtkSignalListItemFactory *factory, GtkListItem *item, gpointer data)
{
    GtkWidget *label = gtk_list_item_get_child(item);
    g_object_set_data(G_OBJECT(label), "zone", NULL);
    g_object_set_data(G_OBJECT(label), "list-item", NULL);
}

static void on_zones_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(AdwDialog) dialog = data;
    ZoneDialog *z = g_object_get_data(G_OBJECT(dialog), "zone-dialog");
    g_autoptr(GError) error = NULL;
    GPtrArray *items = g_task_propagate_pointer(G_TASK(result), &error);
    if (!items) {
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) && z) {
            GtkWidget *from = g_object_get_data(G_OBJECT(dialog), "from");
            if (from)
                andesite_toast(from, "%s", error->message);
            adw_dialog_close(dialog);
        }
        return;
    }
    GCancellable *cancel = g_task_get_cancellable(G_TASK(result));
    if (!z || (cancel && g_cancellable_is_cancelled(cancel))) {
        g_ptr_array_unref(items);
        return;
    }
    g_list_store_splice(z->store, 0, g_list_model_get_n_items(G_LIST_MODEL(z->store)), (gpointer *)items->pdata, items->len);
    g_ptr_array_unref(items);
}

static void on_zone_closed(AdwDialog *dialog, gpointer data)
{
    GCancellable *cancel = g_object_get_data(G_OBJECT(dialog), "cancel");
    if (cancel)
        g_cancellable_cancel(cancel);
}

static void on_zone(GtkWidget *row, gpointer data)
{
    if (!g_file_test("/usr/share/zoneinfo/tzdata.zi", G_FILE_TEST_EXISTS) &&
        !g_file_test("/usr/share/zoneinfo/zone1970.tab", G_FILE_TEST_EXISTS)) {
        andesite_toast(row, "The list of time zones is missing");
        return;
    }
    g_autofree char *now = andesite_get_string("Time", "Timezone", "UTC");
    ZoneDialog *z = g_new0(ZoneDialog, 1);
    z->store = g_list_store_new(ZONE_TYPE_ITEM);
    z->filter = GTK_FILTER(g_object_ref_sink(gtk_custom_filter_new(zone_match, z, NULL)));
    GtkFilterListModel *filtered = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(z->store)), g_object_ref(z->filter));
    z->selection = gtk_single_selection_new(G_LIST_MODEL(filtered));
    gtk_single_selection_set_autoselect(z->selection, FALSE);
    gtk_single_selection_set_can_unselect(z->selection, TRUE);
    GtkListItemFactory *factory = gtk_signal_list_item_factory_new();
    g_signal_connect(factory, "setup", G_CALLBACK(zone_row_setup), NULL);
    g_signal_connect(factory, "bind", G_CALLBACK(zone_row_bind), NULL);
    g_signal_connect(factory, "unbind", G_CALLBACK(zone_row_unbind), NULL);
    GtkWidget *list = gtk_list_view_new(GTK_SELECTION_MODEL(g_object_ref(z->selection)), factory);
    gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(list), TRUE);
    gtk_list_view_set_show_separators(GTK_LIST_VIEW(list), TRUE);
    gtk_widget_add_css_class(list, "card");
    gtk_widget_set_margin_start(list, 12);
    gtk_widget_set_margin_end(list, 12);
    gtk_widget_set_margin_bottom(list, 12);

    AdwDialog *dialog = adw_dialog_new();
    GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new(), *search = gtk_search_entry_new();
    GtkWidget *scroll = gtk_scrolled_window_new();
    g_object_set_data_full(G_OBJECT(dialog), "zone-dialog", z, zone_dialog_free);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), "City or region");
    andesite_label(search, "Search city or region");
    g_signal_connect(search, "search-changed", G_CALLBACK(zone_search_changed), z);
    gtk_widget_set_hexpand(search, TRUE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), search);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), scroll);
    adw_dialog_set_child(dialog, view);
    adw_dialog_set_title(dialog, "Time zone");
    adw_dialog_set_content_width(dialog, 460);
    adw_dialog_set_content_height(dialog, 560);
    g_object_set_data(G_OBJECT(dialog), "from", row);
    g_signal_connect(list, "activate", G_CALLBACK(on_zone_row), dialog);
    g_signal_connect(dialog, "closed", G_CALLBACK(on_zone_closed), NULL);
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(dialog), "cancel", cancel, g_object_unref);
    adw_dialog_present(dialog, row);
    gtk_widget_grab_focus(search);

    GTask *task = g_task_new(NULL, cancel, on_zones_loaded, g_object_ref(dialog));
    g_task_set_task_data(task, g_strdup(now), g_free);
    g_task_run_in_thread(task, zone_load_thread);
    g_object_unref(task);
}

/* --- By hand -------------------------------------------------------------- */

static void on_set_time(GtkButton *ok, gpointer data)
{
    AdwDialog *dialog = g_object_get_data(G_OBJECT(ok), "dialog");
    GtkWidget *from = data;
    g_autoptr(GDateTime) day = gtk_calendar_get_date(g_object_get_data(G_OBJECT(dialog), "calendar"));
    g_autofree char *zone = andesite_get_string("Time", "Timezone", "UTC");
    g_autoptr(GTimeZone) tz = g_time_zone_new_identifier(zone);
    g_autoptr(GDateTime) time = local_time_exact(tz ? tz : g_date_time_get_timezone(day), g_date_time_get_year(day), g_date_time_get_month(day), g_date_time_get_day_of_month(day),
        (int)adw_spin_row_get_value(g_object_get_data(G_OBJECT(dialog), "hour")), (int)adw_spin_row_get_value(g_object_get_data(G_OBJECT(dialog), "minute")));
    if (!time) { /* an hour skipped when the clocks go forward */
        andesite_toast(GTK_WIDGET(ok), "That time does not exist on this day");
        return;
    }
    andesite_run(from, "Time", "SetTime", g_variant_new("(x)", g_date_time_to_unix(time)), "Set the clock");
    adw_dialog_close(dialog);
}

static void on_manual(GtkWidget *row, gpointer data)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, NULL, NULL);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    GtkWidget *calendar = gtk_calendar_new(), *hour = adw_spin_row_new_with_range(0, 23, 1), *minute = adw_spin_row_new_with_range(0, 59, 1);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(hour), "Hour");
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(minute), "Minute");
    adw_spin_row_set_value(ADW_SPIN_ROW(hour), g_date_time_get_hour(now));
    adw_spin_row_set_value(ADW_SPIN_ROW(minute), g_date_time_get_minute(now));
    adw_preferences_group_add(group_new(page, NULL, NULL), calendar);
    adw_preferences_group_add(group, hour);
    adw_preferences_group_add(group, minute);
    AdwDialog *dialog = form_dialog("Date and time", "Set", GTK_WIDGET(page), G_CALLBACK(on_set_time), row);
    g_object_set_data(G_OBJECT(dialog), "calendar", calendar);
    g_object_set_data(G_OBJECT(dialog), "hour", hour);
    g_object_set_data(G_OBJECT(dialog), "minute", minute);
    adw_dialog_present(dialog, row);
}

GtkWidget *page_time_new(void)
{
    AdwPreferencesPage *page = page_new();
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *clock = gtk_label_new(""), *date = gtk_label_new("");
    gtk_widget_add_css_class(clock, "andesite-hero");
    gtk_widget_add_css_class(clock, "numeric");
    gtk_widget_add_css_class(date, "andesite-lead");
    gtk_box_append(GTK_BOX(box), clock);
    gtk_box_append(GTK_BOX(box), date);
    g_object_set_data(G_OBJECT(clock), "date", date);
    g_signal_connect(clock, "map", G_CALLBACK(on_map_clock), NULL);
    g_signal_connect(clock, "unmap", G_CALLBACK(on_unmap_clock), NULL);
    g_signal_connect_object(andesite_settings(), "changed::clock-24h", G_CALLBACK(on_clock_format), clock, 0);
    andesite_watch("Time", clock, on_time_change, clock);
    adw_preferences_group_add(group_new(page, NULL, NULL), box);

    AdwPreferencesGroup *group = group_new(page, NULL, NULL);
    GtkWidget *ntp = row_system_switch(group, "Set the clock from the internet", "", "Time", "Ntp", "SetNtp", "Change how the clock is set");
    GtkWidget *manual = row_button(group, "Set date and time", NULL, G_CALLBACK(on_manual), NULL);
    g_object_set_data(G_OBJECT(ntp), "manual", manual);
    andesite_watch("Time", ntp, update_ntp, ntp);
    GtkWidget *zone = row_button(group, "Time zone", "", G_CALLBACK(on_zone), NULL);
    andesite_watch("Time", zone, update_zone, zone);
    row_switch(group, "24-hour clock", NULL, "clock-24h");
    return GTK_WIDGET(page);
}
