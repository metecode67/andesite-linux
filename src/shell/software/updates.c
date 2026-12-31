#include "software.h"

typedef struct { char *title, *subtitle, *icon, *size; } UpdateRow;

typedef struct {
    GtkWidget *box, *status, *check, *all, *list, *restart, *holder, *group;
    GtkSwitch *auto_check, *auto_install;
    gboolean setting;
    guint count;
    guint64 total;
    GPtrArray *rows;
    guint next, idle;
    GCancellable *cancel, *option_cancel;
} Updates;

static char *ago(gint64 then)
{
    gint64 d = g_get_real_time() / G_USEC_PER_SEC - then;
    if (!then)
        return g_strdup("Never checked for updates");
    if (d < 120)
        return g_strdup("Checked just now");
    if (d < 7200)
        return g_strdup_printf("Checked %d minutes ago", (int)(d / 60));
    if (d < 172800)
        return g_strdup_printf("Checked %d hours ago", (int)(d / 3600));
    return g_strdup_printf("Checked %d days ago", (int)(d / 86400));
}

static void sync_state(gpointer data)
{
    Updates *u = data;
    AndesiteJob *all = store_job("*"), *check = store_job("refresh");
    gboolean up = andesite_system_available();
    g_autofree char *when = ago(andesite_get_int("Packages", "LastCheck", 0)), *size = g_format_size(u->total);
    g_autofree char *some = g_strdup_printf("%u update%s, %s to download", u->count, u->count == 1 ? "" : "s", size);
    AdwStatusPage *s = ADW_STATUS_PAGE(u->status);
    adw_status_page_set_icon_name(s, !up ? "dialog-error-symbolic" : u->count ? "software-update-available-symbolic" : "object-select-symbolic");
    adw_status_page_set_title(s, !up ? "Updates Are Not Available" : all ? "Installing Updates" : check ? "Checking for Updates"
                                 : u->count ? "Updates Are Available" : "Everything Is Up to Date");
    adw_status_page_set_description(s, !up ? "The system service is not running." : u->count ? some : when);
    gtk_widget_set_visible(u->all, u->count && !all);
    gtk_widget_set_visible(u->check, up && !all && !check);
    gtk_widget_set_visible(u->restart, andesite_get_bool("Packages", "RebootNeeded", FALSE) && !all);
    u->setting = TRUE;
    gtk_switch_set_active(u->auto_check, andesite_get_bool("Packages", "AutoCheck", TRUE));
    gtk_switch_set_active(u->auto_install, andesite_get_bool("Packages", "AutoInstall", FALSE));
    u->setting = FALSE;
}

/* A long list of updates is added a few rows at a time, without blocking the main loop. */
enum { ROW_CHUNK = 12, ROW_PAUSE_MS = 2 };

static void update_row_free(gpointer p)
{
    UpdateRow *r = p;
    g_free(r->title);
    g_free(r->subtitle);
    g_free(r->icon);
    g_free(r->size);
    g_free(r);
}

static void rows_reset(Updates *u)
{
    g_clear_handle_id(&u->idle, g_source_remove);
    u->group = NULL;
    u->next = 0;
    g_clear_pointer(&u->rows, g_ptr_array_unref);
}

static void row_chunk(Updates *u)
{
    guint end = MIN(u->next + ROW_CHUNK, u->rows->len);
    for (; u->next < end; u->next++) {
        UpdateRow *r = g_ptr_array_index(u->rows, u->next);
        GtkWidget *row = adw_action_row_new(), *label = gtk_label_new(r->size);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), r->title);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), r->subtitle);
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), app_icon(r->icon, 32));
        gtk_widget_add_css_class(label, "dim-label");
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
        adw_preferences_group_add(ADW_PREFERENCES_GROUP(u->group), row);
    }
}

static gboolean rows_more(gpointer data)
{
    Updates *u = data;
    row_chunk(u);
    if (u->next < u->rows->len)
        return G_SOURCE_CONTINUE;
    u->idle = 0;
    return G_SOURCE_REMOVE;
}

static void on_updates(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    Updates *u = data;
    rows_reset(u);
    widget_clear(u->holder);
    u->count = 0;
    u->total = 0;
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        GVariantIter iter;
        GVariant *d;
        GPtrArray *rows = g_ptr_array_new_with_free_func(update_row_free);
        g_variant_iter_init(&iter, list);
        while ((d = g_variant_iter_next_value(&iter))) {
            const char *name = andesite_dict_string(d, "name");
            App *app = store_app_of(name);
            UpdateRow *r = g_new0(UpdateRow, 1);
            r->title = g_strdup(app ? app->name : name);
            r->subtitle = g_strdup_printf("%s → %s", andesite_dict_string(d, "installed"), andesite_dict_string(d, "version"));
            r->icon = g_strdup(app && app->icon ? app->icon : "package-x-generic");
            r->size = g_format_size(andesite_dict_uint(d, "size"));
            g_ptr_array_add(rows, r);
            u->count++;
            u->total += andesite_dict_uint(d, "size");
            g_variant_unref(d);
        }
        if (rows->len) {
            GtkWidget *group = adw_preferences_group_new();
            u->rows = rows;
            u->group = group;
            gtk_box_append(GTK_BOX(u->holder), group);
            row_chunk(u);
            if (u->next < u->rows->len)
                u->idle = g_timeout_add(ROW_PAUSE_MS, rows_more, u);
        } else
            g_ptr_array_unref(rows);
    }
    sync_state(u);
}

static void load(gpointer data)
{
    Updates *u = data;
    sync_state(u);
    if (!store_ready())
        return;
    g_clear_object(&u->cancel);
    u->cancel = g_cancellable_new();
    andesite_call("Packages", "ListUpdates", NULL, NULL, u->cancel, on_updates, u);
}

static void on_all(GtkButton *button, gpointer data)
{
    const char *none[] = { NULL };
    store_start(GTK_WIDGET(button), "Upgrade", none, "*", "Install updates");
}

static void on_restart_answer(AdwAlertDialog *dialog, const char *answer, gpointer data)
{
    if (g_str_equal(answer, "restart"))
        andesite_run(data, "Power", "Reboot", NULL, "Restart");
}

static void on_restart(GtkWidget *row, gpointer data)
{
    AdwDialog *d = adw_alert_dialog_new("Restart Now?", "Save your work first. All open apps will be closed.");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", "Later", "restart", "Restart", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "restart", ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
    g_signal_connect_object(d, "response", G_CALLBACK(on_restart_answer), row, 0);
    adw_dialog_present(d, row);
}

static void on_option_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    Updates *u = data;
    g_autofree char *text = reply ? NULL : andesite_error_text(error);
    if (text)
        andesite_toast(u->box, "%s", text);
    sync_state(u); /* back to the truth if it was refused */
}

static void on_switch(GtkSwitch *sw, GParamSpec *pspec, gpointer data)
{
    Updates *u = data;
    if (!u->setting) {
        g_clear_object(&u->option_cancel);
        u->option_cancel = g_cancellable_new();
        andesite_call("Packages", sw == u->auto_check ? "SetAutoCheck" : "SetAutoInstall", g_variant_new("(b)", gtk_switch_get_active(sw)),
                      "Change how updates are installed", u->option_cancel, on_option_done, u);
    }
}

static GtkSwitch *option(GtkWidget *group, const char *title, const char *subtitle, Updates *u)
{
    GtkWidget *row = adw_action_row_new(), *sw = gtk_switch_new();
    gtk_widget_set_valign(sw, GTK_ALIGN_CENTER);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), sw);
    adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), sw);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
    g_signal_connect(sw, "notify::active", G_CALLBACK(on_switch), u);
    return GTK_SWITCH(sw);
}

static void updates_free(gpointer data)
{
    Updates *u = data;
    rows_reset(u);
    if (u->cancel)
        g_cancellable_cancel(u->cancel);
    g_clear_object(&u->cancel);
    if (u->option_cancel)
        g_cancellable_cancel(u->option_cancel);
    g_clear_object(&u->option_cancel);
    g_free(u);
}

GtkWidget *updates_new(void)
{
    Updates *u = g_new0(Updates, 1);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *under = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12), *bar, *group, *row;
    u->box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 24);
    g_object_set_data_full(G_OBJECT(u->box), "updates", u, updates_free);
    u->status = adw_status_page_new();
    gtk_widget_add_css_class(u->status, "compact");
    u->all = gtk_button_new_with_label("Install Updates");
    gtk_widget_add_css_class(u->all, "pill");
    gtk_widget_add_css_class(u->all, "suggested-action");
    g_signal_connect(u->all, "clicked", G_CALLBACK(on_all), u);
    u->check = gtk_button_new_with_label("Check Now");
    gtk_widget_add_css_class(u->check, "pill");
    gtk_actionable_set_action_name(GTK_ACTIONABLE(u->check), "app.refresh");
    gtk_widget_set_halign(buttons, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(buttons), u->all);
    gtk_box_append(GTK_BOX(buttons), u->check);
    gtk_box_append(GTK_BOX(under), buttons);
    bar = job_bar_new("*");
    gtk_box_append(GTK_BOX(under), bar);
    bar = job_bar_new("refresh");
    gtk_box_append(GTK_BOX(under), bar);
    adw_status_page_set_child(ADW_STATUS_PAGE(u->status), under);
    gtk_box_append(GTK_BOX(u->box), u->status);

    u->restart = adw_preferences_group_new();
    row = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Restart to finish updating");
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "The new version of the system is used after a restart.");
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("system-reboot-symbolic"));
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    g_signal_connect(row, "activated", G_CALLBACK(on_restart), NULL);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(u->restart), row);
    gtk_box_append(GTK_BOX(u->box), u->restart);

    u->holder = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_box_append(GTK_BOX(u->box), u->holder);

    group = adw_preferences_group_new();
    adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(group), "Automatic Updates");
    u->auto_check = option(group, "Check Every Day", "You are told when there is something new", u);
    u->auto_install = option(group, "Install Automatically", "Updates are installed in the background", u);
    gtk_box_append(GTK_BOX(u->box), group);

    GtkWidget *scroll = page_scroller(u->box, 700);
    andesite_watch("Packages", u->box, sync_state, u);
    store_watch(u->box, load, u);
    return scroll;
}
