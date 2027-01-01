#include "settings.h"
#include <math.h>

/* wlr-randr reports what the compositor knows; andesite-session applies the settings. */

typedef struct { int w, h; double hz; gboolean current, preferred; } Mode;
typedef struct { char *name, *title; double scale; GArray *modes; } Output;

static void output_free(gpointer p)
{
    Output *o = p;
    g_free(o->name);
    g_free(o->title);
    g_array_unref(o->modes);
    g_free(o);
}

static GPtrArray *parse_outputs(const char *text)
{
    GPtrArray *outputs = g_ptr_array_new_with_free_func(output_free);
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    Output *o = NULL;
    for (int i = 0; lines[i]; i++) {
        Mode m = { 0 };
        if (*lines[i] && !g_ascii_isspace(*lines[i])) {
            const char *space = strchr(lines[i], ' ');
            o = g_new0(Output, 1);
            o->name = space ? g_strndup(lines[i], space - lines[i]) : g_strdup(lines[i]);
            o->title = g_strdup(space ? space + 1 : lines[i]);
            g_strdelimit(o->title, "\"", ' ');
            char *paren = strrchr(o->title, '(');       /* "(eDP-1)" at the end */
            if (paren && paren != o->title)
                *paren = 0;
            g_strstrip(o->title);
            o->scale = 1;
            o->modes = g_array_new(FALSE, FALSE, sizeof(Mode));
            g_ptr_array_add(outputs, o);
        } else if (o && sscanf(lines[i], " %dx%d px, %lf Hz", &m.w, &m.h, &m.hz) == 3) {
            m.current = strstr(lines[i], "current") != NULL;
            m.preferred = strstr(lines[i], "preferred") != NULL;
            g_array_append_val(o->modes, m);
        } else if (o && strstr(lines[i], "Scale:")) {
            o->scale = g_ascii_strtod(strstr(lines[i], "Scale:") + 6, NULL);
        }
    }
    return outputs;
}

static void put_string(const char *key, const char *output, const char *value)
{
    g_autoptr(GVariant) old = g_settings_get_value(andesite_settings(), key);
    GVariantBuilder b;
    GVariantIter iter;
    const char *k, *v;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{ss}"));
    g_variant_iter_init(&iter, old);
    while (g_variant_iter_next(&iter, "{&s&s}", &k, &v))
        if (!g_str_equal(k, output))
            g_variant_builder_add(&b, "{ss}", k, v);
    if (value)
        g_variant_builder_add(&b, "{ss}", output, value);
    g_settings_set_value(andesite_settings(), key, g_variant_builder_end(&b));
}

static void put_scale(const char *output, double value)
{
    g_autoptr(GVariant) old = g_settings_get_value(andesite_settings(), "display-scale");
    GVariantBuilder b;
    GVariantIter iter;
    const char *k;
    double v;
    g_variant_builder_init(&b, G_VARIANT_TYPE("a{sd}"));
    g_variant_iter_init(&iter, old);
    while (g_variant_iter_next(&iter, "{&sd}", &k, &v))
        if (!g_str_equal(k, output))
            g_variant_builder_add(&b, "{sd}", k, v);
    g_variant_builder_add(&b, "{sd}", output, value);
    g_settings_set_value(andesite_settings(), "display-scale", g_variant_builder_end(&b));
}

/* A mode the screen cannot show must not lock anybody out: go back unless confirmed. */
typedef struct { AdwDialog *dialog; AdwComboRow *row; char *output, *old; guint previous; int left; guint timer; } Confirm;

static void confirm_revert(Confirm *c)
{
    put_string("display-mode", c->output, *c->old ? c->old : NULL);
    /* The row kept the unconfirmed choice; show the setting again without asking twice. */
    g_object_set_data(G_OBJECT(c->row), "updating", GINT_TO_POINTER(1));
    adw_combo_row_set_selected(c->row, c->previous);
    g_object_set_data(G_OBJECT(c->row), "updating", NULL);
    g_object_set_data(G_OBJECT(c->row), "old", GUINT_TO_POINTER(c->previous));
}

static void confirm_free(Confirm *c)
{
    if (c->timer)
        g_source_remove(c->timer);
    g_clear_object(&c->row);
    g_free(c->output);
    g_free(c->old);
    g_free(c);
}

static void on_confirm_gone(gpointer data, GObject *dialog)
{
    Confirm *c = data;
    /* The dialog was destroyed without a response (for example the window closed): go back. */
    confirm_revert(c);
    confirm_free(c);
}

static void on_confirm(AdwAlertDialog *dialog, const char *response, Confirm *c)
{
    g_object_weak_unref(G_OBJECT(c->dialog), on_confirm_gone, c);
    if (!g_str_equal(response, "keep"))
        confirm_revert(c);
    confirm_free(c);
}

static gboolean confirm_tick(gpointer data)
{
    Confirm *c = data;
    if (c->left <= 0) {
        c->timer = 0;
        adw_dialog_close(c->dialog); /* gives the close response, "back" */
        return G_SOURCE_REMOVE;
    }
    g_autofree char *body = g_strdup_printf("The old resolution comes back in %d second%s.", c->left, c->left == 1 ? "" : "s");
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(c->dialog), body);
    c->left--;
    return G_SOURCE_CONTINUE;
}

static void on_mode(AdwComboRow *row, GParamSpec *pspec, gpointer data)
{
    GStrv values = g_object_get_data(G_OBJECT(row), "values");
    guint i = adw_combo_row_get_selected(row), old = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "old"));
    if (g_object_get_data(G_OBJECT(row), "updating") || i == old || i >= g_strv_length(values))
        return;
    const char *output = g_object_get_data(G_OBJECT(row), "output");
    Confirm *c = g_new0(Confirm, 1);
    c->row = g_object_ref(row);
    c->previous = old;
    c->output = g_strdup(output);
    c->old = g_strdup(values[old]);
    c->left = 15;
    put_string("display-mode", output, values[i]);
    g_object_set_data(G_OBJECT(row), "old", GUINT_TO_POINTER(i));
    c->dialog = adw_alert_dialog_new("Keep this resolution?", "");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(c->dialog), "back", "Go back", "keep", "Keep", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(c->dialog), "keep", ADW_RESPONSE_SUGGESTED);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(c->dialog), "back");
    g_signal_connect(c->dialog, "response", G_CALLBACK(on_confirm), c);
    g_object_weak_ref(G_OBJECT(c->dialog), on_confirm_gone, c);
    confirm_tick(c);
    c->timer = g_timeout_add_seconds(1, confirm_tick, c);
    adw_dialog_present(c->dialog, GTK_WIDGET(row));
}

static const double scales[] = { 1, 1.25, 1.5, 1.75, 2, 2.5, 3 };

static void on_scale(AdwComboRow *row, GParamSpec *pspec, gpointer data)
{
    guint i = adw_combo_row_get_selected(row);
    if (i < G_N_ELEMENTS(scales))
        put_scale(g_object_get_data(G_OBJECT(row), "output"), scales[i]);
}

static GtkWidget *combo(AdwPreferencesGroup *group, const char *title, const char *subtitle, char **labels, guint selected, const char *output)
{
    GtkWidget *row = adw_combo_row_new();
    g_autoptr(GtkStringList) model = gtk_string_list_new((const char *const *)labels);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    if (subtitle)
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
    adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(model));
    adw_combo_row_set_selected(ADW_COMBO_ROW(row), selected);
    g_object_set_data_full(G_OBJECT(row), "output", g_strdup(output), g_free);
    adw_preferences_group_add(group, row);
    return row;
}

static void show_outputs(AdwPreferencesPage *page, GPtrArray *outputs)
{
    GPtrArray *groups = g_object_get_data(G_OBJECT(page), "groups");
    for (guint i = 0; i < groups->len; i++)
        adw_preferences_page_remove(page, groups->pdata[i]);
    g_ptr_array_set_size(groups, 0);
    for (guint i = 0; i < outputs->len; i++) {
        Output *o = outputs->pdata[i];
        AdwPreferencesGroup *group = group_new(page, g_str_has_prefix(o->name, "eDP") || g_str_has_prefix(o->name, "LVDS") ? "Built-in screen" : o->title, NULL);
        g_autoptr(GStrvBuilder) labels = g_strv_builder_new(), values = g_strv_builder_new();
        guint selected = 0, n = 0;
        for (guint j = 0; j < o->modes->len; j++) {
            Mode *m = &g_array_index(o->modes, Mode, j);
            g_strv_builder_take(labels, g_strdup_printf("%d × %d, %.0f Hz%s", m->w, m->h, m->hz, m->preferred ? " (best)" : ""));
            char hz[G_ASCII_DTOSTR_BUF_SIZE];
            g_ascii_formatd(hz, sizeof hz, "%.3f", m->hz);
            g_strv_builder_take(values, g_strdup_printf("%dx%d@%s", m->w, m->h, hz));
            selected = m->current ? n : selected;
            n++;
        }
        g_auto(GStrv) l = g_strv_builder_end(labels);
        char **v = g_strv_builder_end(values);
        if (n) {
            GtkWidget *row = combo(group, "Resolution", NULL, l, selected, o->name);
            g_object_set_data_full(G_OBJECT(row), "values", v, (GDestroyNotify)g_strfreev);
            g_object_set_data(G_OBJECT(row), "old", GUINT_TO_POINTER(selected));
            g_signal_connect(row, "notify::selected", G_CALLBACK(on_mode), NULL);
        } else {
            g_strfreev(v);
        }
        guint s = 0;
        for (guint j = 0; j < G_N_ELEMENTS(scales); j++)
            s = fabs(scales[j] - o->scale) < fabs(scales[s] - o->scale) ? j : s;
        char *names[] = { "100 %", "125 %", "150 %", "175 %", "200 %", "250 %", "300 %", NULL };
        GtkWidget *row = combo(group, "Scale", "How large everything is on this screen", names, s, o->name);
        g_signal_connect(row, "notify::selected", G_CALLBACK(on_scale), NULL);
        g_ptr_array_add(groups, group);
    }
}

typedef struct {
    GCancellable *cancel;
    GSubprocess *proc;
} Randr;

typedef struct {
    GWeakRef page;
    GCancellable *cancel;
} RandrJob;

static void randr_free(gpointer data)
{
    Randr *r = data;
    if (r->cancel)
        g_cancellable_cancel(r->cancel);
    if (r->proc)
        g_subprocess_force_exit(r->proc);
    g_clear_object(&r->cancel);
    g_clear_object(&r->proc);
    g_free(r);
}

static void on_randr(GObject *source, GAsyncResult *result, gpointer data)
{
    RandrJob *job = data;
    g_autofree char *text = NULL;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), result, &text, NULL, &error);
    gboolean cancelled = g_cancellable_is_cancelled(job->cancel);
    g_autoptr(GtkWidget) page = g_weak_ref_get(&job->page);
    g_weak_ref_clear(&job->page);
    g_clear_object(&job->cancel);
    g_free(job);
    if (cancelled || !page || !gtk_widget_get_root(page))
        return;
    Randr *r = g_object_get_data(G_OBJECT(page), "randr");
    if (r && r->proc == G_SUBPROCESS(source))
        g_clear_object(&r->proc);
    if (!ok || !text) {
        if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            g_message("wlr-randr: %s", error ? error->message : "no output");
        return;
    }
    g_autoptr(GPtrArray) outputs = parse_outputs(text);
    show_outputs(ADW_PREFERENCES_PAGE(page), outputs);
}

static void reload(GtkWidget *page)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error, "wlr-randr", NULL);
    if (!p) {
        g_message("%s", error->message);
        return;
    }
    Randr *r = g_new0(Randr, 1);
    r->cancel = g_cancellable_new();
    r->proc = g_object_ref(p);
    g_object_set_data_full(G_OBJECT(page), "randr", r, randr_free);
    RandrJob *job = g_new0(RandrJob, 1);
    g_weak_ref_init(&job->page, page);
    job->cancel = g_object_ref(r->cancel);
    g_subprocess_communicate_utf8_async(p, NULL, r->cancel, on_randr, job);
}

static void on_monitors(GListModel *monitors, guint pos, guint removed, guint added, gpointer page) { reload(page); }

/* --- Brightness and night light ------------------------------------------- */

#define BRIGHTNESS_COMMIT_MS 100

typedef struct {
    GtkRange *scale;
    double pending, sent, observed;
    guint timer;
    gboolean pending_valid, have_observed, awaiting;
} Brightness;

static void brightness_cancel(Brightness *b)
{
    g_clear_handle_id(&b->timer, g_source_remove);
}

static void brightness_send(Brightness *b)
{
    if (!b->pending_valid)
        return;
    b->pending_valid = FALSE;
    b->sent = b->pending;
    /* A no-op need not produce a PropertiesChanged. */
    b->awaiting = b->awaiting || !b->have_observed || b->observed != b->sent;
    andesite_run(GTK_WIDGET(b->scale), "Backlight", "SetBrightness", g_variant_new("(d)", b->pending), NULL);
}

static gboolean brightness_commit(gpointer data)
{
    Brightness *b = data;
    b->timer = 0;
    brightness_send(b);
    return G_SOURCE_REMOVE;
}

static void brightness_flush(GtkWidget *widget, gpointer data)
{
    Brightness *b = data;
    brightness_cancel(b);
    brightness_send(b);
}

static void brightness_free(gpointer data)
{
    Brightness *b = data;
    brightness_cancel(b);
    g_free(b);
}

static void on_brightness(GtkRange *range, gpointer data)
{
    Brightness *b = g_object_get_data(G_OBJECT(range), "brightness");
    if (!b || g_object_get_data(G_OBJECT(range), "updating"))
        return;
    b->pending = gtk_range_get_value(range);
    b->pending_valid = TRUE;
    /* Flush on the first event's deadline, not the last: a long continuous
     * drag should move the backlight while the user is still choosing. */
    if (!b->timer)
        b->timer = g_timeout_add(BRIGHTNESS_COMMIT_MS, brightness_commit, b);
}

static void brightness_bind(GtkRange *scale)
{
    Brightness *b = g_new0(Brightness, 1);
    b->scale = scale;
    g_object_set_data_full(G_OBJECT(scale), "brightness", b, brightness_free);
    g_signal_connect(scale, "unmap", G_CALLBACK(brightness_flush), b);
    g_signal_connect(scale, "destroy", G_CALLBACK(brightness_flush), b);
    g_signal_connect(scale, "value-changed", G_CALLBACK(on_brightness), NULL);
}

static void update_brightness(gpointer scale)
{
    Brightness *b = g_object_get_data(G_OBJECT(scale), "brightness");
    /* A client can retain the scale after its window and row are gone. */
    GtkWidget *row = gtk_widget_get_ancestor(GTK_WIDGET(scale), ADW_TYPE_ACTION_ROW);
    if (!row)
        return;
    gboolean available = andesite_get_bool("Backlight", "Available", FALSE);
    if (!available) {
        /* Hiding the row unmaps the scale; do not flush a vanished device. */
        brightness_cancel(b);
        b->pending_valid = b->have_observed = b->awaiting = FALSE;
    }
    gtk_widget_set_visible(row, available);
    if (!available)
        return;

    double value = andesite_get_double("Backlight", "Brightness", 1);
    gboolean changed = !b->have_observed || value != b->observed;
    gboolean feedback = b->awaiting;
    b->observed = value;
    b->have_observed = TRUE;
    if (value == b->sent || (!b->pending_valid && changed))
        b->awaiting = FALSE;
    /* The daemon reports hardware steps (not necessarily the exact requested
     * double) and no origin. An older write's readback must not erase a newer
     * unsent keyboard/scroll edit. A repeated snapshot isn't an edit either. */
    if ((gtk_widget_get_state_flags(GTK_WIDGET(scale)) & GTK_STATE_FLAG_ACTIVE) ||
        (b->pending_valid && (feedback || !changed)))
        return;

    brightness_cancel(b);
    b->pending_valid = FALSE;
    g_object_set_data(scale, "updating", GINT_TO_POINTER(1));
    gtk_range_set_value(GTK_RANGE(scale), value);
    g_object_set_data(scale, "updating", NULL);
}

static void on_schedule(GSettings *s, const char *key, gpointer row) { gtk_widget_set_visible(row, g_settings_get_boolean(s, "night-light-schedule")); }

static const char *const hours[] = { "1080", "1140", "1200", "1260", "1320", "1380", "0", NULL };
static const char *const hour_names[] = { "18:00", "19:00", "20:00", "21:00", "22:00", "23:00", "Midnight", NULL };
static const char *const mornings[] = { "300", "360", "420", "480", "540", NULL };
static const char *const morning_names[] = { "5:00", "6:00", "7:00", "8:00", "9:00", NULL };

GtkWidget *page_display_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *light = group_new(page, NULL, NULL);
    GtkWidget *row = adw_action_row_new(), *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.02, 1, 0.05);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), "Brightness");
    gtk_widget_set_size_request(scale, 260, -1);
    gtk_widget_set_valign(scale, GTK_ALIGN_CENTER);
    gtk_accessible_update_property(GTK_ACCESSIBLE(scale), GTK_ACCESSIBLE_PROPERTY_LABEL, "Brightness", -1);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("display-brightness-symbolic"));
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), scale);
    adw_preferences_group_add(light, row);
    brightness_bind(GTK_RANGE(scale));
    andesite_watch("Backlight", scale, update_brightness, scale);

    AdwPreferencesGroup *night = group_new(page, "Night light", "Warmer colors in the evening are easier on the eyes.");
    row_switch(night, "On now", NULL, "night-light");
    row_switch(night, "Turn on every evening", NULL, "night-light-schedule");
    GtkWidget *from = row_choice(night, "From", NULL, "night-light-from", hours, hour_names);
    GtkWidget *to = row_choice(night, "To", NULL, "night-light-to", mornings, morning_names);
    row_slider(night, "Color", "Left is warmer", "night-light-temperature", 1700, 6500, 100, NULL, NULL);
    GtkWidget *times[] = { from, to };
    for (int i = 0; i < 2; i++) {
        g_signal_connect_object(andesite_settings(), "changed::night-light-schedule", G_CALLBACK(on_schedule), times[i], 0);
        on_schedule(andesite_settings(), NULL, times[i]);
    }

    g_object_set_data_full(G_OBJECT(page), "groups", g_ptr_array_new(), (GDestroyNotify)g_ptr_array_unref);
    g_signal_connect_object(gdk_display_get_monitors(gdk_display_get_default()), "items-changed", G_CALLBACK(on_monitors), page, 0);
    reload(GTK_WIDGET(page));
    return GTK_WIDGET(page);
}
