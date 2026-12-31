/* Bluetooth, straight from BlueZ. While the page is open it looks for devices and
 * answers BlueZ's pairing questions (org.bluez.Agent1). */
#include "settings.h"

#define BLUEZ "org.bluez"
#define AGENT_PATH "/org/andesite/Settings/BluetoothAgent"

typedef struct {
    GtkWidget *page, *power;
    AdwPreferencesGroup *main, *paired, *found, *none;
    GDBusObjectManager *manager;
    GDBusProxy *adapter;
    GDBusNodeInfo *agent_info;
    guint agent_id, idle;
    gboolean updating, scanning;
} Bt;

static const char agent_xml[] =
    "<node><interface name='org.bluez.Agent1'>"
    "<method name='Release'/><method name='Cancel'/>"
    "<method name='RequestPinCode'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
    "<method name='DisplayPinCode'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
    "<method name='RequestPasskey'><arg type='o' direction='in'/><arg type='u' direction='out'/></method>"
    "<method name='DisplayPasskey'><arg type='o' direction='in'/><arg type='u' direction='in'/><arg type='q' direction='in'/></method>"
    "<method name='RequestConfirmation'><arg type='o' direction='in'/><arg type='u' direction='in'/></method>"
    "<method name='RequestAuthorization'><arg type='o' direction='in'/></method>"
    "<method name='AuthorizeService'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
    "</interface></node>";

static void refresh(Bt *bt);

static gboolean prop_bool(GDBusProxy *p, const char *name)
{
    g_autoptr(GVariant) v = p ? g_dbus_proxy_get_cached_property(p, name) : NULL;
    return v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(v);
}

static char *prop_string(GDBusProxy *p, const char *name)
{
    g_autoptr(GVariant) v = p ? g_dbus_proxy_get_cached_property(p, name) : NULL;
    return v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) ? g_variant_dup_string(v, NULL) : NULL;
}

static void set_prop(GDBusProxy *p, const char *name, GVariant *value)
{
    g_dbus_proxy_call(p, "org.freedesktop.DBus.Properties.Set", g_variant_new("(ssv)", g_dbus_proxy_get_interface_name(p), name, value),
                      G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

/* --- Pairing questions ---------------------------------------------------- */

static char *device_name(Bt *bt, const char *path)
{
    g_autoptr(GDBusInterface) device = bt->manager ? g_dbus_object_manager_get_interface(bt->manager, path, BLUEZ ".Device1") : NULL;
    char *name = device ? prop_string(G_DBUS_PROXY(device), "Alias") : NULL;
    return name ? name : g_strdup("The device");
}

static void reject(GDBusMethodInvocation *invocation) { g_dbus_method_invocation_return_dbus_error(invocation, "org.bluez.Error.Rejected", "Rejected"); }

static void on_answer(AdwAlertDialog *dialog, const char *response, gpointer data)
{
    GDBusMethodInvocation *invocation = g_object_steal_data(G_OBJECT(dialog), "invocation");
    if (!invocation)
        return;
    GtkEditable *entry = g_object_get_data(G_OBJECT(dialog), "entry");
    const char *method = g_dbus_method_invocation_get_method_name(invocation);
    if (!g_str_equal(response, "yes")) {
        reject(invocation);
    } else if (g_str_equal(method, "RequestPinCode")) {
        g_dbus_method_invocation_return_value(invocation, g_variant_new("(s)", gtk_editable_get_text(entry)));
    } else if (g_str_equal(method, "RequestPasskey")) {
        guint64 key = 0;
        if (g_ascii_string_to_unsigned(gtk_editable_get_text(entry), 10, 0, 999999, &key, NULL))
            g_dbus_method_invocation_return_value(invocation, g_variant_new("(u)", (guint)key));
        else
            reject(invocation);
    } else {
        g_dbus_method_invocation_return_value(invocation, NULL);
    }
}

static void close_question(Bt *bt)
{
    AdwDialog *open = g_object_steal_data(G_OBJECT(bt->page), "question");
    if (!open)
        return;
    GDBusMethodInvocation *invocation = g_object_steal_data(G_OBJECT(open), "invocation");
    if (invocation)
        reject(invocation);
    adw_dialog_force_close(open);
}

static gboolean reject_if_unanswered(gpointer data)
{
    AdwDialog *dialog = data;
    GDBusMethodInvocation *invocation = g_object_steal_data(G_OBJECT(dialog), "invocation");
    if (invocation) /* closed without a response */
        reject(invocation);
    return G_SOURCE_REMOVE;
}

static void on_question_closed(AdwDialog *dialog, gpointer page)
{
    if (g_object_get_data(page, "question") == dialog)
        g_object_set_data(page, "question", NULL);
    /* AdwAlertDialog emits response from its closed class handler, after this handler runs.
     * Let that response take the invocation first; if none comes, reject it from idle. */
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, reject_if_unanswered, g_object_ref(dialog), g_object_unref);
}

static void ask(Bt *bt, GDBusMethodInvocation *invocation, const char *title, const char *body, gboolean with_entry, const char *yes)
{
    close_question(bt);
    AdwDialog *dialog = adw_alert_dialog_new(title, NULL);
    adw_alert_dialog_set_body(ADW_ALERT_DIALOG(dialog), body);
    adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "no", invocation ? "Cancel" : "Close");
    if (invocation) {
        adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "yes", yes);
        adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "yes", ADW_RESPONSE_SUGGESTED);
        g_object_set_data(G_OBJECT(dialog), "invocation", invocation);
        g_signal_connect(dialog, "response", G_CALLBACK(on_answer), NULL);
    }
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), invocation ? "yes" : "no");
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "no");
    if (with_entry) {
        GtkWidget *entry = gtk_entry_new();
        gtk_entry_set_activates_default(GTK_ENTRY(entry), TRUE);
        andesite_label(entry, title);
        adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), entry);
        g_object_set_data(G_OBJECT(dialog), "entry", entry);
    }
    g_object_set_data(G_OBJECT(bt->page), "question", dialog);
    g_signal_connect_object(dialog, "closed", G_CALLBACK(on_question_closed), bt->page, 0);
    adw_dialog_present(dialog, bt->page);
}

static void on_agent(GDBusConnection *bus, const char *sender, const char *path, const char *iface, const char *method,
                     GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    Bt *bt = data;
    const char *device = "", *text = "";
    guint32 key = 0;
    if (g_variant_n_children(params) > 0)
        g_variant_get_child(params, 0, "&o", &device);
    g_autofree char *name = device_name(bt, device);
    g_autofree char *title = g_strdup_printf("Pair with %s?", name);
    g_autofree char *body = NULL;

    if (g_str_equal(method, "Release") || g_str_equal(method, "Cancel")) {
        close_question(bt);
        g_dbus_method_invocation_return_value(invocation, NULL);
    } else if (g_str_equal(method, "RequestConfirmation")) {
        g_variant_get_child(params, 1, "u", &key);
        body = g_strdup_printf("Check that the device shows this number:\n\n%06u", key);
        ask(bt, invocation, title, body, FALSE, "It does");
    } else if (g_str_equal(method, "RequestAuthorization") || g_str_equal(method, "AuthorizeService")) {
        ask(bt, invocation, title, "It wants to connect to this computer.", FALSE, "Allow");
    } else if (g_str_equal(method, "RequestPinCode") || g_str_equal(method, "RequestPasskey")) {
        ask(bt, invocation, title, "Enter the code from the device or its manual. Often it is 0000.", TRUE, "Pair");
    } else { /* DisplayPinCode, DisplayPasskey: shown until paired */
        if (g_str_equal(method, "DisplayPinCode")) {
            g_variant_get_child(params, 1, "&s", &text);
            body = g_strdup_printf("Type this on %s, then press Enter:\n\n%s", name, text);
        } else {
            g_variant_get_child(params, 1, "u", &key);
            body = g_strdup_printf("Type this on %s, then press Enter:\n\n%06u", name, key);
        }
        ask(bt, NULL, title, body, FALSE, NULL);
        g_dbus_method_invocation_return_value(invocation, NULL);
    }
}

static void register_agent(Bt *bt)
{
    static const GDBusInterfaceVTable vtable = { .method_call = on_agent };
    GDBusConnection *bus = g_dbus_object_manager_client_get_connection(G_DBUS_OBJECT_MANAGER_CLIENT(bt->manager));
    if (!bt->agent_id)
        bt->agent_id = g_dbus_connection_register_object(bus, AGENT_PATH, bt->agent_info->interfaces[0], &vtable, bt, NULL, NULL);
    g_dbus_connection_call(bus, BLUEZ, "/org/bluez", BLUEZ ".AgentManager1", "RegisterAgent",
                           g_variant_new("(os)", AGENT_PATH, "KeyboardDisplay"), NULL, 0, -1, NULL, NULL, NULL);
    g_dbus_connection_call(bus, BLUEZ, "/org/bluez", BLUEZ ".AgentManager1", "RequestDefaultAgent",
                           g_variant_new("(o)", AGENT_PATH), NULL, 0, -1, NULL, NULL, NULL);
}

/* --- Devices -------------------------------------------------------------- */

typedef struct { GtkWidget *page; GDBusProxy *device; gboolean connect_after; } Step;

static void on_step(GObject *source, GAsyncResult *result, gpointer data)
{
    Step *step = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_proxy_call_finish(G_DBUS_PROXY(source), result, &error);
    if (!reply) {
        g_dbus_error_strip_remote_error(error);
        g_message("bluetooth: %s", error->message);
        andesite_toast(step->page, "That did not work. Is the device on and near?");
    } else if (step->connect_after) {
        step->connect_after = FALSE;
        set_prop(step->device, "Trusted", g_variant_new_boolean(TRUE));
        g_dbus_proxy_call(step->device, "Connect", NULL, G_DBUS_CALL_FLAGS_NONE, 60000, NULL, on_step, step);
        return;
    }
    g_object_unref(step->page);
    g_object_unref(step->device);
    g_free(step);
}

static void device_step(Bt *bt, GDBusProxy *device, const char *method, gboolean connect_after)
{
    Step *step = g_new0(Step, 1);
    step->page = g_object_ref(bt->page);
    step->device = g_object_ref(device);
    step->connect_after = connect_after;
    g_dbus_proxy_call(device, method, NULL, G_DBUS_CALL_FLAGS_NONE, 90000, NULL, on_step, step);
}

static void on_device(GtkWidget *row, Bt *bt)
{
    GDBusProxy *device = g_object_get_data(G_OBJECT(row), "device");
    if (!prop_bool(device, "Paired")) {
        andesite_toast(row, "Pairing…");
        device_step(bt, device, "Pair", TRUE);
    } else {
        device_step(bt, device, prop_bool(device, "Connected") ? "Disconnect" : "Connect", FALSE);
    }
}

static void on_forget(GtkButton *button, Bt *bt)
{
    GDBusProxy *device = g_object_get_data(G_OBJECT(button), "device");
    if (bt->adapter)
        g_dbus_proxy_call(bt->adapter, "RemoveDevice", g_variant_new("(o)", g_dbus_proxy_get_object_path(device)), 0, -1, NULL, NULL, NULL);
}

static void add_device(Bt *bt, GDBusProxy *device, GDBusProxy *battery)
{
    gboolean paired = prop_bool(device, "Paired"), connected = prop_bool(device, "Connected");
    g_autofree char *name = prop_string(device, "Name"), *alias = prop_string(device, "Alias"), *icon = prop_string(device, "Icon");
    if (!paired && !name)
        return; /* nameless beacons */
    GtkWidget *row = adw_action_row_new();
    g_autofree char *symbolic = icon ? g_strdup_printf("%s-symbolic", icon) : g_strdup("bluetooth-active-symbolic");
    g_autoptr(GVariant) level = battery ? g_dbus_proxy_get_cached_property(battery, "Percentage") : NULL;
    g_autofree char *state = level && connected ? g_strdup_printf("Connected · Battery %u %%", g_variant_get_byte(level)) : g_strdup(connected ? "Connected" : paired ? "Not connected" : "");
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), alias ? alias : name);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(row), state);
    adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(
        gtk_icon_theme_has_icon(gtk_icon_theme_get_for_display(gdk_display_get_default()), symbolic) ? symbolic : "bluetooth-active-symbolic"));
    g_object_set_data_full(G_OBJECT(row), "device", g_object_ref(device), g_object_unref);
    if (paired) {
        GtkWidget *forget = flat_button("user-trash-symbolic", "Forget this device", TRUE);
        g_object_set_data_full(G_OBJECT(forget), "device", g_object_ref(device), g_object_unref);
        g_signal_connect(forget, "clicked", G_CALLBACK(on_forget), bt);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), forget);
    }
    GtkWidget *label = gtk_label_new(!paired ? "Pair" : connected ? "Disconnect" : "Connect");
    gtk_widget_add_css_class(label, "dim-label");
    adw_action_row_add_suffix(ADW_ACTION_ROW(row), label);
    gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
    g_signal_connect(row, "activated", G_CALLBACK(on_device), bt);
    group_track(paired ? bt->paired : bt->found, row);
}

static void scan(Bt *bt, gboolean on)
{
    if (!bt->adapter || on == bt->scanning || (on && !prop_bool(bt->adapter, "Powered")))
        return;
    bt->scanning = on;
    g_dbus_proxy_call(bt->adapter, on ? "StartDiscovery" : "StopDiscovery", NULL, 0, -1, NULL, NULL, NULL);
}

static gboolean do_refresh(gpointer data)
{
    Bt *bt = data;
    bt->idle = 0;
    g_clear_object(&bt->adapter);
    group_clear(bt->paired);
    group_clear(bt->found);
    GList *objects = bt->manager ? g_dbus_object_manager_get_objects(bt->manager) : NULL;
    for (GList *l = objects; l; l = l->next) {
        g_autoptr(GDBusInterface) adapter = g_dbus_object_get_interface(l->data, BLUEZ ".Adapter1");
        if (adapter && !bt->adapter)
            bt->adapter = G_DBUS_PROXY(g_steal_pointer(&adapter));
    }
    gboolean on = prop_bool(bt->adapter, "Powered");
    for (GList *l = objects; on && l; l = l->next) {
        g_autoptr(GDBusInterface) device = g_dbus_object_get_interface(l->data, BLUEZ ".Device1");
        g_autoptr(GDBusInterface) battery = g_dbus_object_get_interface(l->data, BLUEZ ".Battery1");
        if (device)
            add_device(bt, G_DBUS_PROXY(device), battery ? G_DBUS_PROXY(battery) : NULL);
    }
    g_list_free_full(objects, g_object_unref);

    bt->updating = TRUE;
    adw_switch_row_set_active(ADW_SWITCH_ROW(bt->power), on);
    bt->updating = FALSE;
    GPtrArray *paired = g_object_get_data(G_OBJECT(bt->paired), "rows");
    gtk_widget_set_visible(GTK_WIDGET(bt->main), bt->adapter != NULL);
    gtk_widget_set_visible(GTK_WIDGET(bt->none), bt->adapter == NULL);
    gtk_widget_set_visible(GTK_WIDGET(bt->paired), paired && paired->len);
    gtk_widget_set_visible(GTK_WIDGET(bt->found), on);
    if (!on)
        bt->scanning = FALSE;
    if (on && gtk_widget_get_mapped(bt->page))
        scan(bt, TRUE);
    return G_SOURCE_REMOVE;
}

/* Scanning changes a lot at once; draw at most a few times per second. */
static void refresh(Bt *bt) { if (!bt->idle) bt->idle = g_timeout_add(300, do_refresh, bt); }

static void on_props(GDBusObjectManagerClient *m, GDBusObjectProxy *o, GDBusProxy *p, GVariant *changed, const char *const *invalidated, Bt *bt)
{
    /* Signal strength changes all the time and is not shown */
    GVariantIter iter;
    const char *key;
    g_variant_iter_init(&iter, changed);
    while (g_variant_iter_next(&iter, "{&sv}", &key, NULL))
        if (!g_str_equal(key, "RSSI") && !g_str_equal(key, "ManufacturerData") && !g_str_equal(key, "TxPower") && !g_str_equal(key, "ServiceData")) {
            refresh(bt);
            return;
        }
}

static void on_owner(GDBusObjectManagerClient *manager, GParamSpec *pspec, Bt *bt)
{
    g_autofree char *owner = g_dbus_object_manager_client_get_name_owner(manager);
    bt->scanning = FALSE;
    if (owner)
        register_agent(bt);
    refresh(bt);
}

static void on_power(GtkWidget *row, GParamSpec *pspec, Bt *bt)
{
    if (!bt->updating && bt->adapter)
        set_prop(bt->adapter, "Powered", g_variant_new_boolean(adw_switch_row_get_active(ADW_SWITCH_ROW(row))));
}

static void on_manager(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) page = data;
    g_autoptr(GError) error = NULL;
    Bt *bt = g_object_get_data(G_OBJECT(page), "bt");
    bt->manager = g_dbus_object_manager_client_new_for_bus_finish(result, &error);
    if (bt->manager) {
        g_signal_connect_swapped(bt->manager, "object-added", G_CALLBACK(refresh), bt);
        g_signal_connect_swapped(bt->manager, "object-removed", G_CALLBACK(refresh), bt);
        g_signal_connect(bt->manager, "interface-proxy-properties-changed", G_CALLBACK(on_props), bt);
        g_signal_connect(bt->manager, "notify::name-owner", G_CALLBACK(on_owner), bt);
        on_owner(G_DBUS_OBJECT_MANAGER_CLIENT(bt->manager), NULL, bt);
    }
    refresh(bt);
}

static void on_map(GtkWidget *page, Bt *bt) { scan(bt, TRUE); }
static void on_unmap(GtkWidget *page, Bt *bt) { scan(bt, FALSE); }

static void bt_free(gpointer p)
{
    Bt *bt = p;
    close_question(bt);
    if (bt->idle)
        g_source_remove(bt->idle);
    if (bt->manager) {
        if (bt->agent_id)
            g_dbus_connection_unregister_object(g_dbus_object_manager_client_get_connection(G_DBUS_OBJECT_MANAGER_CLIENT(bt->manager)), bt->agent_id);
        g_signal_handlers_disconnect_by_data(bt->manager, bt);
        g_object_unref(bt->manager);
    }
    g_clear_object(&bt->adapter);
    g_dbus_node_info_unref(bt->agent_info);
    g_free(bt);
}

GtkWidget *page_bluetooth_new(void)
{
    AdwPreferencesPage *page = page_new();
    Bt *bt = g_new0(Bt, 1);
    bt->page = GTK_WIDGET(page);
    bt->agent_info = g_dbus_node_info_new_for_xml(agent_xml, NULL);
    bt->none = group_new(page, NULL, "This device has no Bluetooth adapter.");
    bt->main = group_new(page, NULL, NULL);
    bt->power = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(bt->power), "Bluetooth");
    g_signal_connect(bt->power, "notify::active", G_CALLBACK(on_power), bt);
    adw_preferences_group_add(bt->main, bt->power);
    bt->paired = group_new(page, "My devices", NULL);
    bt->found = group_new(page, "Near you", "Put a new device into pairing mode to see it here.");
    gtk_widget_set_visible(GTK_WIDGET(bt->main), FALSE);
    gtk_widget_set_visible(GTK_WIDGET(bt->paired), FALSE);
    gtk_widget_set_visible(GTK_WIDGET(bt->found), FALSE);
    g_object_set_data_full(G_OBJECT(page), "bt", bt, bt_free);
    g_signal_connect(page, "map", G_CALLBACK(on_map), bt);
    g_signal_connect(page, "unmap", G_CALLBACK(on_unmap), bt);
    g_dbus_object_manager_client_new_for_bus(G_BUS_TYPE_SYSTEM, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_NONE, BLUEZ, "/", NULL, NULL, NULL, NULL, on_manager, g_object_ref(page));
    return GTK_WIDGET(page);
}
