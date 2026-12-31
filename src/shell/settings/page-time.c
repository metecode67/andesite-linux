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

static void on_unmap_clock(GtkWidget *label, gpointer data)
{
    guint id = GPOINTER_TO_UINT(g_object_steal_data(G_OBJECT(label), "timer"));
    if (id)
        g_source_remove(id);
}

static void on_map_clock(GtkWidget *label, gpointer data)
{
    tick(label);
    g_object_set_data(G_OBJECT(label), "timer", GUINT_TO_POINTER(g_timeout_add_seconds(1, tick, label)));
}

static void update_ntp(gpointer row)
{
    adw_action_row_set_subtitle(row, !andesite_get_bool("Time", "Ntp", FALSE) ? "Off" :
        andesite_get_bool("Time", "Synchronized", FALSE) ? "The clock is right" : "Waiting for a time server");
    gtk_widget_set_visible(g_object_get_data(row, "manual"), !andesite_get_bool("Time", "Ntp", FALSE));
}

/* --- Time zone ------------------------------------------------------------ */

static void update_zone(gpointer row)
{
    g_autofree char *zone = andesite_get_string("Time", "Timezone", "UTC");
    adw_action_row_set_subtitle(row, g_strdelimit(zone, "_", ' '));
}

static void on_zone_row(GtkListBox *list, GtkListBoxRow *row, gpointer dialog)
{
    GtkWidget *from = g_object_get_data(dialog, "from");
    andesite_run(from, "Time", "SetTimezone", g_variant_new("(s)", g_object_get_data(G_OBJECT(row), "zone")), "Change the time zone");
    adw_dialog_close(dialog);
}

static gboolean zone_filter(GtkListBoxRow *row, gpointer search)
{
    g_autofree char *want = g_utf8_casefold(gtk_editable_get_text(search), -1);
    return !*want || strstr(g_object_get_data(G_OBJECT(row), "fold"), want);
}

static void on_zone(GtkWidget *row, gpointer data)
{
    g_autofree char *text = NULL;
    if (!g_file_get_contents("/usr/share/zoneinfo/tzdata.zi", &text, NULL, NULL) &&
        !g_file_get_contents("/usr/share/zoneinfo/zone1970.tab", &text, NULL, NULL)) {
        andesite_toast(row, "The list of time zones is missing");
        return;
    }
    g_autofree char *now = andesite_get_string("Time", "Timezone", "UTC");
    g_autoptr(GPtrArray) zones = g_ptr_array_new_with_free_func(g_free);
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        /* tzdata.zi: "Z Europe/Berlin ..." or "L TARGET LINK"; the .tab: "DE,DK\t+5230+01322\tEurope/Berlin" */
        g_auto(GStrv) f = g_strsplit(lines[i], strchr(lines[i], '\t') ? "\t" : " ", 4);
        const char *zone = g_strv_length(f) < 3 || *lines[i] == '#' ? NULL : f[0][0] == 'Z' && !f[0][1] ? f[1] : f[0][0] == 'L' && !f[0][1] ? f[2] : strchr(lines[i], '\t') ? f[2] : NULL;
        if (zone && (strchr(zone, '/') || g_str_equal(zone, "UTC")) && !g_str_has_prefix(zone, "Etc/") && !g_str_has_prefix(zone, "US/"))
            g_ptr_array_add(zones, g_strdup(zone));
    }
    g_ptr_array_sort_values(zones, (GCompareFunc)strcmp);

    AdwDialog *dialog = adw_dialog_new();
    GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new(), *search = gtk_search_entry_new();
    GtkWidget *scroll = gtk_scrolled_window_new(), *list = gtk_list_box_new(), *clamp = adw_clamp_new();
    for (guint i = 0; i < zones->len; i++) {
        const char *zone = zones->pdata[i];
        if (i && g_str_equal(zone, zones->pdata[i - 1]))
            continue;
        GtkWidget *r = adw_action_row_new();
        g_autofree char *shown = g_strdelimit(g_strdup(zone), "_", ' ');
        const char *slash = strrchr(shown, '/');
        g_autofree char *region = slash ? g_strndup(shown, slash - shown) : NULL;
        g_autoptr(GTimeZone) tz = g_time_zone_new_identifier(zone);
        g_autoptr(GDateTime) time = tz ? g_date_time_new_now(tz) : NULL;
        g_autofree char *offset = time ? g_date_time_format(time, "%H:%M (%:z)") : g_strdup("");
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), slash ? slash + 1 : shown);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(r), region ? region : "");
        GtkWidget *label = gtk_label_new(offset);
        gtk_widget_add_css_class(label, "dim-label");
        gtk_widget_add_css_class(label, "numeric");
        adw_action_row_add_suffix(ADW_ACTION_ROW(r), label);
        if (g_str_equal(zone, now))
            adw_action_row_add_suffix(ADW_ACTION_ROW(r), gtk_image_new_from_icon_name("object-select-symbolic"));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(r), TRUE);
        g_object_set_data_full(G_OBJECT(r), "zone", g_strdup(zone), g_free);
        g_object_set_data_full(G_OBJECT(r), "fold", g_utf8_casefold(shown, -1), g_free);
        gtk_list_box_append(GTK_LIST_BOX(list), r);
    }
    gtk_list_box_set_filter_func(GTK_LIST_BOX(list), zone_filter, search, NULL);
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(list), GTK_SELECTION_NONE);
    g_signal_connect_swapped(search, "search-changed", G_CALLBACK(gtk_list_box_invalidate_filter), list);
    gtk_widget_add_css_class(list, "boxed-list");
    gtk_widget_set_margin_start(list, 12);
    gtk_widget_set_margin_end(list, 12);
    gtk_widget_set_margin_bottom(list, 12);
    gtk_widget_set_valign(list, GTK_ALIGN_START);
    gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(search), "City or region");
    gtk_widget_set_hexpand(search, TRUE);
    adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), search);
    adw_clamp_set_child(ADW_CLAMP(clamp), list);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), clamp);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), scroll);
    adw_dialog_set_child(dialog, view);
    adw_dialog_set_title(dialog, "Time zone");
    adw_dialog_set_content_width(dialog, 460);
    adw_dialog_set_content_height(dialog, 560);
    g_object_set_data(G_OBJECT(dialog), "from", row);
    g_signal_connect(list, "row-activated", G_CALLBACK(on_zone_row), dialog);
    adw_dialog_present(dialog, row);
    gtk_widget_grab_focus(search);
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
