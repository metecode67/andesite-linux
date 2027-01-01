/* Quick settings: switches, sound, brightness, Wi-Fi and output lists. */
#include "shell.h"

static Panel *panel;
static GtkWidget *stack, *grid;
static GtkWidget *wifi_tile, *wired_tile, *saver_tile, *dark_tile, *night_tile, *dnd_tile;
static GtkWidget *volume_row, *volume_icon, *volume_scale, *bright_row, *bright_scale;
static GtkWidget *battery_icon, *battery_label;
static GtkWidget *wifi_list, *wifi_spinner, *output_list, *input_list, *input_title;
static GCancellable *cancel;
static gboolean updating;

gboolean quick_is_open(void) { return panel && panel_is_open(panel); }
void quick_toggle(GdkMonitor *monitor) { panel_toggle(panel, monitor); }

static void clear(GtkWidget *list)
{
    GtkWidget *c;
    while ((c = gtk_widget_get_first_child(list)))
        gtk_list_box_remove(GTK_LIST_BOX(list), c);
}

/* --- Tiles ---------------------------------------------------------------- */

typedef struct { GtkWidget *toggle, *icon, *title, *state; } Tile;

static Tile *tile_of(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "tile"); }

static void on_page(GtkButton *b, const char *page) { gtk_stack_set_visible_child_name(GTK_STACK(stack), page); }

static GtkWidget *tile_new(const char *icon, const char *title, const char *page, GCallback toggled)
{
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    Tile *t = g_new0(Tile, 1);
    gtk_widget_add_css_class(box, "quick-tile");
    t->toggle = gtk_toggle_button_new();
    t->icon = gtk_image_new_from_icon_name(icon);
    t->title = gtk_label_new(title);
    t->state = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(t->title), 0);
    gtk_label_set_xalign(GTK_LABEL(t->state), 0);
    gtk_label_set_ellipsize(GTK_LABEL(t->title), PANGO_ELLIPSIZE_END);
    gtk_label_set_ellipsize(GTK_LABEL(t->state), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(t->title), 14);
    gtk_label_set_max_width_chars(GTK_LABEL(t->state), 14);
    gtk_widget_add_css_class(t->title, "heading");
    gtk_widget_add_css_class(t->state, "caption");
    gtk_widget_add_css_class(t->state, "state");
    gtk_box_append(GTK_BOX(texts), t->title);
    gtk_box_append(GTK_BOX(texts), t->state);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(line), t->icon);
    gtk_box_append(GTK_BOX(line), texts);
    gtk_button_set_child(GTK_BUTTON(t->toggle), line);
    andesite_label(t->toggle, title);
    gtk_widget_set_hexpand(t->toggle, TRUE);
    gtk_box_append(GTK_BOX(box), t->toggle);
    if (page) {
        GtkWidget *more = gtk_button_new_from_icon_name("go-next-symbolic");
        gtk_widget_add_css_class(more, "more");
        gtk_widget_set_tooltip_text(more, "Show networks");
        g_signal_connect(more, "clicked", G_CALLBACK(on_page), (gpointer)page);
        gtk_box_append(GTK_BOX(box), more);
    }
    g_object_set_data_full(G_OBJECT(box), "tile", t, g_free);
    if (toggled)
        g_signal_connect(t->toggle, "toggled", toggled, box);
    return box;
}

static void tile_set(GtkWidget *w, gboolean on, const char *icon, const char *state)
{
    Tile *t = tile_of(w);
    gboolean before = updating;
    updating = TRUE;
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(t->toggle), on);
    updating = before;
    if (on) gtk_widget_add_css_class(w, "on");
    else gtk_widget_remove_css_class(w, "on");
    if (icon)
        gtk_image_set_from_icon_name(GTK_IMAGE(t->icon), icon);
    gtk_label_set_text(GTK_LABEL(t->state), state ? state : on ? "On" : "Off");
    andesite_describe(t->toggle, state ? state : ""); /* on and off are said anyway */
}

/* A method that fails leaves the switch as it was; say why. */
static void on_reply(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (reply)
        return;
    g_autofree char *text = andesite_error_text(error);
    if (text)
        notify_send("quick", "dialog-error-symbolic", data, text, NULL, FALSE, NULL, NULL, NULL);
}

static void on_wifi(GtkToggleButton *b, gpointer data)
{
    if (!updating)
        andesite_call("Network", "SetWifiEnabled", g_variant_new("(b)", gtk_toggle_button_get_active(b)), NULL, NULL, on_reply, "Wi-Fi did not change");
}

static void on_wired(GtkToggleButton *b, gpointer data)
{
    if (updating)
        return;
    panels_close_all();
    andesite_open_settings("network");
}

static void on_dark(GtkToggleButton *b, gpointer data)
{
    if (!updating)
        g_settings_set_string(andesite_settings(), "color-scheme", gtk_toggle_button_get_active(b) ? "dark" : "light");
}

static void on_night(GtkToggleButton *b, gpointer data)
{
    if (!updating)
        g_settings_set_boolean(andesite_settings(), "night-light", gtk_toggle_button_get_active(b));
}

static void on_dnd(GtkToggleButton *b, gpointer data)
{
    if (!updating)
        g_settings_set_boolean(andesite_settings(), "do-not-disturb", gtk_toggle_button_get_active(b));
}

static void update_power(gpointer data);

static char *power_profile;

/* A two-way switch is meaningful only for a known current mode and when
 * both of its choices are available. Mixed/default modes stay in Settings. */
static gboolean saver_available(const char *profile)
{
    if (!*profile)
        return FALSE;
    GDBusProxy *proxy = andesite_system("Power");
    g_autoptr(GVariant) modes = proxy ? g_dbus_proxy_get_cached_property(proxy, "Profiles") : NULL;
    g_auto(GStrv) available = modes && g_variant_is_of_type(modes, G_VARIANT_TYPE_STRING_ARRAY)
        ? g_variant_dup_strv(modes, NULL) : NULL;
    return available && g_strv_contains((const char *const *)available, profile) &&
        g_strv_contains((const char *const *)available, "power-saver") &&
        g_strv_contains((const char *const *)available, "balanced");
}

static void on_saver_reply(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (reply)
        return;
    /* Restore the reported state even when the failed call changed no
     * properties and consequently sent no notification to the watcher. */
    update_power(NULL);
    g_autofree char *text = andesite_error_text(error);
    if (text)
        notify_send("quick", "dialog-error-symbolic", data, text, NULL, FALSE, NULL, NULL, NULL);
}

static void on_saver(GtkToggleButton *b, gpointer data)
{
    if (updating)
        return;
    const char *profile = power_profile ? power_profile : "";
    const char *target = gtk_toggle_button_get_active(b) ? "power-saver" : "balanced";
    if (!saver_available(profile)) {
        update_power(NULL);
        return;
    }
    /* A second click can reverse a pending request even while the cached
     * mode still equals this new target. */
    andesite_call("Power", "SetProfile", g_variant_new("(s)", target),
                  NULL, NULL, on_saver_reply, "The power mode did not change");
}

static void arrange(void)
{
    GtkWidget *all[] = { wifi_tile, wired_tile, dark_tile, night_tile, dnd_tile, saver_tile };
    int n = 0;
    for (gsize i = 0; i < G_N_ELEMENTS(all); i++) {
        g_object_ref(all[i]);
        if (gtk_widget_get_parent(all[i]))
            gtk_grid_remove(GTK_GRID(grid), all[i]);
        if (gtk_widget_get_visible(all[i])) {
            gtk_grid_attach(GTK_GRID(grid), all[i], n % 2, n / 2, 1, 1);
            n++;
        }
        g_object_unref(all[i]);
    }
}

static void update_settings(void)
{
    GSettings *s = andesite_settings();
    tile_set(dark_tile, adw_style_manager_get_dark(adw_style_manager_get_default()), NULL, NULL);
    tile_set(night_tile, g_settings_get_boolean(s, "night-light"), NULL,
             !g_settings_get_boolean(s, "night-light") && g_settings_get_boolean(s, "night-light-schedule") ? "In the evening" : NULL);
    tile_set(dnd_tile, g_settings_get_boolean(s, "do-not-disturb"), NULL, NULL);
}

static void update_network(gpointer data)
{
    gboolean has_wifi = andesite_get_bool("Network", "HasWifi", FALSE), on = andesite_get_bool("Network", "WifiEnabled", FALSE);
    g_autofree char *type = andesite_get_string("Network", "PrimaryType", "");
    g_autofree char *state = andesite_get_string("Network", "State", "offline");
    g_autofree char *ssid = andesite_get_string("Network", "Ssid", "");
    gboolean wired = g_str_equal(type, "ethernet");
    gtk_widget_set_visible(wifi_tile, has_wifi);
    gtk_widget_set_visible(wired_tile, wired || !has_wifi);
    tile_set(wifi_tile, on, on && *ssid ? andesite_wifi_icon((guint)andesite_get_int("Network", "Strength", 0), TRUE)
             : on ? "network-wireless-symbolic" : "network-wireless-disabled-symbolic", !on ? "Off" : *ssid ? ssid : "Not connected");
    tile_set(wired_tile, wired, wired ? "network-wired-symbolic" : "network-offline-symbolic",
             !wired ? "Not connected" : g_str_equal(state, "limited") ? "No internet" : "Connected");
    arrange();
}

static void update_power(gpointer data)
{
    gboolean battery = andesite_get_bool("Power", "BatteryPresent", FALSE);
    g_autofree char *profile = andesite_get_string("Power", "Profile", "");
    g_set_str(&power_profile, profile);
    gtk_widget_set_visible(saver_tile, saver_available(profile));
    tile_set(saver_tile, g_str_equal(profile, "power-saver"), NULL, NULL);
    gtk_widget_set_visible(battery_icon, battery);
    gtk_widget_set_visible(battery_label, battery);
    if (battery) {
        double percent = andesite_get_double("Power", "BatteryPercent", 0);
        g_autofree char *state = andesite_get_string("Power", "BatteryState", "unknown");
        gint64 left = andesite_get_int("Power", "SecondsLeft", 0);
        g_autofree char *time = left > 0 ? andesite_format_duration(left) : NULL;
        g_autofree char *text = !time ? g_strdup_printf("%.0f%%", percent)
            : g_strdup_printf(g_str_equal(state, "charging") ? "%.0f%% · full in %s" : "%.0f%% · %s left", percent, time);
        gtk_image_set_from_icon_name(GTK_IMAGE(battery_icon), andesite_battery_icon(percent, state));
        gtk_label_set_text(GTK_LABEL(battery_label), text);
    }
    arrange();
}

/* --- Sliders -------------------------------------------------------------- */

static void on_volume(GtkRange *r, gpointer data)
{
    AndesiteAudioNode out;
    if (!updating && andesite_audio_get_default(andesite_audio_get(), ANDESITE_AUDIO_OUTPUT, &out)) {
        double v = gtk_range_get_value(r);
        andesite_audio_set_volume(andesite_audio_get(), out.id, v);
        if (out.muted && v > 0)
            andesite_audio_set_muted(andesite_audio_get(), out.id, FALSE);
    }
}

static void on_mute(GtkButton *b, gpointer data)
{
    AndesiteAudioNode out;
    if (andesite_audio_get_default(andesite_audio_get(), ANDESITE_AUDIO_OUTPUT, &out))
        andesite_audio_set_muted(andesite_audio_get(), out.id, !out.muted);
}

static void on_brightness(GtkRange *r, gpointer data)
{
    if (!updating)
        andesite_call("Backlight", "SetBrightness", g_variant_new("(d)", gtk_range_get_value(r)), NULL, NULL, NULL, NULL);
}

static void on_device(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    andesite_audio_set_default(andesite_audio_get(), GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "id")));
}

static GtkWidget *list_row(const char *icon, const char *text, const char *sub, gboolean checked)
{
    GtkWidget *row = gtk_list_box_row_new(), *line = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *texts = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
    gtk_box_append(GTK_BOX(line), gtk_image_new_from_icon_name(icon));
    gtk_box_append(GTK_BOX(texts), label);
    if (sub) {
        GtkWidget *s = gtk_label_new(sub);
        gtk_label_set_xalign(GTK_LABEL(s), 0);
        gtk_widget_add_css_class(s, "caption");
        gtk_widget_add_css_class(s, "dim-label");
        gtk_box_append(GTK_BOX(texts), s);
    }
    gtk_widget_set_hexpand(texts, TRUE);
    gtk_widget_set_valign(texts, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(line), texts);
    if (checked)
        gtk_box_append(GTK_BOX(line), gtk_image_new_from_icon_name("object-select-symbolic"));
    gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), line);
    g_autofree char *spoken = g_strconcat(text, sub ? ", " : "", sub ? sub : "", checked ? ", in use" : "", NULL);
    andesite_label(row, spoken);
    return row;
}

static void fill_devices(GtkWidget *list, AndesiteAudioKind kind)
{
    clear(list);
    g_autoptr(GPtrArray) nodes = andesite_audio_list(andesite_audio_get(), kind);
    for (guint i = 0; i < nodes->len; i++) {
        AndesiteAudioNode *n = nodes->pdata[i];
        GtkWidget *row = list_row(n->icon, n->name, NULL, n->is_default);
        g_object_set_data(G_OBJECT(row), "id", GUINT_TO_POINTER(n->id));
        gtk_list_box_append(GTK_LIST_BOX(list), row);
    }
    gtk_widget_set_visible(list, nodes->len > 0);
    if (kind == ANDESITE_AUDIO_INPUT)
        gtk_widget_set_visible(input_title, nodes->len > 0);
}

static void update_audio(void)
{
    AndesiteAudioNode out;
    gboolean ok = andesite_audio_get_default(andesite_audio_get(), ANDESITE_AUDIO_OUTPUT, &out);
    gtk_widget_set_visible(volume_row, ok);
    if (ok) {
        updating = TRUE;
        gtk_range_set_value(GTK_RANGE(volume_scale), out.volume);
        updating = FALSE;
        gtk_button_set_icon_name(GTK_BUTTON(volume_icon), andesite_volume_icon(out.volume, out.muted));
        gtk_widget_set_tooltip_text(volume_icon, out.muted ? "Unmute" : "Mute");
    }
    fill_devices(output_list, ANDESITE_AUDIO_OUTPUT);
    fill_devices(input_list, ANDESITE_AUDIO_INPUT);
}

static void update_backlight(gpointer data)
{
    gtk_widget_set_visible(bright_row, andesite_get_bool("Backlight", "Available", FALSE));
    /* While the user drags, the slider knows better than the last report. */
    if (gtk_widget_get_state_flags(bright_scale) & GTK_STATE_FLAG_ACTIVE)
        return;
    updating = TRUE;
    gtk_range_set_value(GTK_RANGE(bright_scale), andesite_get_double("Backlight", "Brightness", 1));
    updating = FALSE;
}

/* --- Wi-Fi ---------------------------------------------------------------- */

static void load_networks(void);

/* A page owns its list requests and its passwords. The panel keeps its widgets
 * across closes, so neither returning to the main page nor closing the panel
 * destroys a password entry by itself. */
static gboolean wifi_page_open(void)
{
    return quick_is_open() && g_strcmp0(gtk_stack_get_visible_child_name(GTK_STACK(stack)), "wifi") == 0;
}

static void leave_wifi(void)
{
    if (!cancel)
        return;
    g_cancellable_cancel(cancel);
    g_clear_object(&cancel);
    gtk_spinner_stop(GTK_SPINNER(wifi_spinner));
    for (GtkWidget *r = gtk_widget_get_first_child(wifi_list); r; r = gtk_widget_get_next_sibling(r)) {
        GtkWidget *entry = g_object_get_data(G_OBJECT(r), "entry");
        if (entry) {
            gtk_editable_set_text(GTK_EDITABLE(entry), "");
            gtk_widget_set_sensitive(entry, FALSE);
        }
    }
    clear(wifi_list);
}

typedef struct { char *ssid; GWeakRef entry; } Connect;

static void connect_free(Connect *c)
{
    g_free(c->ssid);
    g_weak_ref_clear(&c->entry);
    g_free(c);
}

static void on_connected(GObject *source, GAsyncResult *result, gpointer data)
{
    Connect *c = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autoptr(GtkWidget) entry = g_weak_ref_get(&c->entry);
    if (entry && wifi_page_open() && gtk_widget_is_ancestor(entry, wifi_list)) {
        if (reply) {
            gtk_editable_set_text(GTK_EDITABLE(entry), "");
            load_networks();
        } else {
            gtk_widget_set_sensitive(entry, TRUE);
            gtk_widget_grab_focus(entry);
        }
    }
    g_autofree char *text = reply ? NULL : andesite_error_text(error);
    if (text) {
        g_autofree char *title = g_strdup_printf("Cannot connect to %s", c->ssid);
        notify_send("wifi", "network-wireless-offline-symbolic", title, text, NULL, FALSE, NULL, NULL, NULL);
    }
    connect_free(c);
}

static void connect_to(const char *ssid, const char *passphrase, GtkWidget *entry)
{
    Connect *c = g_new0(Connect, 1);
    c->ssid = g_strdup(ssid);
    g_weak_ref_init(&c->entry, entry);
    andesite_call("Network", "ConnectWifi", g_variant_new("(ss)", ssid, passphrase), NULL, NULL, on_connected, c);
}

static void on_passphrase(GtkWidget *entry, GtkWidget *row)
{
    const char *text = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (strlen(text) < 8 || strlen(text) > 63) {
        gtk_widget_add_css_class(entry, "error");
        return;
    }
    gtk_widget_remove_css_class(entry, "error");
    connect_to(g_object_get_data(G_OBJECT(row), "ssid"), text, entry);
    gtk_widget_set_sensitive(entry, FALSE);
}

static void on_network(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
    const char *ssid = g_object_get_data(G_OBJECT(row), "ssid"), *security = g_object_get_data(G_OBJECT(row), "security");
    if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "connected"))) {
        andesite_call("Network", "DisconnectWifi", NULL, NULL, NULL, on_reply, "Wi-Fi did not change");
    } else if (GPOINTER_TO_INT(g_object_get_data(G_OBJECT(row), "known")) || g_str_equal(security, "open")) {
        connect_to(ssid, "", NULL);
    } else if (g_str_equal(security, "8021x")) {
        panels_close_all();
        andesite_open_settings("network");
    } else if (!g_object_get_data(G_OBJECT(row), "entry")) {
        GtkWidget *line = gtk_list_box_row_get_child(row), *all = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *entry = gtk_password_entry_new();
        g_object_ref(line);
        gtk_list_box_row_set_child(row, NULL);
        gtk_box_append(GTK_BOX(all), line);
        g_object_unref(line);
        gtk_password_entry_set_show_peek_icon(GTK_PASSWORD_ENTRY(entry), TRUE);
        g_object_set(entry, "placeholder-text", "Password, then Enter", NULL);
        g_autofree char *whose = g_strdup_printf("Password for %s", ssid);
        andesite_label(entry, whose);
        g_signal_connect_object(entry, "activate", G_CALLBACK(on_passphrase), row, 0);
        gtk_box_append(GTK_BOX(all), entry);
        gtk_list_box_row_set_child(row, all);
        g_object_set_data(G_OBJECT(row), "entry", entry);
        gtk_widget_grab_focus(entry);
    }
}

static void on_networks(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GCancellable) page = data;
    g_autoptr(GVariant) reply = andesite_call_finish(result, NULL);
    /* A late reply belongs to the old page, not the next visit's spinner or rows. */
    if (page != cancel || !wifi_page_open())
        return;
    gtk_spinner_stop(GTK_SPINNER(wifi_spinner));
    if (!reply)
        return;
    /* Somebody is typing a password, or it is being tried and may have to be corrected: leave the list alone. */
    for (GtkWidget *r = gtk_widget_get_first_child(wifi_list); r; r = gtk_widget_get_next_sibling(r)) {
        GtkWidget *entry = g_object_get_data(G_OBJECT(r), "entry");
        if (entry && *gtk_editable_get_text(GTK_EDITABLE(entry)))
            return;
    }
    clear(wifi_list);
    g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) d = g_variant_get_child_value(list, i);
        const char *ssid = andesite_dict_string(d, "ssid"), *security = andesite_dict_string(d, "security");
        gboolean connected = andesite_dict_bool(d, "connected"), known = andesite_dict_bool(d, "known");
        if (!*ssid)
            continue;
        GtkWidget *row = list_row(andesite_wifi_icon((guint)andesite_dict_uint(d, "strength"), !g_str_equal(security, "open")), ssid,
                                  connected ? "Connected" : known ? "Saved" : g_str_equal(security, "open") ? "Open" : NULL, connected);
        g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup(ssid), g_free);
        g_object_set_data_full(G_OBJECT(row), "security", g_strdup(security), g_free);
        g_object_set_data(G_OBJECT(row), "connected", GINT_TO_POINTER(connected));
        g_object_set_data(G_OBJECT(row), "known", GINT_TO_POINTER(known));
        gtk_list_box_append(GTK_LIST_BOX(wifi_list), row);
    }
}

static void load_networks(void)
{
    if (cancel && wifi_page_open())
        andesite_call("Network", "ListWifi", NULL, NULL, cancel, on_networks, g_object_ref(cancel));
}

static void on_wifi_changed(GVariant *params, gpointer data) { load_networks(); }

static void on_visible_page(GObject *o, GParamSpec *spec, gpointer data)
{
    if (!wifi_page_open()) {
        leave_wifi();
        return;
    }
    if (!cancel)
        cancel = g_cancellable_new();
    gtk_spinner_start(GTK_SPINNER(wifi_spinner));
    andesite_call("Network", "ScanWifi", NULL, NULL, NULL, NULL, NULL);
    load_networks();
}

/* --- Building ------------------------------------------------------------- */

static void on_back(GtkButton *b, gpointer data) { gtk_stack_set_visible_child_name(GTK_STACK(stack), "main"); }
static void on_lock(GtkButton *b, gpointer data) { panels_close_all(); lock_screen(); }
static void on_power(GtkButton *b, gpointer data) { power_menu(); }
static void on_settings(GtkButton *b, const char *page) { panels_close_all(); andesite_open_settings(page); }

static GtkWidget *flat(const char *icon, const char *tip, GCallback fn, const char *data)
{
    GtkWidget *b = gtk_button_new_from_icon_name(icon);
    gtk_widget_add_css_class(b, "flat");
    gtk_widget_add_css_class(b, "circular");
    gtk_widget_set_tooltip_text(b, tip);
    g_signal_connect(b, "clicked", fn, (gpointer)data);
    return b;
}

static GtkWidget *slider(GtkWidget *leading, GtkWidget *scale, GtkWidget *trailing)
{
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_box_append(GTK_BOX(row), leading);
    gtk_widget_set_hexpand(scale, TRUE);
    gtk_box_append(GTK_BOX(row), scale);
    if (trailing)
        gtk_box_append(GTK_BOX(row), trailing);
    return row;
}

static GtkWidget *subpage(const char *title, GtkWidget *extra, const char *settings_page)
{
    GtkWidget *page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10), *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8), *label = gtk_label_new(title);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_set_hexpand(label, TRUE);
    gtk_widget_add_css_class(label, "heading");
    gtk_box_append(GTK_BOX(head), flat("go-previous-symbolic", "Back", G_CALLBACK(on_back), NULL));
    gtk_box_append(GTK_BOX(head), label);
    if (extra)
        gtk_box_append(GTK_BOX(head), extra);
    gtk_box_append(GTK_BOX(head), flat("emblem-system-symbolic", "More settings", G_CALLBACK(on_settings), settings_page));
    gtk_box_append(GTK_BOX(page), head);
    return page;
}

static GtkWidget *listbox(GCallback activated)
{
    GtkWidget *l = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(l), GTK_SELECTION_NONE);
    gtk_widget_add_css_class(l, "choices");
    g_signal_connect(l, "row-activated", activated, NULL);
    return l;
}

static GtkWidget *scrolled(GtkWidget *child)
{
    GtkWidget *s = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(s), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), child);
    gtk_widget_set_size_request(s, -1, 300);
    gtk_widget_set_vexpand(s, TRUE);
    return s;
}

static void on_opened(gpointer p)
{
    /* Reopening during the close animation may skip on_closed. */
    leave_wifi();
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "main");
    GtkWidget *first = gtk_grid_get_child_at(GTK_GRID(grid), 0, 0);
    if (first)
        gtk_widget_grab_focus(tile_of(first)->toggle);
}

static void on_closed(gpointer p) { leave_wifi(); }

static void on_panels_changed(gpointer data)
{
    if (!quick_is_open())
        leave_wifi();
}

void quick_init(void)
{
    GtkWidget *root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *main_page = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_size_request(root, 368, -1);
    gtk_widget_add_css_class(root, "quick");
    stack = gtk_stack_new();
    gtk_stack_set_vhomogeneous(GTK_STACK(stack), FALSE);
    gtk_stack_set_interpolate_size(GTK_STACK(stack), FALSE);
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_SLIDE_LEFT_RIGHT);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 140);
    gtk_widget_add_css_class(stack, "quick-body");
    g_signal_connect(stack, "notify::visible-child", G_CALLBACK(on_visible_page), NULL);

    grid = gtk_grid_new();
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 10);
    gtk_grid_set_row_spacing(GTK_GRID(grid), 10);
    wifi_tile = g_object_ref_sink(tile_new("network-wireless-symbolic", "Wi-Fi", "wifi", G_CALLBACK(on_wifi)));
    wired_tile = g_object_ref_sink(tile_new("network-wired-symbolic", "Ethernet", NULL, G_CALLBACK(on_wired)));
    dark_tile = g_object_ref_sink(tile_new("weather-clear-night-symbolic", "Dark mode", NULL, G_CALLBACK(on_dark)));
    night_tile = g_object_ref_sink(tile_new("night-light-symbolic", "Night light", NULL, G_CALLBACK(on_night)));
    dnd_tile = g_object_ref_sink(tile_new("notifications-disabled-symbolic", "Do not disturb", NULL, G_CALLBACK(on_dnd)));
    saver_tile = g_object_ref_sink(tile_new("power-profile-power-saver-symbolic", "Power saver", NULL, G_CALLBACK(on_saver)));
    gtk_box_append(GTK_BOX(main_page), grid);

    volume_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 1, 0.05);
    gtk_accessible_update_property(GTK_ACCESSIBLE(volume_scale), GTK_ACCESSIBLE_PROPERTY_LABEL, "Volume", -1);
    g_signal_connect(volume_scale, "value-changed", G_CALLBACK(on_volume), NULL);
    volume_icon = flat("audio-volume-high-symbolic", "Mute", G_CALLBACK(on_mute), NULL);
    volume_row = slider(volume_icon, volume_scale, flat("go-next-symbolic", "Choose output", G_CALLBACK(on_page), "sound"));
    bright_scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.05, 1, 0.05);
    gtk_accessible_update_property(GTK_ACCESSIBLE(bright_scale), GTK_ACCESSIBLE_PROPERTY_LABEL, "Brightness", -1);
    g_signal_connect(bright_scale, "value-changed", G_CALLBACK(on_brightness), NULL);
    bright_row = slider(flat("display-brightness-symbolic", "Display settings", G_CALLBACK(on_settings), "display"), bright_scale, NULL);
    gtk_box_append(GTK_BOX(main_page), volume_row);
    gtk_box_append(GTK_BOX(main_page), bright_row);
    gtk_stack_add_named(GTK_STACK(stack), main_page, "main");

    wifi_spinner = gtk_spinner_new();
    GtkWidget *wifi_page = subpage("Wi-Fi", wifi_spinner, "network");
    wifi_list = listbox(G_CALLBACK(on_network));
    gtk_box_append(GTK_BOX(wifi_page), scrolled(wifi_list));
    gtk_stack_add_named(GTK_STACK(stack), wifi_page, "wifi");

    GtkWidget *sound_page = subpage("Sound", NULL, "sound"), *lists = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    GtkWidget *out_title = gtk_label_new("Output");
    input_title = gtk_label_new("Input");
    GtkWidget *titles[] = { out_title, input_title };
    for (int i = 0; i < 2; i++) {
        gtk_label_set_xalign(GTK_LABEL(titles[i]), 0);
        gtk_widget_add_css_class(titles[i], "section");
    }
    output_list = listbox(G_CALLBACK(on_device));
    input_list = listbox(G_CALLBACK(on_device));
    gtk_box_append(GTK_BOX(lists), out_title);
    gtk_box_append(GTK_BOX(lists), output_list);
    gtk_box_append(GTK_BOX(lists), input_title);
    gtk_box_append(GTK_BOX(lists), input_list);
    gtk_box_append(GTK_BOX(sound_page), scrolled(lists));
    gtk_stack_add_named(GTK_STACK(stack), sound_page, "sound");
    gtk_box_append(GTK_BOX(root), stack);

    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *space = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(footer, "footer");
    battery_icon = gtk_image_new();
    battery_label = gtk_label_new(NULL);
    gtk_widget_add_css_class(battery_label, "numeric");
    gtk_widget_set_hexpand(space, TRUE);
    gtk_box_append(GTK_BOX(footer), battery_icon);
    gtk_box_append(GTK_BOX(footer), battery_label);
    gtk_box_append(GTK_BOX(footer), space);
    gtk_box_append(GTK_BOX(footer), flat("emblem-system-symbolic", "Settings", G_CALLBACK(on_settings), NULL));
    gtk_box_append(GTK_BOX(footer), flat("system-lock-screen-symbolic", "Lock", G_CALLBACK(on_lock), NULL));
    gtk_box_append(GTK_BOX(footer), flat("system-shutdown-symbolic", "Power", G_CALLBACK(on_power), NULL));
    gtk_box_append(GTK_BOX(root), footer);

    panel = panel_new("quick", "Quick settings", root, GTK_ALIGN_END, GTK_ALIGN_END, on_opened, on_closed);
    panels_watch(root, on_panels_changed, NULL);
    g_signal_connect(andesite_settings(), "changed", G_CALLBACK(update_settings), NULL);
    g_signal_connect(adw_style_manager_get_default(), "notify::dark", G_CALLBACK(update_settings), NULL);
    g_signal_connect(andesite_audio_get(), "changed", G_CALLBACK(update_audio), NULL);
    andesite_watch("Network", root, update_network, NULL);
    andesite_watch("Power", root, update_power, NULL);
    andesite_watch("Backlight", root, update_backlight, NULL);
    andesite_on_signal("Network", "WifiChanged", root, on_wifi_changed, NULL);
    update_settings();
    update_audio();
}
