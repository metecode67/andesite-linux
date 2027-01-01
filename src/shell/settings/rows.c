#include "settings.h"
#include <math.h>

AdwPreferencesPage *page_new(void) { return ADW_PREFERENCES_PAGE(adw_preferences_page_new()); }

AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(adw_preferences_group_new());
    adw_preferences_group_set_title(group, title ? title : "");
    adw_preferences_group_set_description(group, description);
    adw_preferences_page_add(page, group);
    return group;
}

static void row_text(gpointer row, const char *title, const char *subtitle)
{
    adw_preferences_row_set_use_markup(row, FALSE);
    adw_preferences_row_set_title(row, title);
    if (subtitle)
        adw_action_row_set_subtitle(row, subtitle);
}

/* --- Bound to settings ---------------------------------------------------- */

GtkWidget *row_switch(AdwPreferencesGroup *group, const char *title, const char *subtitle, const char *key)
{
    GtkWidget *row = adw_switch_row_new();
    row_text(row, title, subtitle);
    g_settings_bind(andesite_settings(), key, row, "active", G_SETTINGS_BIND_DEFAULT);
    adw_preferences_group_add(group, row);
    return row;
}

typedef struct { char *key; char **values; gboolean is_int; } Choice;

static void choice_free(gpointer p)
{
    Choice *c = p;
    g_free(c->key);
    g_strfreev(c->values);
    g_free(c);
}

static gboolean choice_get(GValue *value, GVariant *variant, gpointer data)
{
    Choice *c = data;
    g_autofree char *text = c->is_int ? g_strdup_printf("%d", g_variant_get_int32(variant)) : g_variant_dup_string(variant, NULL);
    for (guint i = 0; c->values[i]; i++)
        if (g_str_equal(c->values[i], text)) {
            g_value_set_uint(value, i);
            return TRUE;
        }
    g_value_set_uint(value, GTK_INVALID_LIST_POSITION); /* set by hand to something else: show nothing */
    return TRUE;
}

static GVariant *choice_set(const GValue *value, const GVariantType *type, gpointer data)
{
    Choice *c = data;
    guint i = g_value_get_uint(value);
    if (i >= g_strv_length(c->values))
        return NULL;
    return c->is_int ? g_variant_new_int32(atoi(c->values[i])) : g_variant_new_string(c->values[i]);
}

GtkWidget *row_choice(AdwPreferencesGroup *group, const char *title, const char *subtitle, const char *key,
                      const char *const *values, const char *const *labels)
{
    GtkWidget *row = adw_combo_row_new();
    g_autoptr(GtkStringList) model = gtk_string_list_new(labels);
    g_autoptr(GVariant) now = g_settings_get_value(andesite_settings(), key);
    Choice *c = g_new0(Choice, 1);
    c->key = g_strdup(key);
    c->values = g_strdupv((char **)values);
    c->is_int = g_variant_is_of_type(now, G_VARIANT_TYPE_INT32);
    row_text(row, title, subtitle);
    adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
    g_settings_bind_with_mapping(andesite_settings(), key, row, "selected", G_SETTINGS_BIND_DEFAULT,
                                 choice_get, choice_set, c, choice_free);
    adw_preferences_group_add(group, row);
    return row;
}

#define SLIDER_COMMIT_MS 100

typedef struct {
    GSettings *settings;
    GtkAdjustment *adjustment;
    char *key;
    double pending;
    guint timer;
    gulong moved_handler;
    gulong changed_handler;
    gboolean pending_valid;
    gboolean is_int;
    gboolean syncing;
} Slider;

static void slider_write(Slider *s)
{
    if (!s->pending_valid)
        return;
    s->pending_valid = FALSE;
    if (s->is_int) {
        int value = (int)lround(s->pending);
        if (g_settings_get_int(s->settings, s->key) != value) {
            s->syncing = TRUE;
            g_settings_set_int(s->settings, s->key, value);
            s->syncing = FALSE;
        }
    } else {
        double value = s->pending;
        if (g_settings_get_double(s->settings, s->key) != value) {
            s->syncing = TRUE;
            g_settings_set_double(s->settings, s->key, value);
            s->syncing = FALSE;
        }
    }
}

static gboolean slider_commit(gpointer data)
{
    Slider *s = data;
    s->timer = 0;
    slider_write(s);
    return G_SOURCE_REMOVE;
}

static void slider_moved(GtkAdjustment *adjustment, Slider *s)
{
    if (s->syncing)
        return;
    s->pending = gtk_adjustment_get_value(adjustment);
    s->pending_valid = TRUE;
    if (s->timer)
        g_source_remove(s->timer);
    s->timer = g_timeout_add(SLIDER_COMMIT_MS, slider_commit, s);
}

static void slider_changed(GSettings *settings, const char *key, gpointer data)
{
    Slider *s = data;
    (void)settings;
    (void)key;
    if (s->syncing)
        return;
    if (s->timer) {
        g_source_remove(s->timer);
        s->timer = 0;
    }
    s->pending_valid = FALSE;
    double value = s->is_int ? g_settings_get_int(s->settings, s->key) : g_settings_get_double(s->settings, s->key);
    s->syncing = TRUE;
    gtk_adjustment_set_value(s->adjustment, value);
    s->syncing = FALSE;
}

static void slider_free(gpointer data)
{
    Slider *s = data;
    if (s->timer) {
        g_source_remove(s->timer);
        s->timer = 0;
    }
    if (s->changed_handler)
        g_signal_handler_disconnect(s->settings, s->changed_handler);
    if (s->moved_handler)
        g_signal_handler_disconnect(s->adjustment, s->moved_handler);
    slider_write(s);
    g_clear_object(&s->settings);
    g_clear_object(&s->adjustment);
    g_free(s->key);
    g_free(s);
}

GtkWidget *row_slider(AdwPreferencesGroup *group, const char *title, const char *subtitle, const char *key,
                      double min, double max, double step, const char *low_icon, const char *high_icon)
{
    GtkWidget *row = adw_action_row_new();
    GtkAdjustment *adjustment = gtk_adjustment_new(min, min, max, step, step * 5, 0);
    GtkWidget *scale = gtk_scale_new(GTK_ORIENTATION_HORIZONTAL, adjustment);
    g_autoptr(GVariant) now = g_settings_get_value(andesite_settings(), key);
    gboolean is_int = g_variant_is_of_type(now, G_VARIANT_TYPE_INT32);
    double initial = is_int ? (double)g_variant_get_int32(now) : g_variant_get_double(now);

    row_text(row, title, subtitle);
    gtk_widget_set_size_request(scale, 240, -1);
    gtk_widget_set_valign(scale, GTK_ALIGN_CENTER);
    gtk_accessible_update_property(GTK_ACCESSIBLE(scale), GTK_ACCESSIBLE_PROPERTY_LABEL, title, -1);
    if (low_icon)
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(low_icon));
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), scale);
    if (high_icon)
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(high_icon));

    gtk_adjustment_set_value(adjustment, initial);
    Slider *s = g_new0(Slider, 1);
    s->settings = g_object_ref(andesite_settings());
    s->adjustment = g_object_ref(adjustment);
    s->key = g_strdup(key);
    s->is_int = is_int;
    s->moved_handler = g_signal_connect(adjustment, "value-changed", G_CALLBACK(slider_moved), s);
    g_autofree char *changed = g_strdup_printf("changed::%s", key);
    s->changed_handler = g_signal_connect(s->settings, changed, G_CALLBACK(slider_changed), s);
    g_object_set_data_full(G_OBJECT(row), "slider", s, slider_free);
    adw_preferences_group_add(group, row);
    return row;
}

/* --- Bound to andesited --------------------------------------------------- */

GtkWidget *row_info(AdwPreferencesGroup *group, const char *title, const char *value)
{
    GtkWidget *row = adw_action_row_new(), *label = gtk_label_new(value);
    row_text(row, title, NULL);
    gtk_label_set_selectable(GTK_LABEL(label), TRUE);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(label), 1);
    gtk_widget_set_can_focus(label, FALSE);
    gtk_widget_add_css_class(label, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
    g_object_set_data(G_OBJECT(row), "value-label", label);
    adw_preferences_group_add(group, row);
    return row;
}

void row_info_set(GtkWidget *row, const char *value)
{
    gtk_label_set_label(g_object_get_data(G_OBJECT(row), "value-label"), value && *value ? value : "Unknown");
}

typedef struct { GtkWidget *row; char *iface, *prop, *method, *reason; gboolean updating; } SystemRow;

static void system_row_free(gpointer p)
{
    SystemRow *s = p;
    g_free(s->iface);
    g_free(s->prop);
    g_free(s->method);
    g_free(s->reason);
    g_free(s);
}

static SystemRow *system_row(GtkWidget *row, const char *iface, const char *prop, const char *method, const char *reason)
{
    SystemRow *s = g_new0(SystemRow, 1);
    *s = (SystemRow){ row, g_strdup(iface), g_strdup(prop), g_strdup(method), g_strdup(reason), FALSE };
    g_object_set_data_full(G_OBJECT(row), "system-row", s, system_row_free);
    return s;
}

static void update_info(gpointer data)
{
    SystemRow *s = data;
    g_autofree char *value = andesite_get_string(s->iface, s->prop, "");
    row_info_set(s->row, value);
}

GtkWidget *row_system_info(AdwPreferencesGroup *group, const char *title, const char *iface, const char *prop)
{
    GtkWidget *row = row_info(group, title, "");
    andesite_watch(iface, row, update_info, system_row(row, iface, prop, NULL, NULL));
    return row;
}

static void update_switch(gpointer data)
{
    SystemRow *s = data;
    s->updating = TRUE;
    adw_switch_row_set_active(ADW_SWITCH_ROW(s->row), andesite_get_bool(s->iface, s->prop, FALSE));
    gtk_widget_set_sensitive(s->row, andesite_system_available());
    s->updating = FALSE;
}

static void on_switch_called(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) row = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!reply) {
        g_autofree char *text = andesite_error_text(error);
        if (text)
            andesite_toast(row, "%s", text);
        update_switch(g_object_get_data(G_OBJECT(row), "system-row"));
    }
}

static void on_switch(GtkWidget *row, GParamSpec *pspec, SystemRow *s)
{
    if (!s->updating)
        andesite_call(s->iface, s->method, g_variant_new("(b)", adw_switch_row_get_active(ADW_SWITCH_ROW(row))),
                      s->reason, NULL, on_switch_called, g_object_ref(row));
}

GtkWidget *row_system_switch(AdwPreferencesGroup *group, const char *title, const char *subtitle,
                             const char *iface, const char *prop, const char *method, const char *reason)
{
    GtkWidget *row = adw_switch_row_new();
    SystemRow *s = system_row(row, iface, prop, method, reason);
    row_text(row, title, subtitle);
    g_signal_connect(row, "notify::active", G_CALLBACK(on_switch), s);
    andesite_watch(iface, row, update_switch, s);
    adw_preferences_group_add(group, row);
    return row;
}

/* --- Buttons and lists ---------------------------------------------------- */

GtkWidget *row_button(AdwPreferencesGroup *group, const char *title, const char *subtitle, GCallback clicked, gpointer data)
{
    GtkWidget *row = adw_action_row_new();
    row_text(row, title, subtitle);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("go-next-symbolic"));
    g_signal_connect(row, "activated", clicked, data);
    if (group)
        adw_preferences_group_add(group, row);
    return row;
}

GtkWidget *flat_button(const char *what, const char *tooltip, gboolean is_icon)
{
    GtkWidget *button = is_icon ? gtk_button_new_from_icon_name(what) : gtk_button_new_with_label(what);
    gtk_widget_set_valign(button, GTK_ALIGN_CENTER);
    if (is_icon)
        gtk_widget_add_css_class(button, "flat");
    gtk_widget_set_tooltip_text(button, tooltip);
    return button;
}

void group_track(AdwPreferencesGroup *group, GtkWidget *row)
{
    GPtrArray *rows = g_object_get_data(G_OBJECT(group), "rows");
    if (!rows) {
        rows = g_ptr_array_new();
        g_object_set_data_full(G_OBJECT(group), "rows", rows, (GDestroyNotify)g_ptr_array_unref);
    }
    g_ptr_array_add(rows, row);
    if (!gtk_widget_get_parent(row))
        adw_preferences_group_add(group, row);
}

void group_clear(AdwPreferencesGroup *group)
{
    GPtrArray *rows = g_object_get_data(G_OBJECT(group), "rows");
    for (guint i = 0; rows && i < rows->len; i++)
        adw_preferences_group_remove(group, rows->pdata[i]);
    if (rows)
        g_ptr_array_set_size(rows, 0);
}

/* A visited Settings page stays rooted in the stack while another page is
 * visible. Track the page, not individual groups: empty device lists can
 * hide their own group and must still discover the first device. */
typedef struct {
    GWeakRef page;
    gulong map, unmap;
    char *iface, *method;
    FillFunc fill;
    gboolean dirty;
    GCancellable *cancel;
} ListLoad;

typedef struct {
    GWeakRef owner;
    GCancellable *cancel;
} Load;

static void list_suspend(ListLoad *state)
{
    g_autoptr(GCancellable) active = g_steal_pointer(&state->cancel);
    if (active) {
        state->dirty = TRUE;
        g_cancellable_cancel(active);
    }
}

static void list_load_free(gpointer data)
{
    ListLoad *state = data;
    list_suspend(state);
    g_weak_ref_clear(&state->page);
    g_free(state->iface);
    g_free(state->method);
    g_free(state);
}

static void on_list(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    Load *load = data;
    g_autoptr(GtkWidget) owner = g_weak_ref_get(&load->owner);
    g_autoptr(GCancellable) token = load->cancel;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_weak_ref_clear(&load->owner);
    g_free(load);
    if (!owner)
        return;
    ListLoad *state = g_object_get_data(G_OBJECT(owner), "list-load");
    if (!state || state->cancel != token)
        return; /* superseded, suspended or closed */
    g_clear_object(&state->cancel);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return;
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        state->fill(owner, list);
    } else {
        g_autoptr(GVariant) none = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE_VARDICT, NULL, 0));
        g_autofree char *text = andesite_error_text(error);
        if (text)
            g_message("%s", text);
        state->fill(owner, none);
    }
}

static void list_resume(GtkWidget *page, GtkWidget *owner)
{
    ListLoad *state = g_object_get_data(G_OBJECT(owner), "list-load");
    if (!state->dirty || !gtk_widget_get_root(owner) || !gtk_widget_get_mapped(page))
        return;
    state->dirty = FALSE;
    state->cancel = g_cancellable_new();
    Load *load = g_new0(Load, 1);
    g_weak_ref_init(&load->owner, owner);
    load->cancel = g_object_ref(state->cancel);
    andesite_call(state->iface, state->method, NULL, NULL, state->cancel, on_list, load);
}

static void list_unmap(GtkWidget *page, GtkWidget *owner)
{
    (void)page;
    list_suspend(g_object_get_data(G_OBJECT(owner), "list-load"));
}

static void list_sync(GtkWidget *owner, GParamSpec *pspec, gpointer unused)
{
    (void)pspec;
    (void)unused;
    ListLoad *state = g_object_get_data(G_OBJECT(owner), "list-load");
    g_autoptr(GtkWidget) old = g_weak_ref_get(&state->page);
    GtkWidget *page = NULL;
    if (gtk_widget_get_root(owner)) {
        page = ADW_IS_PREFERENCES_PAGE(owner) ? owner : gtk_widget_get_ancestor(owner, ADW_TYPE_PREFERENCES_PAGE);
        if (!page)
            page = owner;
    }
    if (page != old) {
        if (old) {
            g_signal_handler_disconnect(old, state->map);
            g_signal_handler_disconnect(old, state->unmap);
        }
        list_suspend(state);
        g_weak_ref_set(&state->page, page);
        if (page) {
            state->map = g_signal_connect_object(page, "map", G_CALLBACK(list_resume), owner, 0);
            state->unmap = g_signal_connect_object(page, "unmap", G_CALLBACK(list_unmap), owner, 0);
        }
    }
    if (page)
        list_resume(page, owner);
}

void load_list(GtkWidget *owner, const char *iface, const char *method, FillFunc fill)
{
    ListLoad *state = g_object_get_data(G_OBJECT(owner), "list-load");
    if (!state) {
        state = g_new0(ListLoad, 1);
        g_weak_ref_init(&state->page, NULL);
        g_object_set_data_full(G_OBJECT(owner), "list-load", state, list_load_free);
        g_signal_connect(owner, "notify::root", G_CALLBACK(list_sync), NULL);
    }
    list_suspend(state);
    g_set_str(&state->iface, iface);
    g_set_str(&state->method, method);
    state->fill = fill;
    state->dirty = TRUE;
    list_sync(owner, NULL, NULL);
}

char *format_size(guint64 bytes) { return g_format_size_full(bytes, G_FORMAT_SIZE_IEC_UNITS); }

/* --- Forms ---------------------------------------------------------------- */

AdwDialog *form_dialog(const char *title, const char *confirm, GtkWidget *page, GCallback apply, gpointer data)
{
    AdwDialog *dialog = adw_dialog_new();
    GtkWidget *view = adw_toolbar_view_new(), *header = adw_header_bar_new(), *toasts = adw_toast_overlay_new();
    GtkWidget *cancel = gtk_button_new_with_label("Cancel"), *ok = gtk_button_new_with_label(confirm);

    adw_header_bar_set_show_start_title_buttons(ADW_HEADER_BAR(header), FALSE);
    adw_header_bar_set_show_end_title_buttons(ADW_HEADER_BAR(header), FALSE);
    adw_header_bar_pack_start(ADW_HEADER_BAR(header), cancel);
    adw_header_bar_pack_end(ADW_HEADER_BAR(header), ok);
    gtk_widget_add_css_class(ok, "suggested-action");
    g_signal_connect_swapped(cancel, "clicked", G_CALLBACK(adw_dialog_close), dialog);
    g_signal_connect(ok, "clicked", apply, data);
    g_object_set_data(G_OBJECT(dialog), "ok", ok);
    g_object_set_data(G_OBJECT(ok), "dialog", dialog);

    adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
    adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), page);
    adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), view);
    adw_dialog_set_title(dialog, title);
    adw_dialog_set_content_width(dialog, 460);
    adw_dialog_set_child(dialog, toasts);
    adw_dialog_set_default_widget(dialog, ok);
    return dialog;
}
