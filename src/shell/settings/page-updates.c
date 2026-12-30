#include "settings.h"

typedef struct { GtkWidget *page, *status, *button, *bar, *icon; AdwPreferencesGroup *list, *restart; AndesiteJob *job; gboolean refresh_only; } Up;

static void up_free(gpointer p) { Up *u = p; g_clear_object(&u->job); g_free(u); }

static void update(gpointer data)
{
    Up *u = data;
    gint64 n = andesite_get_int("Packages", "Updates", 0), last = andesite_get_int("Packages", "LastCheck", 0);
    gboolean busy = u->job && !andesite_job_is_finished(u->job);
    g_autofree char *title = busy ? g_strdup(u->refresh_only ? "Looking for updates…" : "Updating…") : n > 1 ? g_strdup_printf("%d updates are ready", (int)n) : g_strdup(n ? "One update is ready" : last ? "Andesite is up to date" : "Updates have not been checked yet");
    g_autoptr(GDateTime) then = last ? g_date_time_new_from_unix_local(last) : NULL;
    g_autofree char *when = then ? g_date_time_format(then, "Last checked %e %B, %H:%M") : g_strdup("See if something newer is available");
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(u->status), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(u->status), busy ? andesite_job_get_message(u->job) : when);
    gtk_image_set_from_icon_name(GTK_IMAGE(u->icon), n || busy || !last ? "software-update-available-symbolic" : "object-select-symbolic");
    gtk_button_set_label(GTK_BUTTON(u->button), busy ? "Cancel" : n ? "Update all" : "Check now");
    if (n && !busy)
        gtk_widget_add_css_class(u->button, "suggested-action");
    else
        gtk_widget_remove_css_class(u->button, "suggested-action");
    gtk_widget_set_sensitive(u->button, andesite_system_available() && (busy || !andesite_get_bool("Packages", "Busy", FALSE)));
    gtk_widget_set_visible(u->bar, busy);
    if (busy && andesite_job_get_percent(u->job) >= 0)
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(u->bar), andesite_job_get_percent(u->job) / 100);
    else if (busy)
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(u->bar));
    gtk_widget_set_visible(GTK_WIDGET(u->restart), andesite_get_bool("Packages", "RebootNeeded", FALSE));
}

static void fill(GtkWidget *owner, GVariant *list)
{
    Up *u = g_object_get_data(G_OBJECT(owner), "up");
    group_clear(u->list);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        g_autofree char *size = format_size(andesite_dict_uint(v, "size"));
        g_autofree char *versions = g_strdup_printf("%s → %s", andesite_dict_string(v, "installed"), andesite_dict_string(v, "version"));
        GtkWidget *row = row_info(u->list, andesite_dict_string(v, "name"), size);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), versions);
        group_track(u->list, row);
    }
    gtk_widget_set_visible(GTK_WIDGET(u->list), g_variant_n_children(list) > 0);
}

static void reload(GVariant *params, gpointer page) { load_list(page, "Packages", "ListUpdates", fill); }

static void on_finished(AndesiteJob *job, gboolean ok, const char *message, gpointer page)
{
    Up *u = g_object_get_data(G_OBJECT(page), "up");
    if (!ok)
        andesite_toast(page, "%s", *message ? message : "The update did not finish");
    else if (!u->refresh_only)
        andesite_toast(page, "Everything is up to date");
    update(u);
    reload(NULL, page);
}

static void on_progress(AndesiteJob *job, GParamSpec *pspec, gpointer page) { update(g_object_get_data(G_OBJECT(page), "up")); }

static void on_started(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) page = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    Up *u = g_object_get_data(G_OBJECT(page), "up");
    if (reply) {
        const char *path;
        g_variant_get(reply, "(&o)", &path);
        g_clear_object(&u->job);
        u->job = andesite_job_new(path);
        g_signal_connect_object(u->job, "finished", G_CALLBACK(on_finished), page, 0);
        g_signal_connect_object(u->job, "notify", G_CALLBACK(on_progress), page, 0);
    } else if (text) {
        andesite_toast(page, "%s", text);
    }
    update(u);
}

static void on_button(GtkButton *button, Up *u)
{
    if (u->job && !andesite_job_is_finished(u->job)) {
        andesite_job_cancel(u->job);
        return;
    }
    u->refresh_only = andesite_get_int("Packages", "Updates", 0) == 0;
    if (u->refresh_only)
        andesite_call("Packages", "Refresh", NULL, NULL, NULL, on_started, g_object_ref(u->page));
    else
        andesite_call("Packages", "Upgrade", g_variant_new("(as)", NULL), "Install updates", NULL, on_started, g_object_ref(u->page));
}

static void on_restart(GtkButton *button, gpointer data) { andesite_shell_call("ShowPowerMenu", NULL); }

GtkWidget *page_updates_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *top = group_new(page, NULL, NULL);
    Up *u = g_new0(Up, 1);
    u->page = GTK_WIDGET(page);
    u->status = adw_action_row_new();
    u->button = flat_button("Check now", NULL, FALSE);
    u->bar = gtk_progress_bar_new();
    u->icon = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(u->icon), 32);
    gtk_widget_set_size_request(u->bar, 160, -1);
    gtk_widget_set_valign(u->bar, GTK_ALIGN_CENTER);
    adw_action_row_add_prefix(ADW_ACTION_ROW(u->status), u->icon);
    adw_action_row_add_suffix(ADW_ACTION_ROW(u->status), u->bar);
    adw_action_row_add_suffix(ADW_ACTION_ROW(u->status), u->button);
    adw_preferences_group_add(top, u->status);
    g_object_set_data_full(G_OBJECT(page), "up", u, up_free);

    u->restart = group_new(page, NULL, NULL);
    GtkWidget *restart = adw_action_row_new(), *now = flat_button("Restart…", NULL, FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(restart), "Restart to finish the update");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(restart), "The new kernel or system library is used after a restart");
    adw_action_row_add_suffix(ADW_ACTION_ROW(restart), now);
    g_signal_connect(now, "clicked", G_CALLBACK(on_restart), NULL);
    adw_preferences_group_add(u->restart, restart);

    u->list = group_new(page, "Ready to install", NULL);
    AdwPreferencesGroup *automatic = group_new(page, "Automatic updates", NULL);
    row_system_switch(automatic, "Look for updates", "Once a day", "Packages", "AutoCheck", "SetAutoCheck", "Change automatic updates");
    row_system_switch(automatic, "Install them", "In the background, without asking", "Packages", "AutoInstall", "SetAutoInstall", "Change automatic updates");

    g_signal_connect(u->button, "clicked", G_CALLBACK(on_button), u);
    andesite_watch("Packages", page, update, u);
    andesite_on_signal("Packages", "Changed", page, reload, page);
    reload(NULL, page);
    return GTK_WIDGET(page);
}
