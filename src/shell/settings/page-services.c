#include "settings.h"

typedef struct {
    GCancellable *loads, *actions;
    guint serial;
    gboolean mapped, dirty;
} Services;

typedef struct { GtkWidget *owner; char *name; } Ctx;
typedef struct { GWeakRef group; } CallCtx;
typedef struct { GWeakRef group; guint serial; } Load;

static void cancel_loads(Services *s)
{
    if (!s->loads)
        return;
    g_cancellable_cancel(s->loads);
    g_clear_object(&s->loads);
}

static void services_free(gpointer p)
{
    Services *s = p;
    cancel_loads(s);
    g_cancellable_cancel(s->actions);
    g_clear_object(&s->actions);
    g_free(s);
}

static Services *services_of(GtkWidget *group)
{
    return g_object_get_data(G_OBJECT(group), "services");
}

static void reload(GtkWidget *group);

static void ctx_free(gpointer p, GClosure *c) { Ctx *x = p; g_free(x->name); g_free(x); }

static void on_changed(GObject *source, GAsyncResult *result, gpointer data)
{
    CallCtx *c = data;
    g_autoptr(GtkWidget) group = g_weak_ref_get(&c->group);
    g_weak_ref_clear(&c->group);
    g_free(c);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!group)
        return;
    g_autofree char *text = andesite_error_text(error);
    if (text)
        andesite_toast(group, "%s", text);
    if (!reply)
        reload(group);
}

static void on_enabled(AdwSwitchRow *row, GParamSpec *pspec, Ctx *x)
{
    Services *s = services_of(x->owner);
    if (!s)
        return;
    g_autofree char *reason = g_strdup_printf("Change whether %s starts with the system", x->name);
    CallCtx *c = g_new0(CallCtx, 1);
    g_weak_ref_init(&c->group, G_OBJECT(x->owner));
    andesite_call("Services", "SetEnabled", g_variant_new("(sb)", x->name, adw_switch_row_get_active(row)), reason, s->actions,
                  on_changed, c);
}

static void on_start_stop(GtkButton *button, Ctx *x)
{
    Services *s = services_of(x->owner);
    if (!s)
        return;
    const char *method = g_object_get_data(G_OBJECT(button), "method");
    g_autofree char *reason = g_strdup_printf("%s the service %s", method, x->name);
    CallCtx *c = g_new0(CallCtx, 1);
    g_weak_ref_init(&c->group, G_OBJECT(x->owner));
    andesite_call("Services", method, g_variant_new("(s)", x->name), reason, s->actions, on_changed, c);
}

static void on_logs_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    CallCtx *c = data;
    g_autoptr(GtkWidget) group = g_weak_ref_get(&c->group);
    g_weak_ref_clear(&c->group);
    g_free(c);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *message = andesite_error_text(error);
    if (!reply) {
        if (message)
            andesite_toast(group, "%s", message);
        return;
    }
    if (!group || !gtk_widget_get_root(group))
        return;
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
    adw_dialog_present(dialog, group);
}

static void on_logs(GtkButton *button, Ctx *x)
{
    Services *s = services_of(x->owner);
    if (!s)
        return;
    CallCtx *c = g_new0(CallCtx, 1);
    g_weak_ref_init(&c->group, G_OBJECT(x->owner));
    andesite_call("Services", "Logs", g_variant_new("(s)", x->name), "Read the log of a service", s->actions, on_logs_ready, c);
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

static void on_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    Load *load = data;
    g_autoptr(GtkWidget) group = g_weak_ref_get(&load->group);
    guint serial = load->serial;
    g_weak_ref_clear(&load->group);
    g_free(load);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!group)
        return;
    Services *s = services_of(group);
    if (!s || serial != s->serial)
        return;
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        fill(group, list);
    } else {
        if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            return;
        g_autoptr(GVariant) none = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE_VARDICT, NULL, 0));
        g_autofree char *text = andesite_error_text(error);
        if (text)
            g_message("%s", text);
        fill(group, none);
    }
}

static void reload(GtkWidget *group)
{
    Services *s = services_of(group);
    if (!s)
        return;
    if (!s->mapped) {
        s->dirty = TRUE;
        return;
    }
    s->dirty = FALSE;
    s->serial++;
    cancel_loads(s);
    s->loads = g_cancellable_new();
    Load *load = g_new0(Load, 1);
    g_weak_ref_init(&load->group, G_OBJECT(group));
    load->serial = s->serial;
    andesite_call("Services", "ListServices", NULL, NULL, s->loads, on_loaded, load);
}

static void on_changed_signal(GVariant *params, gpointer group)
{
    Services *s = services_of(group);
    if (!s)
        return;
    if (!s->mapped) {
        s->dirty = TRUE;
        return;
    }
    reload(group);
}

/* Hidden pages only remember a refresh is due; the next map loads once. */
static void on_map(GtkWidget *page, gpointer group)
{
    Services *s = services_of(group);
    if (!s)
        return;
    s->mapped = TRUE;
    if (s->dirty)
        reload(group);
}

static void on_unmap(GtkWidget *page, gpointer group)
{
    Services *s = services_of(group);
    if (!s)
        return;
    s->mapped = FALSE;
    s->dirty = TRUE;
    s->serial++;
    cancel_loads(s);
}

GtkWidget *page_services_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, NULL, "Programs that run in the background for the whole system.");
    Services *s = g_new0(Services, 1);
    s->actions = g_cancellable_new();
    s->dirty = TRUE;
    g_object_set_data_full(G_OBJECT(group), "services", s, services_free);
    andesite_on_signal("Services", "ServicesChanged", group, on_changed_signal, group);
    g_signal_connect(page, "map", G_CALLBACK(on_map), group);
    g_signal_connect(page, "unmap", G_CALLBACK(on_unmap), group);
    return GTK_WIDGET(page);
}
