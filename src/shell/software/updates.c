#include "software.h"

typedef struct {
    GtkWidget *box, *status, *check, *all, *list, *restart, *holder;
    GtkSwitch *auto_check, *auto_install;
    gboolean setting, loaded, loading, again;
    GCancellable *cancel;
    guint count;
    guint64 total;
    char *error;
} Updates;

static void updates_free(gpointer p)
{
    Updates *u = p;
    g_cancellable_cancel(u->cancel);
    g_object_unref(u->cancel);
    g_free(u->error);
    g_free(u);
}

static void on_page_gone(gpointer data, GObject *object)
{
    GCancellable *cancel = data;
    g_cancellable_cancel(cancel);
    g_object_unref(cancel);
}

static GWeakRef *weak_box(Updates *u)
{
    GWeakRef *weak = g_new(GWeakRef, 1);
    g_weak_ref_init(weak, u->box);
    return weak;
}

static GtkWidget *take_box(gpointer data)
{
    GWeakRef *weak = data;
    GtkWidget *box = g_weak_ref_get(weak);
    g_weak_ref_clear(weak);
    g_free(weak);
    return box;
}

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
    if (!up)
        u->loaded = FALSE;
    gboolean loading = u->loading || !u->loaded;
    gboolean failed = up && !loading && u->error && !all && !check;
    g_autofree char *when = ago(andesite_get_int("Packages", "LastCheck", 0)), *size = g_format_size(u->total);
    g_autofree char *some = g_strdup_printf("%u update%s, %s to download", u->count, u->count == 1 ? "" : "s", size);
    g_autofree char *failure = failed ? g_markup_escape_text(u->error, -1) : NULL;
    AdwStatusPage *s = ADW_STATUS_PAGE(u->status);
    adw_status_page_set_icon_name(s, !up || failed ? "dialog-error-symbolic" : loading ? "view-refresh-symbolic" :
                                  u->count ? "software-update-available-symbolic" : "object-select-symbolic");
    adw_status_page_set_title(s, !up ? "Updates Are Not Available" : all ? "Installing Updates" : check ? "Checking for Updates"
                                 : loading ? "Loading Updates" : failed ? "Could Not Check for Updates"
                                 : u->count ? "Updates Are Available" : "Everything Is Up to Date");
    adw_status_page_set_description(s, !up ? "The system service is not running." :
                                    loading ? "Reading the list of available updates" : failed ? failure : u->count ? some : when);
    gtk_widget_set_visible(u->all, up && !loading && u->count && !all);
    gtk_widget_set_visible(u->holder, up && !loading);
    gtk_widget_set_visible(u->check, up && !all && !check);
    gtk_widget_set_visible(u->restart, andesite_get_bool("Packages", "RebootNeeded", FALSE) && !all);
    u->setting = TRUE;
    gtk_switch_set_active(u->auto_check, andesite_get_bool("Packages", "AutoCheck", TRUE));
    gtk_switch_set_active(u->auto_install, andesite_get_bool("Packages", "AutoInstall", FALSE));
    u->setting = FALSE;
}

static void load(gpointer data);

static void on_updates(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) box = take_box(data);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!box)
        return;
    Updates *u = g_object_get_data(G_OBJECT(box), "updates");
    if (g_cancellable_is_cancelled(u->cancel))
        return;
    u->loading = FALSE;
    if (u->again) {
        /* A store notification arrived during the request. Its newer list is
         * still due: do not publish this stale success or failure. */
        u->again = FALSE;
        load(u);
        return;
    }
    if (!andesite_system_available()) {
        u->loaded = FALSE;
        sync_state(u);
        return;
    }
    u->loaded = TRUE;
    widget_clear(u->holder);
    u->count = 0;
    u->total = 0;
    if (reply) {
        g_clear_pointer(&u->error, g_free);
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        GVariantIter iter;
        GVariant *d;
        GtkWidget *group = adw_preferences_group_new(), *parts = NULL; /* of programs from elsewhere: one row for all */
        guint part_count = 0;
        guint64 part_size = 0;
        g_variant_iter_init(&iter, list);
        while ((d = g_variant_iter_next_value(&iter))) {
            const char *name = andesite_dict_string(d, "name");
            App *app = store_app_of(name);
            GtkWidget *row = adw_action_row_new();
            gboolean part = !app && foreign_package(name);
            g_autofree char *size = g_format_size(andesite_dict_uint(d, "size"));
            g_autofree char *change = g_strdup_printf("%s → %s", andesite_dict_string(d, "installed"), andesite_dict_string(d, "version"));
            GtkWidget *label = gtk_label_new(size);
            adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), app ? app->name : name);
            adw_action_row_set_subtitle(ADW_ACTION_ROW(row), change);
            if (!part)
                adw_action_row_add_prefix(ADW_ACTION_ROW(row), app_icon(app ? app->icon : "package-x-generic", 32));
            gtk_widget_add_css_class(label, "dim-label");
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
            if (part) {
                if (!parts)
                    parts = adw_expander_row_new();
                adw_expander_row_add_row(ADW_EXPANDER_ROW(parts), row);
                part_count++;
                part_size += andesite_dict_uint(d, "size");
            } else
                adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
            u->count++;
            u->total += andesite_dict_uint(d, "size");
            g_variant_unref(d);
        }
        if (parts) {
            g_autofree char *title = g_strdup_printf("Parts of Programs from %s", foreign_title()), *size = g_format_size(part_size);
            g_autofree char *text = g_strdup_printf("%u package%s, %s", part_count, part_count == 1 ? "" : "s", size);
            adw_preferences_row_set_title(ADW_PREFERENCES_ROW(parts), title);
            adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(parts), text);
            adw_expander_row_add_prefix(ADW_EXPANDER_ROW(parts), app_icon("package-x-generic", 32));
            andesite_label(parts, title);
            andesite_describe(parts, text);
            adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), parts);
        }
        if (u->count)
            gtk_box_append(GTK_BOX(u->holder), group);
        else {
            g_object_ref_sink(group);
            g_object_unref(group);
        }
    } else {
        g_free(u->error);
        u->error = andesite_error_text(error);
        if (!u->error || !*u->error) {
            g_free(u->error);
            u->error = g_strdup("The list of updates could not be loaded");
        }
    }
    sync_state(u);
}

static void load(gpointer data)
{
    Updates *u = data;
    if (g_cancellable_is_cancelled(u->cancel))
        return;
    if (u->loading) {
        u->again = TRUE;
        sync_state(u);
        return;
    }
    if (!andesite_system_available()) {
        sync_state(u);
        return;
    }
    u->loading = TRUE;
    sync_state(u);
    andesite_call("Packages", "ListUpdates", NULL, NULL, u->cancel, on_updates, weak_box(u));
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
    g_autoptr(GtkWidget) box = take_box(data);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!box)
        return;
    Updates *u = g_object_get_data(G_OBJECT(box), "updates");
    if (g_cancellable_is_cancelled(u->cancel))
        return;
    g_autofree char *text = reply ? NULL : andesite_error_text(error);
    if (text)
        andesite_toast(box, "%s", text);
    sync_state(u); /* back to the truth if it was refused */
}

static void on_switch(GtkSwitch *sw, GParamSpec *pspec, gpointer data)
{
    Updates *u = data;
    if (!u->setting && !g_cancellable_is_cancelled(u->cancel))
        andesite_call("Packages", sw == u->auto_check ? "SetAutoCheck" : "SetAutoInstall", g_variant_new("(b)", gtk_switch_get_active(sw)),
                      "Change how updates are installed", NULL, on_option_done, weak_box(u));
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

GtkWidget *updates_new(void)
{
    Updates *u = g_new0(Updates, 1);
    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *under = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12), *bar, *group, *row;
    u->cancel = g_cancellable_new();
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
    /* The scroller, not a pending callback or a retained child, owns the
     * watches and can cancel an obsolete list when the window closes. */
    g_object_weak_ref(G_OBJECT(scroll), on_page_gone, g_object_ref(u->cancel));
    andesite_watch("Packages", scroll, sync_state, u);
    store_watch(scroll, load, u);
    return scroll;
}
