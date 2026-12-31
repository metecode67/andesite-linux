/* Network, sound and battery, the clock and the count of notifications: on the taskbar and in the menu bar. */
#include "shell.h"

typedef struct {
    GdkMonitor *monitor;
    GtkWidget *status, *clock_button, *time, *date, *badge;
    GtkWidget *network, *volume, *battery, *battery_text, *dnd;
    gboolean compact;
} Status;

static GPtrArray *all;

static void set_class(GtkWidget *w, const char *class, gboolean on)
{
    if (on) gtk_widget_add_css_class(w, class);
    else gtk_widget_remove_css_class(w, class);
}

static const char *network_icon(void)
{
    g_autofree char *state = andesite_get_string("Network", "State", "offline");
    g_autofree char *type = andesite_get_string("Network", "PrimaryType", "");
    if (g_str_equal(state, "connecting"))
        return "network-wireless-acquiring-symbolic";
    if (g_str_equal(type, "ethernet"))
        return g_str_equal(state, "limited") ? "network-wired-no-route-symbolic" : "network-wired-symbolic";
    if (g_str_equal(type, "wifi"))
        return andesite_wifi_icon((guint)andesite_get_int("Network", "Strength", 0), TRUE);
    return "network-offline-symbolic";
}

static void update_status(gpointer data)
{
    Status *s = data;
    gtk_image_set_from_icon_name(GTK_IMAGE(s->network), network_icon());

    AndesiteAudioNode out;
    gboolean sound = andesite_audio_get_default(andesite_audio_get(), ANDESITE_AUDIO_OUTPUT, &out);
    gtk_widget_set_visible(s->volume, sound);
    if (sound)
        gtk_image_set_from_icon_name(GTK_IMAGE(s->volume), andesite_volume_icon(out.volume, out.muted));

    gboolean battery = andesite_get_bool("Power", "BatteryPresent", FALSE);
    gtk_widget_set_visible(gtk_widget_get_parent(s->battery), battery);
    gtk_widget_set_visible(s->battery_text, battery && g_settings_get_boolean(andesite_settings(), "show-battery-percent"));
    if (battery) {
        double percent = andesite_get_double("Power", "BatteryPercent", 0);
        g_autofree char *state = andesite_get_string("Power", "BatteryState", "unknown");
        g_autofree char *text = g_strdup_printf("%.0f%%", percent);
        gtk_image_set_from_icon_name(GTK_IMAGE(s->battery), andesite_battery_icon(percent, state));
        gtk_label_set_text(GTK_LABEL(s->battery_text), text);
        gboolean low = percent <= 10 && g_str_equal(state, "discharging");
        set_class(s->battery, "error", low);
        set_class(s->battery_text, "error", low);
    }
}

static void update_badge(gpointer data)
{
    Status *s = data;
    guint n = notify_unread();
    g_autofree char *text = n > 99 ? g_strdup("99+") : g_strdup_printf("%u", n);
    gtk_label_set_text(GTK_LABEL(s->badge), text);
    gtk_widget_set_visible(s->badge, n > 0);
    gtk_widget_set_visible(s->dnd, g_settings_get_boolean(andesite_settings(), "do-not-disturb"));
}

/* --- Clock ---------------------------------------------------------------- */

static void update_clock(Status *s)
{
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    gboolean h24 = g_settings_get_boolean(andesite_settings(), "clock-24h");
    gboolean seconds = g_settings_get_boolean(andesite_settings(), "clock-seconds");
    g_autofree char *time = g_date_time_format(now, h24 ? (seconds ? "%H:%M:%S" : "%H:%M") : (seconds ? "%-I:%M:%S %p" : "%-I:%M %p"));
    g_autofree char *date = g_date_time_format(now, "%a %-d %b");
    g_autofree char *full = g_date_time_format(now, "%A, %-d %B %Y");
    gtk_label_set_text(GTK_LABEL(s->time), time);
    gtk_label_set_text(GTK_LABEL(s->date), date);
    gtk_widget_set_tooltip_text(s->clock_button, full);
}

/* Sleep until the next minute (or second) starts. */
static gboolean on_clock(gpointer data)
{
    for (guint i = 0; i < all->len; i++)
        update_clock(all->pdata[i]);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    guint ms = 1000 - g_date_time_get_microsecond(now) / 1000 + 5;
    if (!g_settings_get_boolean(andesite_settings(), "clock-seconds"))
        ms += (59 - g_date_time_get_second(now)) * 1000;
    static guint id;
    if (data) /* called for a changed setting or after sleep: replace the pending timer */
        g_clear_handle_id(&id, g_source_remove);
    id = g_timeout_add(MIN(ms, 60000), on_clock, NULL);
    return G_SOURCE_REMOVE;
}

/* Timers stand still while the computer sleeps; the time does not. */
static void on_resumed(GVariant *params, gpointer data) { on_clock(all); }

static void on_clock_setting(GSettings *settings, const char *key, gpointer data)
{
    if (g_str_has_prefix(key, "clock-"))
        on_clock(settings);
}

/* --- Building ------------------------------------------------------------- */

static void on_status(GtkButton *b, Status *s) { quick_toggle(s->monitor); }
static void on_clock_button(GtkButton *b, Status *s) { center_toggle(s->monitor); }

static gboolean on_volume_scroll(GtkEventControllerScroll *c, double dx, double dy, gpointer data)
{
    AndesiteAudioNode out;
    if (!andesite_audio_get_default(andesite_audio_get(), ANDESITE_AUDIO_OUTPUT, &out))
        return FALSE;
    andesite_audio_set_volume(andesite_audio_get(), out.id, CLAMP(out.volume - dy * 0.05, 0, 1));
    return TRUE;
}

static void update_open(gpointer data)
{
    Status *s = data;
    set_class(s->status, "open", quick_is_open());
    set_class(s->clock_button, "open", center_is_open());
}

static void on_setting(GSettings *settings, const char *key, Status *s)
{
    if (g_str_equal(key, "show-battery-percent")) update_status(s);
    else if (g_str_equal(key, "do-not-disturb")) update_badge(s);
}

static void on_destroy(GtkWidget *box, Status *s)
{
    g_signal_handlers_disconnect_by_data(andesite_settings(), s);
    g_signal_handlers_disconnect_by_data(andesite_audio_get(), s);
}

static void on_gone(gpointer s, GObject *box) { g_ptr_array_remove(all, s); }

static GtkWidget *status_icon(GtkWidget *box)
{
    GtkWidget *i = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(i), 16);
    gtk_box_append(GTK_BOX(box), i);
    return i;
}

GtkWidget *status_new(GdkMonitor *monitor, gboolean compact)
{
    if (!all) {
        all = g_ptr_array_new_with_free_func(g_free);
        g_signal_connect(andesite_settings(), "changed", G_CALLBACK(on_clock_setting), NULL);
        andesite_on_signal("Power", "Resumed", shell_app(), on_resumed, NULL);
        on_clock(NULL);
    }
    Status *s = g_new0(Status, 1);
    s->monitor = monitor;
    s->compact = compact;
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2), *icons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, compact ? 13 : 10);
    s->network = status_icon(icons);
    s->volume = status_icon(icons);
    GtkWidget *power = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    s->battery = status_icon(power);
    s->battery_text = gtk_label_new(NULL);
    gtk_widget_add_css_class(s->battery_text, "numeric");
    gtk_box_append(GTK_BOX(power), s->battery_text);
    gtk_box_append(GTK_BOX(icons), power);
    s->status = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(s->status), icons);
    gtk_widget_add_css_class(s->status, "flat");
    gtk_widget_add_css_class(s->status, "status");
    gtk_accessible_update_property(GTK_ACCESSIBLE(s->status), GTK_ACCESSIBLE_PROPERTY_LABEL, "Quick settings", -1);
    g_signal_connect(s->status, "clicked", G_CALLBACK(on_status), s);
    GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll, "scroll", G_CALLBACK(on_volume_scroll), NULL);
    gtk_widget_add_controller(s->status, scroll);

    GtkWidget *clock = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    GtkWidget *texts = gtk_box_new(compact ? GTK_ORIENTATION_HORIZONTAL : GTK_ORIENTATION_VERTICAL, compact ? 8 : 0);
    s->time = gtk_label_new(NULL);
    s->date = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(s->time), 1);
    gtk_label_set_xalign(GTK_LABEL(s->date), 1);
    gtk_widget_add_css_class(s->time, "time");
    gtk_widget_add_css_class(s->date, "date");
    gtk_box_append(GTK_BOX(texts), compact ? s->date : s->time);
    gtk_box_append(GTK_BOX(texts), compact ? s->time : s->date);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    s->dnd = gtk_image_new_from_icon_name("notifications-disabled-symbolic");
    s->badge = gtk_label_new(NULL);
    gtk_widget_add_css_class(s->badge, "badge");
    gtk_widget_set_valign(s->badge, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(clock), texts);
    gtk_box_append(GTK_BOX(clock), s->dnd);
    gtk_box_append(GTK_BOX(clock), s->badge);
    s->clock_button = gtk_button_new();
    gtk_button_set_child(GTK_BUTTON(s->clock_button), clock);
    gtk_widget_add_css_class(s->clock_button, "flat");
    gtk_widget_add_css_class(s->clock_button, "status");
    g_signal_connect(s->clock_button, "clicked", G_CALLBACK(on_clock_button), s);
    gtk_box_append(GTK_BOX(box), s->status);
    gtk_box_append(GTK_BOX(box), s->clock_button);

    g_ptr_array_add(all, s);
    g_signal_connect(box, "destroy", G_CALLBACK(on_destroy), s);
    g_signal_connect(andesite_settings(), "changed", G_CALLBACK(on_setting), s);
    andesite_watch("Network", box, update_status, s);
    andesite_watch("Power", box, update_status, s);
    g_signal_connect_swapped(andesite_audio_get(), "changed", G_CALLBACK(update_status), s);
    notify_watch(box, update_badge, s);
    panels_watch(box, update_open, s);
    update_clock(s);
    g_object_weak_ref(G_OBJECT(box), on_gone, s); /* after the watchers', which use it */
    return box;
}
