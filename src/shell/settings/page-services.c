#include "settings.h"

static void reload(GVariant *params, gpointer group);

typedef struct { GtkWidget *owner; char *name; } Ctx;
static void ctx_free(gpointer p, GClosure *c) { Ctx *x = p; g_free(x->name); g_free(x); }

static void on_changed(GObject *source, GAsyncResult *result, gpointer group)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    if (text)
        andesite_toast(group, "%s", text);
    if (!reply)
        reload(NULL, group);
    g_object_unref(group);
}

static void on_enabled(AdwSwitchRow *row, GParamSpec *pspec, Ctx *x)
{
    g_autofree char *reason = g_strdup_printf("Change whether %s starts with the system", x->name);
    andesite_call("Services", "SetEnabled", g_variant_new("(sb)", x->name, adw_switch_row_get_active(row)), reason, NULL,
                  on_changed, g_object_ref(x->owner));
}

static void on_start_stop(GtkButton *button, Ctx *x)
{
    const char *method = g_object_get_data(G_OBJECT(button), "method");
    g_autofree char *reason = g_strdup_printf("%s the service %s", method, x->name);
    andesite_call("Services", method, g_variant_new("(s)", x->name), reason, NULL, on_changed, g_object_ref(x->owner));
}

static void on_logs_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) button = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *message = andesite_error_text(error);
    if (!reply) {
        if (message)
            andesite_toast(button, "%s", message);
        return;
    }
    const char *text;
    g_variant_get(reply, "(&s)", &text);
    AdwDialog *dialog = adw_dialog_new();
    GtkWidget *view = adw_toolbar_view_new(), *scroll = gtk_scrolled_window_new(), *log = gtk_text_view_new();
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(log)), *text ? text : "The log is empty.", -1);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(log), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(log), TRUE);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(log), 12);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(log), 12);
    andesite_label(log, "Log");
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), log);
    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), scroll);
    adw_dialog_set_title(dialog, "Log");
    adw_dialog_set_content_width(dialog, 720);
    adw_dialog_set_content_height(dialog, 480);
    adw_dialog_set_child(dialog, view);
    adw_dialog_present(dialog, button);
}

static void on_logs(GtkButton *button, Ctx *x)
{
    andesite_call("Services", "Logs", g_variant_new("(s)", x->name), "Read the log of a service", NULL, on_logs_ready, g_object_ref(button));
}

static gulong connect_ctx(gpointer object, const char *signal, GCallback cb, GtkWidget *owner, const char *name)
{
    Ctx *x = g_new0(Ctx, 1);
    x->owner = owner;
    x->name = g_strdup(name);
    return g_signal_connect_data(object, signal, cb, x, ctx_free, 0);
}

static void fill(GtkWidget *owner, GVariant *list)
{
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(owner);
    group_clear(group);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        const char *name = andesite_dict_string(v, "name"), *state = andesite_dict_string(v, "state");
        const char *description = andesite_dict_string(v, "description");
        gboolean running = g_str_equal(state, "running"), failed = g_str_equal(state, "failed"), fixed = andesite_dict_bool(v, "protected");
        GtkWidget *row = adw_expander_row_new();
        g_autofree char *subtitle = g_strdup_printf("%s · %s", name, running ? "Running" : failed ? "Failed" : "Stopped");
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), *description ? description : name);
        adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(row), subtitle);
        andesite_label(row, *description ? description : name);
        andesite_describe(row, subtitle);
        GtkWidget *dot = gtk_image_new_from_icon_name(failed ? "dialog-warning-symbolic" : running ? "media-playback-start-symbolic" : "media-playback-stop-symbolic");
        gtk_widget_add_css_class(dot, failed ? "error" : running ? "success" : "dim-label");
        adw_expander_row_add_prefix(ADW_EXPANDER_ROW(row), dot);

        GtkWidget *enabled = adw_switch_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(enabled), "Start with the system");
        adw_switch_row_set_active(ADW_SWITCH_ROW(enabled), andesite_dict_bool(v, "enabled"));
        gtk_widget_set_sensitive(enabled, !fixed);
        connect_ctx(enabled, "notify::active", G_CALLBACK(on_enabled), owner, name);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(row), enabled);

        GtkWidget *actions = adw_action_row_new(), *toggle = flat_button(running ? "Stop" : "Start", NULL, FALSE), *logs = flat_button("Show log", NULL, FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(actions), fixed ? "The system needs this service" : "Now");
        gtk_widget_set_sensitive(toggle, !fixed || !running);
        g_object_set_data(G_OBJECT(toggle), "method", running ? "Stop" : "Start");
        connect_ctx(toggle, "clicked", G_CALLBACK(on_start_stop), owner, name);
        connect_ctx(logs, "clicked", G_CALLBACK(on_logs), owner, name);
        adw_action_row_add_suffix(ADW_ACTION_ROW(actions), logs);
        adw_action_row_add_suffix(ADW_ACTION_ROW(actions), toggle);
        adw_expander_row_add_row(ADW_EXPANDER_ROW(row), actions);
        group_track(group, row);
    }
}

static void reload(GVariant *params, gpointer group) { load_list(group, "Services", "ListServices", fill); }

GtkWidget *page_services_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, NULL, "Programs that run in the background for the whole system.");
    andesite_on_signal("Services", "ServicesChanged", group, reload, group);
    reload(NULL, group);
    return GTK_WIDGET(page);
}
