#include "settings.h"

typedef struct {
    GtkWidget *page, *status, *button, *bar, *icon;
    AdwPreferencesGroup *list, *restart;
    AndesiteJob *job;
    GCancellable *start_cancel, *load_cancel;
    guint load_serial;
    gboolean refresh_only, starting, mapped, dirty;
} Up;

static void up_free(gpointer p)
{
    Up *u = p;
    if (u->start_cancel)
        g_cancellable_cancel(u->start_cancel);
    g_clear_object(&u->start_cancel);
    if (u->load_cancel)
        g_cancellable_cancel(u->load_cancel);
    g_clear_object(&u->load_cancel);
    g_clear_object(&u->job);
    g_free(u);
}

static void update(gpointer data)
{
    Up *u = data;
    gint64 n = andesite_get_int("Packages", "Updates", 0), last = andesite_get_int("Packages", "LastCheck", 0);
    gboolean running = u->job && !andesite_job_is_finished(u->job);
    gboolean busy = u->starting || running;
    g_autofree char *title = busy ? g_strdup(u->refresh_only ? "Looking for updates…" : "Updating…") : n > 1 ? g_strdup_printf("%d updates are ready", (int)n) : g_strdup(n ? "One update is ready" : last ? "Andesite is up to date" : "Updates have not been checked yet");
    g_autoptr(GDateTime) then = last ? g_date_time_new_from_unix_local(last) : NULL;
    g_autofree char *when = then ? g_date_time_format(then, "Last checked %e %B, %H:%M") : g_strdup("See if something newer is available");
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(u->status), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(u->status), u->starting ? "Waiting for the system service" : running ? andesite_job_get_message(u->job) : when);
    gtk_image_set_from_icon_name(GTK_IMAGE(u->icon), n || busy || !last ? "software-update-available-symbolic" : "object-select-symbolic");
    gtk_button_set_label(GTK_BUTTON(u->button), u->starting ? "Starting…" : running ? "Cancel" : n ? "Update all" : "Check now");
    if (n && !busy)
        gtk_widget_add_css_class(u->button, "suggested-action");
    else
        gtk_widget_remove_css_class(u->button, "suggested-action");
    gtk_widget_set_sensitive(u->button, andesite_system_available() && !u->starting && (running || !andesite_get_bool("Packages", "Busy", FALSE)));
    gtk_widget_set_visible(u->bar, busy);
    if (running && andesite_job_get_percent(u->job) >= 0)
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

typedef struct { GWeakRef page; guint serial; } Load;

static void on_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    Load *load = data;
    g_autoptr(GtkWidget) page = g_weak_ref_get(&load->page);
    guint serial = load->serial;
    g_weak_ref_clear(&load->page);
    g_free(load);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!page)
        return;
    Up *u = g_object_get_data(G_OBJECT(page), "up");
    if (!u || serial != u->load_serial)
        return;
    g_clear_object(&u->load_cancel);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) || !u->mapped) {
        u->dirty = TRUE;
        return;
    }
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        fill(page, list);
    } else {
        g_autoptr(GVariant) none = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE_VARDICT, NULL, 0));
        g_autofree char *text = andesite_error_text(error);
        if (text)
            g_message("%s", text);
        fill(page, none);
        u->dirty = TRUE;
    }
}

static void request_list(Up *u)
{
    if (!u->mapped) {
        u->dirty = TRUE;
        return;
    }
    u->load_serial++;
    if (u->load_cancel) {
        g_cancellable_cancel(u->load_cancel);
        g_clear_object(&u->load_cancel);
    }
    u->load_cancel = g_cancellable_new();
    u->dirty = FALSE;
    Load *load = g_new0(Load, 1);
    g_weak_ref_init(&load->page, G_OBJECT(u->page));
    load->serial = u->load_serial;
    andesite_call("Packages", "ListUpdates", NULL, NULL, u->load_cancel, on_loaded, load);
}

static void on_packages_changed(GVariant *params, gpointer page)
{
    (void)params;
    Up *u = g_object_get_data(G_OBJECT(page), "up");
    if (!u)
        return;
    if (u->mapped)
        request_list(u);
    else
        u->dirty = TRUE;
}

static void on_updates_map(GtkWidget *page, Up *u)
{
    (void)page;
    u->mapped = TRUE;
    if (u->dirty)
        request_list(u);
}

static void on_updates_unmap(GtkWidget *page, Up *u)
{
    (void)page;
    u->mapped = FALSE;
    if (u->load_cancel) {
        u->load_serial++;
        g_cancellable_cancel(u->load_cancel);
        g_clear_object(&u->load_cancel);
        u->dirty = TRUE;
    }
}

static void on_finished(AndesiteJob *job, gboolean ok, const char *message, gpointer page)
{
    Up *u = g_object_get_data(G_OBJECT(page), "up");
    if (!u || job != u->job)
        return;
    if (!ok)
        andesite_toast(page, "%s", *message ? message : "The update did not finish");
    else if (!u->refresh_only)
        andesite_toast(page, "Everything is up to date");
    update(u);
    request_list(u);
}

static void on_progress(AndesiteJob *job, GParamSpec *pspec, gpointer page)
{
    Up *u = g_object_get_data(G_OBJECT(page), "up");
    if (u && job == u->job)
        update(u);
}

static void on_started(GObject *source, GAsyncResult *result, gpointer data)
{
    GWeakRef *weak = data;
    g_autoptr(GtkWidget) page = g_weak_ref_get(weak);
    g_weak_ref_clear(weak);
    g_free(weak);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    if (!page)
        return;
    Up *u = g_object_get_data(G_OBJECT(page), "up");
    if (!u)
        return;
    u->starting = FALSE;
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
    if (u->starting)
        return;
    if (u->job && !andesite_job_is_finished(u->job)) {
        andesite_job_cancel(u->job);
        return;
    }
    u->refresh_only = andesite_get_int("Packages", "Updates", 0) == 0;
    u->starting = TRUE;
    update(u);
    GWeakRef *weak = g_new0(GWeakRef, 1);
    g_weak_ref_init(weak, G_OBJECT(u->page));
    if (u->refresh_only)
        andesite_call("Packages", "Refresh", NULL, NULL, u->start_cancel, on_started, weak);
    else
        andesite_call("Packages", "Upgrade", g_variant_new("(as)", NULL), "Install updates", u->start_cancel, on_started, weak);
}

static void on_restart(GtkButton *button, gpointer data) { andesite_shell_call("ShowPowerMenu", NULL); }

GtkWidget *page_updates_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *top = group_new(page, NULL, NULL);
    Up *u = g_new0(Up, 1);
    u->page = GTK_WIDGET(page);
    u->start_cancel = g_cancellable_new();
    u->dirty = TRUE;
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
    g_signal_connect(page, "map", G_CALLBACK(on_updates_map), u);
    g_signal_connect(page, "unmap", G_CALLBACK(on_updates_unmap), u);
    andesite_watch("Packages", page, update, u);
    andesite_on_signal("Packages", "Changed", page, on_packages_changed, page);
    return GTK_WIDGET(page);
}
