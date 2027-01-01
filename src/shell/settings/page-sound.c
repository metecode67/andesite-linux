#include "settings.h"
#include <audio.h>
#include <math.h>

#define VOLUME_COMMIT_MS 100
#define VOLUME_STEP_EPSILON 0.004

typedef struct {
    guint id;
    double pending, sent, observed;
    guint timer;
    gboolean pending_valid, have_observed, awaiting;
} Volume;

typedef struct {
    AdwPreferencesGroup *outputs, *inputs, *streams;
    GtkWidget *off;
    gboolean updating;
    char *shape;      /* which rows exist; volumes alone do not rebuild them */
} Sound;

static void sound_free(gpointer p)
{
    Sound *s = p;
    g_signal_handlers_disconnect_by_data(andesite_audio_get(), s);
    g_free(s->shape);
    g_free(s);
}

static void volume_cancel(Volume *v)
{
    g_clear_handle_id(&v->timer, g_source_remove);
}

static void volume_send(Volume *v)
{
    if (!v->pending_valid)
        return;
    v->pending_valid = FALSE;
    v->sent = v->pending;
    /* A no-op need not produce a changed signal. */
    v->awaiting = v->awaiting || !v->have_observed || fabs(v->observed - v->sent) > VOLUME_STEP_EPSILON;
    andesite_audio_set_volume(andesite_audio_get(), v->id, v->pending);
}

static gboolean volume_commit(gpointer data)
{
    Volume *v = data;
    v->timer = 0;
    volume_send(v);
    return G_SOURCE_REMOVE;
}

static void volume_flush(GtkWidget *widget, gpointer data)
{
    (void)widget;
    Volume *v = data;
    volume_cancel(v);
    volume_send(v);
}

static void volume_free(gpointer data)
{
    Volume *v = data;
    volume_cancel(v);
    volume_send(v);
    g_free(v);
}

static void on_volume(GtkRange *range, Sound *s)
{
    if (s->updating)
        return;
    Volume *v = g_object_get_data(G_OBJECT(range), "volume");
    if (!v)
        return;
    v->pending = gtk_range_get_value(range);
    v->pending_valid = TRUE;
    /* Flush on the first event's deadline, not the last, so a long drag
     * changes the volume while the user is still choosing. */
    if (!v->timer)
        v->timer = g_timeout_add(VOLUME_COMMIT_MS, volume_commit, v);
}

static void on_mute(GtkToggleButton *button, Sound *s)
{
    if (!s->updating)
        andesite_audio_set_muted(andesite_audio_get(), GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button), "id")), gtk_toggle_button_get_active(button));
}

static void on_default(GtkCheckButton *check, Sound *s)
{
    if (!s->updating && gtk_check_button_get_active(check))
        andesite_audio_set_default(andesite_audio_get(), GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(check), "id")));
}

static void show_node(GtkWidget *row, const AndesiteAudioNode *n, AndesiteAudioKind kind)
{
    GtkWidget *mute = g_object_get_data(G_OBJECT(row), "mute"), *check = g_object_get_data(G_OBJECT(row), "check");
    GtkRange *range = g_object_get_data(G_OBJECT(row), "range");
    Volume *v = g_object_get_data(G_OBJECT(range), "volume");
    if (v) {
        double value = n->volume;
        gboolean changed = !v->have_observed || fabs(value - v->observed) > VOLUME_STEP_EPSILON;
        gboolean feedback = v->awaiting;
        v->observed = value;
        v->have_observed = TRUE;
        if (fabs(value - v->sent) <= VOLUME_STEP_EPSILON || (!v->pending_valid && changed))
            v->awaiting = FALSE;
        /* A delayed mixer update must not pull the slider back from under the
         * pointer or erase a newer change waiting for its commit. */
        if (!(gtk_widget_get_state_flags(GTK_WIDGET(range)) & GTK_STATE_FLAG_ACTIVE) &&
            !(v->pending_valid && (feedback || !changed))) {
            volume_cancel(v);
            v->pending_valid = FALSE;
            if (fabs(gtk_range_get_value(range) - value) > VOLUME_STEP_EPSILON)
                gtk_range_set_value(range, value);
        }
    } else if (fabs(gtk_range_get_value(range) - n->volume) > VOLUME_STEP_EPSILON) {
        gtk_range_set_value(range, n->volume);
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(mute), n->muted);
    gtk_button_set_icon_name(GTK_BUTTON(mute), kind != ANDESITE_AUDIO_INPUT ? andesite_volume_icon(n->volume, n->muted) :
                             n->muted ? "microphone-disabled-symbolic" : "audio-input-microphone-symbolic");
    if (check)
        gtk_check_button_set_active(GTK_CHECK_BUTTON(check), n->is_default);
}

static void add_node(Sound *s, AdwPreferencesGroup *group, const AndesiteAudioNode *n, AndesiteAudioKind kind, GtkWidget **radio)
{
    GtkWidget *row = adw_action_row_new(), *mute = gtk_toggle_button_new(), *scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.05);
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), n->name);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(n->icon ? n->icon : "audio-card-symbolic"));
    if (radio) {
        GtkWidget *check = gtk_check_button_new();
        gtk_check_button_set_group(GTK_CHECK_BUTTON(check), *radio ? GTK_CHECK_BUTTON(*radio) : NULL);
        *radio = check;
        g_object_set_data(G_OBJECT(check), "id", GUINT_TO_POINTER(n->id));
        g_object_set_data(G_OBJECT(row), "check", check);
        gtk_widget_set_tooltip_text(check, "Use this device");
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), check);
        adw_action_row_set_activatable_widget(ADW_ACTION_ROW(row), check);
        g_signal_connect(check, "toggled", G_CALLBACK(on_default), s);
    }
    gtk_widget_add_css_class(mute, "flat");
    gtk_widget_set_valign(mute, GTK_ALIGN_CENTER);
    gtk_widget_set_tooltip_text(mute, "Mute");
    gtk_widget_set_valign(scale, GTK_ALIGN_CENTER);
    gtk_widget_set_size_request(scale, 220, -1);
    gtk_accessible_update_property(GTK_ACCESSIBLE(scale), GTK_ACCESSIBLE_PROPERTY_LABEL, "Volume", -1);
    g_object_set_data(G_OBJECT(mute), "id", GUINT_TO_POINTER(n->id));
    g_object_set_data(G_OBJECT(scale), "id", GUINT_TO_POINTER(n->id));
    Volume *v = g_new0(Volume, 1);
    v->id = n->id;
    g_object_set_data_full(G_OBJECT(scale), "volume", v, volume_free);
    g_signal_connect(scale, "unmap", G_CALLBACK(volume_flush), v);
    g_signal_connect(scale, "destroy", G_CALLBACK(volume_flush), v);
    g_object_set_data(G_OBJECT(row), "mute", mute);
    g_object_set_data(G_OBJECT(row), "range", scale);
    g_object_set_data(G_OBJECT(row), "id", GUINT_TO_POINTER(n->id));
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), mute);
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), scale);
    g_signal_connect(mute, "toggled", G_CALLBACK(on_mute), s);
    g_signal_connect(scale, "value-changed", G_CALLBACK(on_volume), s);
    group_track(group, row);
}

static void update(Sound *s)
{
    AndesiteAudio *audio = andesite_audio_get();
    AdwPreferencesGroup *groups[] = { [ANDESITE_AUDIO_OUTPUT] = s->outputs, [ANDESITE_AUDIO_INPUT] = s->inputs, [ANDESITE_AUDIO_STREAM] = s->streams };
    GPtrArray *lists[3];
    g_autoptr(GString) shape = g_string_new(NULL);
    s->updating = TRUE;
    for (int k = 0; k < 3; k++) {
        lists[k] = andesite_audio_list(audio, k);
        g_string_append_printf(shape, "|%d", k);
        for (guint i = 0; i < lists[k]->len; i++) {
            AndesiteAudioNode *n = lists[k]->pdata[i];
            /* Length-prefix names so a comma or colon in one cannot make two different lists look equal. */
            g_string_append_printf(shape, ",%u:%zu:%s", n->id, strlen(n->name), n->name);
        }
    }
    gboolean rebuild = g_strcmp0(shape->str, s->shape) != 0;
    if (rebuild)
        g_set_str(&s->shape, shape->str);
    for (int k = 0; k < 3; k++) {
        GtkWidget *radio = NULL;
        if (rebuild)
            group_clear(groups[k]);
        for (guint i = 0; rebuild && i < lists[k]->len; i++)
            add_node(s, groups[k], lists[k]->pdata[i], k, k == ANDESITE_AUDIO_STREAM ? NULL : &radio);
        GPtrArray *rows = g_object_get_data(G_OBJECT(groups[k]), "rows");
        for (guint i = 0; i < lists[k]->len; i++)
            show_node(rows->pdata[i], lists[k]->pdata[i], k);
        gtk_widget_set_visible(GTK_WIDGET(groups[k]), lists[k]->len > 0);
    }
    gtk_widget_set_visible(s->off, lists[ANDESITE_AUDIO_OUTPUT]->len == 0 && lists[ANDESITE_AUDIO_INPUT]->len == 0);
    for (int k = 0; k < 3; k++)
        g_ptr_array_unref(lists[k]);
    s->updating = FALSE;
}

GtkWidget *page_sound_new(void)
{
    AdwPreferencesPage *page = page_new();
    Sound *s = g_new0(Sound, 1);
    s->off = GTK_WIDGET(group_new(page, NULL, "No sound device was found."));
    s->outputs = group_new(page, "Output", NULL);
    s->inputs = group_new(page, "Input", NULL);
    s->streams = group_new(page, "Playing now", NULL);
    g_object_set_data_full(G_OBJECT(page), "sound", s, sound_free);
    g_signal_connect_data(andesite_audio_get(), "changed", G_CALLBACK(update), s, NULL, G_CONNECT_SWAPPED);
    update(s);
    row_switch(group_new(page, "System", NULL), "Sounds of the system", "Notifications and warnings", "sounds");
    return GTK_WIDGET(page);
}
