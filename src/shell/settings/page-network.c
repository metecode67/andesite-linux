#include "settings.h"

/* A widget that stays while a dialog or call is in flight, even if its list row is replaced. */
static GtkWidget *owner_of(GtkWidget *widget)
{
    GtkWidget *page = gtk_widget_get_ancestor(widget, ADW_TYPE_PREFERENCES_PAGE);
    return g_object_ref(page ? page : widget);
}

static void show_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) widget = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    if (text)
        andesite_toast(widget, "%s", text);
}

static void fill_wifi(GtkWidget *group, GVariant *list);
static void fill_devices(GtkWidget *group, GVariant *list);

typedef struct {
    GtkWidget *page, *wifi, *devices;
    gboolean mapped, wifi_dirty, devices_dirty;
    gboolean wifi_loading, devices_loading;
    guint wifi_serial, devices_serial;
    GCancellable *wifi_cancel, *devices_cancel;
} NetworkPage;

typedef struct {
    GWeakRef page;
    gboolean wifi;
    guint serial;
} NetworkLoad;

static void network_state_free(gpointer data)
{
    NetworkPage *s = data;
    if (s->wifi_cancel)
        g_cancellable_cancel(s->wifi_cancel);
    if (s->devices_cancel)
        g_cancellable_cancel(s->devices_cancel);
    g_clear_object(&s->wifi_cancel);
    g_clear_object(&s->devices_cancel);
    g_free(s);
}

static void on_network_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    NetworkLoad *load = data;
    GtkWidget *page = g_weak_ref_get(&load->page);
    gboolean wifi = load->wifi;
    guint serial = load->serial;
    g_weak_ref_clear(&load->page);
    g_free(load);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!page)
        return;
    NetworkPage *s = g_object_get_data(G_OBJECT(page), "network-state");
    if (!s || serial != (wifi ? s->wifi_serial : s->devices_serial)) {
        g_object_unref(page);
        return;
    }
    if (wifi)
        s->wifi_loading = FALSE;
    else
        s->devices_loading = FALSE;
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        if (wifi)
            s->wifi_dirty = TRUE;
        else
            s->devices_dirty = TRUE;
        g_object_unref(page);
        return;
    }
    if (!s->mapped) {
        if (wifi)
            s->wifi_dirty = TRUE;
        else
            s->devices_dirty = TRUE;
        g_object_unref(page);
        return;
    }
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        if (wifi)
            fill_wifi(s->wifi, list);
        else
            fill_devices(s->devices, list);
    } else {
        g_autoptr(GVariant) none = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE_VARDICT, NULL, 0));
        g_autofree char *text = andesite_error_text(error);
        if (text)
            g_message("%s", text);
        if (wifi)
            fill_wifi(s->wifi, none);
        else
            fill_devices(s->devices, none);
    }
    if (wifi)
        g_clear_object(&s->wifi_cancel);
    else
        g_clear_object(&s->devices_cancel);
    g_object_unref(page);
}

static void request_network_list(NetworkPage *s, gboolean wifi)
{
    GCancellable **cancel = wifi ? &s->wifi_cancel : &s->devices_cancel;
    guint *serial = wifi ? &s->wifi_serial : &s->devices_serial;
    gboolean *dirty = wifi ? &s->wifi_dirty : &s->devices_dirty;
    gboolean *loading = wifi ? &s->wifi_loading : &s->devices_loading;
    if (*cancel) {
        g_cancellable_cancel(*cancel);
        g_clear_object(cancel);
    }
    *serial += 1;
    *cancel = g_cancellable_new();
    *dirty = FALSE;
    *loading = TRUE;
    NetworkLoad *load = g_new0(NetworkLoad, 1);
    g_weak_ref_init(&load->page, s->page);
    load->wifi = wifi;
    load->serial = *serial;
    andesite_call("Network", wifi ? "ListWifi" : "ListDevices", NULL, NULL, *cancel, on_network_loaded, load);
}

static void cancel_network_load(GCancellable **cancel, guint *serial, gboolean *dirty, gboolean *loading)
{
    if (!*loading)
        return;
    *serial += 1;
    g_cancellable_cancel(*cancel);
    g_clear_object(cancel);
    *loading = FALSE;
    *dirty = TRUE;
}

static void on_network_map(GtkWidget *page, NetworkPage *s)
{
    (void)page;
    s->mapped = TRUE;
    if (s->wifi_dirty)
        request_network_list(s, TRUE);
    if (s->devices_dirty)
        request_network_list(s, FALSE);
}

static void on_network_unmap(GtkWidget *page, NetworkPage *s)
{
    (void)page;
    s->mapped = FALSE;
    cancel_network_load(&s->wifi_cancel, &s->wifi_serial, &s->wifi_dirty, &s->wifi_loading);
    cancel_network_load(&s->devices_cancel, &s->devices_serial, &s->devices_dirty, &s->devices_loading);
}

static void on_wifi_changed(GVariant *params, gpointer page)
{
    (void)params;
    NetworkPage *s = g_object_get_data(G_OBJECT(page), "network-state");
    if (!s)
        return;
    if (s->mapped)
        request_network_list(s, TRUE);
    else
        s->wifi_dirty = TRUE;
}

static void on_devices_changed(GVariant *params, gpointer page)
{
    (void)params;
    NetworkPage *s = g_object_get_data(G_OBJECT(page), "network-state");
    if (!s)
        return;
    if (s->mapped)
        request_network_list(s, FALSE);
    else
        s->devices_dirty = TRUE;
}

/* --- Wi-Fi ---------------------------------------------------------------- */

static void on_password(GtkButton *ok, gpointer data)
{
    AdwDialog *dialog = g_object_get_data(G_OBJECT(ok), "dialog");
    GtkWidget *entry = g_object_get_data(G_OBJECT(dialog), "entry"), *owner = g_object_get_data(G_OBJECT(dialog), "owner");
    const char *password = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (strlen(password) < 8 || strlen(password) > 63) {
        andesite_toast(entry, "A Wi-Fi password has 8 to 63 characters");
        return;
    }
    andesite_call("Network", "ConnectWifi", g_variant_new("(ss)", g_object_get_data(G_OBJECT(dialog), "ssid"), password),
                  NULL, NULL, show_done, g_object_ref(owner));
    adw_dialog_close(dialog);
}

static void on_wifi(GtkWidget *row, gpointer data)
{
    const char *ssid = g_object_get_data(G_OBJECT(row), "ssid"), *security = g_object_get_data(G_OBJECT(row), "security");
    if (g_object_get_data(G_OBJECT(row), "connected"))
        return;
    if (g_str_equal(security, "8021x") && !g_object_get_data(G_OBJECT(row), "known")) {
        andesite_toast(row, "This network needs a company or school profile");
        return;
    }
    if (g_str_equal(security, "open") || g_object_get_data(G_OBJECT(row), "known")) {
        andesite_call("Network", "ConnectWifi", g_variant_new("(ss)", ssid, ""), NULL, NULL, show_done, owner_of(row));
        return;
    }
    AdwPreferencesPage *page = page_new();
    GtkWidget *entry = adw_password_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(entry), "Password");
    adw_preferences_group_add(group_new(page, NULL, NULL), entry);
    g_autofree char *title = g_strdup_printf("Connect to %s", ssid);
    AdwDialog *dialog = form_dialog(title, "Connect", GTK_WIDGET(page), G_CALLBACK(on_password), NULL);
    g_object_set_data_full(G_OBJECT(dialog), "ssid", g_strdup(ssid), g_free);
    g_object_set_data_full(G_OBJECT(dialog), "owner", owner_of(row), g_object_unref);
    g_object_set_data(G_OBJECT(dialog), "entry", entry);
    g_signal_connect_swapped(entry, "entry-activated", G_CALLBACK(gtk_widget_activate), g_object_get_data(G_OBJECT(dialog), "ok"));
    adw_dialog_present(dialog, row);
    gtk_widget_grab_focus(entry);
}

static void on_forget(GtkButton *button, gpointer row)
{
    andesite_call("Network", "ForgetWifi", g_variant_new("(s)", g_object_get_data(row, "ssid")), NULL, NULL, show_done, owner_of(row));
}

static void fill_wifi(GtkWidget *group, GVariant *list)
{
    group_clear(ADW_PREFERENCES_GROUP(group));
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        const char *security = andesite_dict_string(v, "security");
        gboolean known = andesite_dict_bool(v, "known"), connected = andesite_dict_bool(v, "connected"), open = g_str_equal(security, "open");
        GtkWidget *row = adw_action_row_new();
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), andesite_dict_string(v, "ssid"));
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), connected ? "Connected" : known ? "Saved" : open ? "Open: others can see what you send" : "");
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(andesite_wifi_icon(andesite_dict_uint(v, "strength"), !open)));
        g_object_set_data_full(G_OBJECT(row), "ssid", g_strdup(andesite_dict_string(v, "ssid")), g_free);
        g_object_set_data_full(G_OBJECT(row), "security", g_strdup(security), g_free);
        g_object_set_data(G_OBJECT(row), "known", GINT_TO_POINTER(known));
        g_object_set_data(G_OBJECT(row), "connected", GINT_TO_POINTER(connected));
        if (known) {
            GtkWidget *forget = flat_button("user-trash-symbolic", "Forget this network", TRUE);
            g_signal_connect(forget, "clicked", G_CALLBACK(on_forget), row);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), forget);
        }
        if (connected)
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("object-select-symbolic"));
        else if (!open)
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name("channel-secure-symbolic"));
        gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), !connected);
        g_signal_connect(row, "activated", G_CALLBACK(on_wifi), NULL);
        group_track(ADW_PREFERENCES_GROUP(group), row);
    }
}

static void on_scan(GtkButton *button, gpointer data)
{
    andesite_call("Network", "ScanWifi", NULL, NULL, NULL, show_done, owner_of(GTK_WIDGET(button)));
}

static void update_wifi(gpointer group)
{
    gboolean has = andesite_get_bool("Network", "HasWifi", FALSE), on = andesite_get_bool("Network", "WifiEnabled", FALSE);
    gtk_widget_set_visible(g_object_get_data(group, "switch-group"), has);
    gtk_widget_set_visible(group, has && on);
}

/* --- Devices -------------------------------------------------------------- */

static void on_addressing(GtkButton *ok, gpointer data)
{
    AdwDialog *dialog = g_object_get_data(G_OBJECT(ok), "dialog");
    gboolean dhcp = adw_combo_row_get_selected(g_object_get_data(G_OBJECT(dialog), "mode")) == 0;
    const char *address = gtk_editable_get_text(g_object_get_data(G_OBJECT(dialog), "address"));
    const char *gateway = gtk_editable_get_text(g_object_get_data(G_OBJECT(dialog), "gateway"));
    g_auto(GStrv) dns = g_strsplit_set(gtk_editable_get_text(g_object_get_data(G_OBJECT(dialog), "dns")), ", ", -1);
    g_autoptr(GStrvBuilder) servers = g_strv_builder_new();
    for (int i = 0; dns[i]; i++) {
        if (!*dns[i])
            continue;
        if (!g_hostname_is_ip_address(dns[i])) {
            andesite_toast(GTK_WIDGET(ok), "“%s” is not the address of a name server", dns[i]);
            return;
        }
        g_strv_builder_add(servers, dns[i]);
    }
    if (!dhcp) {
        g_auto(GStrv) parts = g_strsplit(address, "/", 2);
        guint64 prefix;
        if (g_strv_length(parts) != 2 || !g_hostname_is_ip_address(parts[0]) || strchr(parts[0], ':') ||
            !g_ascii_string_to_unsigned(parts[1], 10, 1, 32, &prefix, NULL)) {
            andesite_toast(GTK_WIDGET(ok), "Write the address like 192.168.1.20/24");
            return;
        }
        if (*gateway && (!g_hostname_is_ip_address(gateway) || strchr(gateway, ':'))) {
            andesite_toast(GTK_WIDGET(ok), "The router needs an address like 192.168.1.1");
            return;
        }
    }
    g_auto(GStrv) list = g_strv_builder_end(servers);
    if (g_strv_length(list) > 4) {
        andesite_toast(GTK_WIDGET(ok), "Use at most four name servers");
        return;
    }
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&b, "{sv}", "dhcp", g_variant_new_boolean(dhcp));
    g_variant_builder_add(&b, "{sv}", "dns", g_variant_new_strv((const char *const *)list, -1));
    if (!dhcp) {
        g_variant_builder_add(&b, "{sv}", "address", g_variant_new_string(address));
        g_variant_builder_add(&b, "{sv}", "gateway", g_variant_new_string(gateway));
    }
    andesite_call("Network", "SetAddressing", g_variant_new("(sa{sv})", g_object_get_data(G_OBJECT(dialog), "device"), &b),
                  "Change the network addresses", NULL, show_done, g_object_ref(g_object_get_data(G_OBJECT(dialog), "owner")));
    adw_dialog_close(dialog);
}

static void on_mode(AdwComboRow *mode, GParamSpec *pspec, gpointer group) { gtk_widget_set_visible(group, adw_combo_row_get_selected(mode) == 1); }

static GtkWidget *entry_in(AdwPreferencesGroup *group, const char *title, const char *text)
{
    GtkWidget *row = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
    gtk_editable_set_text(GTK_EDITABLE(row), text);
    adw_preferences_group_add(group, row);
    return row;
}

static void on_edit(GtkButton *button, gpointer row)
{
    GVariant *v = g_object_get_data(row, "info");
    g_auto(GStrv) addresses = andesite_dict_strv(v, "addresses"), dns = NULL;
    /* An older running daemon cannot distinguish an override from DHCP or VPN DNS. */
    if (!g_variant_lookup(v, "configured_dns", "^as", &dns)) {
        andesite_toast(GTK_WIDGET(button), "Restart after updating to change network addresses");
        return;
    }
    g_autofree char *servers = g_strjoinv(", ", dns);
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *top = group_new(page, NULL, NULL), *fixed = group_new(page, "Address", NULL), *names = group_new(page, "Name servers", "Leave empty to use what the network offers.");
    GtkWidget *mode = adw_combo_row_new();
    g_autoptr(GtkStringList) modes = gtk_string_list_new((const char *[]){ "Automatic", "By hand", NULL });
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(mode), "Addresses");
    adw_combo_row_set_model(ADW_COMBO_ROW(mode), G_LIST_MODEL(modes));
    adw_preferences_group_add(top, mode);
    GtkWidget *address = entry_in(fixed, "Address and prefix, such as 192.168.1.20/24", addresses[0] ? addresses[0] : "");
    GtkWidget *gateway = entry_in(fixed, "Router", andesite_dict_string(v, "gateway"));
    GtkWidget *dns_row = entry_in(names, "Servers, separated by commas", servers);
    AdwDialog *dialog = form_dialog(andesite_dict_string(v, "name"), "Apply", GTK_WIDGET(page), G_CALLBACK(on_addressing), NULL);
    g_object_set_data_full(G_OBJECT(dialog), "device", g_strdup(andesite_dict_string(v, "name")), g_free);
    g_object_set_data_full(G_OBJECT(dialog), "owner", owner_of(row), g_object_unref);
    g_object_set_data(G_OBJECT(dialog), "mode", mode);
    g_object_set_data(G_OBJECT(dialog), "address", address);
    g_object_set_data(G_OBJECT(dialog), "gateway", gateway);
    g_object_set_data(G_OBJECT(dialog), "dns", dns_row);
    g_signal_connect(mode, "notify::selected", G_CALLBACK(on_mode), fixed);
    adw_combo_row_set_selected(ADW_COMBO_ROW(mode), andesite_dict_bool(v, "dhcp") ? 0 : 1);
    on_mode(ADW_COMBO_ROW(mode), NULL, fixed);
    adw_dialog_present(dialog, row);
}

static void detail(GtkWidget *row, const char *title, const char *value)
{
    if (!*value)
        return;
    GtkWidget *r = adw_action_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(r), title);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(r), value);
    adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(r), TRUE);
    gtk_widget_add_css_class(r, "property");
    adw_expander_row_add_row(ADW_EXPANDER_ROW(row), r);
}

static void fill_devices(GtkWidget *group, GVariant *list)
{
    group_clear(ADW_PREFERENCES_GROUP(group));
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        gboolean wifi = g_str_equal(andesite_dict_string(v, "type"), "wifi");
        const char *state = andesite_dict_string(v, "state");
        g_auto(GStrv) addresses = andesite_dict_strv(v, "addresses"), dns = andesite_dict_strv(v, "dns");
        g_autofree char *all = g_strjoinv("\n", addresses), *servers = g_strjoinv(", ", dns);
        g_autofree char *speed = andesite_dict_uint(v, "speed") ? g_strdup_printf("%" G_GUINT64_FORMAT " Mbit/s", andesite_dict_uint(v, "speed")) : g_strdup("");
        GtkWidget *row = adw_expander_row_new(), *edit = flat_button("document-edit-symbolic", "Change the addresses", TRUE);
        g_autofree char *subtitle = g_strdup_printf("%s · %s", andesite_dict_string(v, "name"),
            g_str_equal(state, "online") ? "Connected" : g_str_equal(state, "connecting") ? "Connecting" : g_str_equal(state, "limited") ? "No internet" : "Not connected");
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), wifi ? "Wi-Fi adapter" : "Ethernet");
        adw_expander_row_set_subtitle(ADW_EXPANDER_ROW(row), subtitle);
        andesite_label(row, wifi ? "Wi-Fi adapter" : "Ethernet");
        andesite_describe(row, subtitle);
        adw_expander_row_add_prefix(ADW_EXPANDER_ROW(row), gtk_image_new_from_icon_name(wifi ? "network-wireless-symbolic" : "network-wired-symbolic"));
        detail(row, "Addresses", all);
        detail(row, "Router", andesite_dict_string(v, "gateway"));
        detail(row, "System name servers", servers);
        detail(row, "Speed", speed);
        detail(row, "Hardware address", andesite_dict_string(v, "mac"));
        g_object_set_data_full(G_OBJECT(row), "device", g_strdup(andesite_dict_string(v, "name")), g_free);
        g_object_set_data_full(G_OBJECT(row), "info", g_variant_ref(v), (GDestroyNotify)g_variant_unref);
        g_signal_connect(edit, "clicked", G_CALLBACK(on_edit), row);
        adw_expander_row_add_suffix(ADW_EXPANDER_ROW(row), edit);
        group_track(ADW_PREFERENCES_GROUP(group), row);
    }
    gtk_widget_set_visible(group, g_variant_n_children(list) > 0);
}

static void update_status(gpointer row)
{
    g_autofree char *state = andesite_get_string("Network", "State", "offline"), *type = andesite_get_string("Network", "PrimaryType", ""), *ssid = andesite_get_string("Network", "Ssid", "");
    gboolean online = g_str_equal(state, "online"), wifi = g_str_equal(type, "wifi");
    g_autofree char *through = wifi ? g_strdup_printf("Through the Wi-Fi network %s", ssid) : g_strdup("Through a cable");
    adw_preferences_row_set_title(row, online ? "Connected to the internet" : g_str_equal(state, "limited") ? "Connected, but without internet" :
                                  g_str_equal(state, "connecting") ? "Connecting…" : "Not connected");
    adw_action_row_set_subtitle(row, *type ? through : "");
    gtk_image_set_from_icon_name(g_object_get_data(row, "icon"), !*type ? "network-offline-symbolic" : wifi ? andesite_wifi_icon(andesite_get_int("Network", "Strength", 0), TRUE) : "network-wired-symbolic");
}

GtkWidget *page_network_new(void)
{
    AdwPreferencesPage *page = page_new();
    GtkWidget *status = adw_action_row_new(), *icon = gtk_image_new();
    gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(status), FALSE);
    adw_action_row_add_prefix(ADW_ACTION_ROW(status), icon);
    g_object_set_data(G_OBJECT(status), "icon", icon);
    adw_preferences_group_add(group_new(page, NULL, NULL), status);
    andesite_watch("Network", status, update_status, status);

    AdwPreferencesGroup *power = group_new(page, NULL, NULL);
    row_system_switch(power, "Wi-Fi", NULL, "Network", "WifiEnabled", "SetWifiEnabled", NULL);
    AdwPreferencesGroup *wifi = group_new(page, "Networks in range", NULL);
    GtkWidget *scan = flat_button("view-refresh-symbolic", "Search again", TRUE);
    g_signal_connect(scan, "clicked", G_CALLBACK(on_scan), NULL);
    adw_preferences_group_set_header_suffix(wifi, scan);
    g_object_set_data(G_OBJECT(wifi), "switch-group", power);
    andesite_watch("Network", wifi, update_wifi, wifi);

    AdwPreferencesGroup *devices = group_new(page, "Adapters", NULL);
    NetworkPage *s = g_new0(NetworkPage, 1);
    s->page = GTK_WIDGET(page);
    s->wifi = GTK_WIDGET(wifi);
    s->devices = GTK_WIDGET(devices);
    s->wifi_dirty = s->devices_dirty = TRUE;
    g_object_set_data_full(G_OBJECT(page), "network-state", s, network_state_free);
    g_signal_connect(page, "map", G_CALLBACK(on_network_map), s);
    g_signal_connect(page, "unmap", G_CALLBACK(on_network_unmap), s);
    andesite_on_signal("Network", "WifiChanged", page, on_wifi_changed, page);
    andesite_on_signal("Network", "DevicesChanged", page, on_devices_changed, page);
    return GTK_WIDGET(page);
}
