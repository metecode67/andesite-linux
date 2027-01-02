/* load_list releases old requests, ignores stale replies and stops when its owner dies. */
#include "settings.h"
#include <gio/gio.h>

static GDBusConnection *service_bus;
static GDBusNodeInfo *network_node, *properties_node;
static GMainContext *service_ctx;
static GMutex service_lock;
static GCond service_ready;
static gboolean service_started;
static GDBusMethodInvocation *delayed_invocation;
static gint service_calls;
static guint fill_calls;
static char *last_ssid;
static gboolean delay_first;
static gboolean emit_first_signal;

/* Build one a{sv} dictionary in an aa{sv} array. */
static GVariant *wifi_reply(const char *ssid)
{
    GVariantBuilder array, dict;
    g_variant_builder_init(&array, G_VARIANT_TYPE("aa{sv}"));
    g_variant_builder_init(&dict, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&dict, "{sv}", "ssid", g_variant_new_string(ssid));
    g_variant_builder_add(&dict, "{sv}", "security", g_variant_new_string("open"));
    g_variant_builder_add(&dict, "{sv}", "strength", g_variant_new_uint32(80));
    g_variant_builder_add(&dict, "{sv}", "known", g_variant_new_boolean(FALSE));
    g_variant_builder_add(&dict, "{sv}", "connected", g_variant_new_boolean(FALSE));
    g_variant_builder_add_value(&array, g_variant_builder_end(&dict));
    return g_variant_builder_end(&array);
}

static void return_wifi(GDBusMethodInvocation *invocation, const char *ssid)
{
    g_dbus_method_invocation_return_value(invocation, g_variant_new("(@aa{sv})", wifi_reply(ssid)));
}

static void service_timeout(guint ms, GSourceFunc callback)
{
    GSource *source = g_timeout_source_new(ms);
    g_source_set_callback(source, callback, NULL, NULL);
    g_source_attach(source, service_ctx);
    g_source_unref(source);
}

static gboolean reply_stale(gpointer data)
{
    (void)data;
    g_mutex_lock(&service_lock);
    GDBusMethodInvocation *invocation = delayed_invocation;
    delayed_invocation = NULL;
    g_mutex_unlock(&service_lock);
    if (invocation)
        return_wifi(invocation, "stale");
    return G_SOURCE_REMOVE;
}

static gboolean emit_wifi_changed(gpointer data)
{
    (void)data;
    GError *error = NULL;
    g_dbus_connection_emit_signal(service_bus, NULL, "/org/andesite/System1",
                                  "org.andesite.System1.Network", "WifiChanged", NULL, &error);
    g_assert_no_error(error);
    return G_SOURCE_REMOVE;
}

static void on_method_call(GDBusConnection *connection, const char *sender, const char *path, const char *iface,
                           const char *method, GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    (void)connection;
    (void)sender;
    (void)path;
    (void)params;
    (void)data;
    if (g_str_equal(iface, "org.freedesktop.DBus.Properties")) {
        if (g_str_equal(method, "GetAll")) {
            GVariant *dict = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0));
            GVariant *reply = g_variant_new_tuple(&dict, 1);
            g_dbus_method_invocation_return_value(invocation, reply);
            g_variant_unref(dict);
        } else {
            g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownProperty", "No properties");
        }
        return;
    }
    if (!g_str_equal(iface, "org.andesite.System1.Network") || !g_str_equal(method, "ListWifi")) {
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownMethod", "Unknown method");
        return;
    }
    int call = g_atomic_int_add(&service_calls, 1) + 1;
    g_mutex_lock(&service_lock);
    gboolean delay = delay_first && call == 1;
    gboolean emit = emit_first_signal;
    if (delay)
        delayed_invocation = invocation;
    g_mutex_unlock(&service_lock);
    if (delay) {
        service_timeout(200, reply_stale);
        if (emit)
            service_timeout(30, emit_wifi_changed);
        return;
    }
    return_wifi(invocation, "fresh");
}

static const char network_xml[] =
    "<node>"
    " <interface name='org.andesite.System1.Network'>"
    "  <method name='ListWifi'>"
    "   <arg type='aa{sv}' direction='out'/>"
    "  </method>"
    "  <signal name='WifiChanged'/>"
    " </interface>"
    "</node>";

static const char properties_xml[] =
    "<node>"
    " <interface name='org.freedesktop.DBus.Properties'>"
    "  <method name='Get'>"
    "   <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/>"
    "  </method>"
    "  <method name='GetAll'>"
    "   <arg type='s' direction='in'/><arg type='a{sv}' direction='out'/>"
    "  </method>"
    "  <method name='Set'>"
    "   <arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='in'/>"
    "  </method>"
    " </interface>"
    "</node>";

static gpointer service_thread(gpointer data)
{
    char *address = data;
    service_ctx = g_main_context_new();
    g_main_context_push_thread_default(service_ctx);
    GError *error = NULL;
    service_bus = g_dbus_connection_new_for_address_sync(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, &error);
    g_assert_no_error(error);
    g_free(address);
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(
        service_bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "RequestName",
        g_variant_new("(su)", "org.andesite.System1", 0), G_VARIANT_TYPE("(u)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error);
    g_assert_no_error(error);
    guint result = 0;
    g_variant_get(reply, "(u)", &result);
    g_assert_cmpuint(result, ==, 1);
    network_node = g_dbus_node_info_new_for_xml(network_xml, &error);
    g_assert_no_error(error);
    properties_node = g_dbus_node_info_new_for_xml(properties_xml, &error);
    g_assert_no_error(error);
    static const GDBusInterfaceVTable vtable = { .method_call = on_method_call };
    g_dbus_connection_register_object(service_bus, "/org/andesite/System1", network_node->interfaces[0], &vtable, NULL, NULL, &error);
    g_assert_no_error(error);
    g_dbus_connection_register_object(service_bus, "/org/andesite/System1", properties_node->interfaces[0], &vtable, NULL, NULL, &error);
    g_assert_no_error(error);
    g_mutex_lock(&service_lock);
    service_started = TRUE;
    g_cond_signal(&service_ready);
    g_mutex_unlock(&service_lock);
    for (;;)
        g_main_context_iteration(service_ctx, TRUE);
    return NULL;
}

static void setup_service(void)
{
    const char *session = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    g_assert_nonnull(session);
    g_setenv("DBUS_SYSTEM_BUS_ADDRESS", session, TRUE);
    g_mutex_init(&service_lock);
    g_cond_init(&service_ready);
    g_thread_unref(g_thread_new("fake-andesited", service_thread, g_strdup(session)));
    g_mutex_lock(&service_lock);
    while (!service_started)
        g_cond_wait(&service_ready, &service_lock);
    g_mutex_unlock(&service_lock);
}

static void reset_service(void)
{
    g_atomic_int_set(&service_calls, 0);
    fill_calls = 0;
    g_clear_pointer(&last_ssid, g_free);
    g_mutex_lock(&service_lock);
    delayed_invocation = NULL;
    delay_first = TRUE;
    emit_first_signal = TRUE;
    g_mutex_unlock(&service_lock);
}

static void fill_wifi(GtkWidget *owner, GVariant *list)
{
    (void)owner;
    fill_calls++;
    g_free(last_ssid);
    last_ssid = g_strdup("");
    if (g_variant_n_children(list) > 0) {
        g_autoptr(GVariant) item = g_variant_get_child_value(list, 0);
        const char *ssid = andesite_dict_string(item, "ssid");
        g_free(last_ssid);
        last_ssid = g_strdup(ssid);
    }
}

static void reload_wifi(GVariant *params, gpointer owner)
{
    (void)params;
    load_list(owner, "Network", "ListWifi", fill_wifi);
}

static void run_for(gint64 microseconds)
{
    gint64 end = g_get_monotonic_time() + microseconds;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}

static void wait_for_service_calls(gint want)
{
    gint64 end = g_get_monotonic_time() + 100 * 1000;
    while (g_get_monotonic_time() < end && g_atomic_int_get(&service_calls) < want) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(500);
    }
    g_assert_cmpint(g_atomic_int_get(&service_calls), ==, want);
}

static GtkWidget *window_with_owner(GtkWidget **out_window)
{
    GtkWidget *window = gtk_window_new();
    GtkWidget *owner = GTK_WIDGET(adw_preferences_group_new());
    gtk_window_set_child(GTK_WINDOW(window), owner);
    gtk_window_present(GTK_WINDOW(window));
    run_for(20 * 1000);
    *out_window = window;
    return owner;
}

static void test_newest_reply_wins(void)
{
    reset_service();
    GtkWidget *window = NULL;
    GtkWidget *owner = window_with_owner(&window);
    load_list(owner, "Network", "ListWifi", fill_wifi);
    andesite_on_signal("Network", "WifiChanged", owner, reload_wifi, owner);
    run_for(350 * 1000);
    g_assert_cmpuint(service_calls, ==, 2);
    g_assert_cmpuint(fill_calls, ==, 1);
    g_assert_cmpstr(last_ssid, ==, "fresh");
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(50 * 1000);
}

static void test_hidden_owner_waits_and_requests_once_on_map(void)
{
    reset_service();
    GtkWidget *window = NULL;
    GtkWidget *owner = window_with_owner(&window);
    g_assert_true(gtk_widget_get_mapped(owner));
    andesite_on_signal("Network", "WifiChanged", owner, reload_wifi, owner);
    g_mutex_lock(&service_lock);
    emit_first_signal = FALSE;
    g_mutex_unlock(&service_lock);

    /* First ListWifi is delayed by the fake service; hide while it is active. */
    load_list(owner, "Network", "ListWifi", fill_wifi);
    wait_for_service_calls(1);
    g_assert_cmpuint(fill_calls, ==, 0);
    gtk_widget_set_visible(owner, FALSE);
    run_for(10 * 1000);
    g_assert_false(gtk_widget_get_mapped(owner));

    /* Repeated hidden loads/signals must not call the service or fill rows. */
    load_list(owner, "Network", "ListWifi", fill_wifi);
    load_list(owner, "Network", "ListWifi", fill_wifi);
    service_timeout(20, emit_wifi_changed);
    service_timeout(40, emit_wifi_changed);
    run_for(260 * 1000);
    g_assert_cmpuint(service_calls, ==, 1);
    g_assert_cmpuint(fill_calls, ==, 0);

    /* Mapping starts exactly one fresh load and one fill. */
    gtk_widget_set_visible(owner, TRUE);
    run_for(60 * 1000);
    g_assert_true(gtk_widget_get_mapped(owner));
    g_assert_cmpuint(service_calls, ==, 2);
    g_assert_cmpuint(fill_calls, ==, 1);
    g_assert_cmpstr(last_ssid, ==, "fresh");

    /* A clean hidden phase with signals is coalesced until the next map. */
    gtk_widget_set_visible(owner, FALSE);
    run_for(10 * 1000);
    load_list(owner, "Network", "ListWifi", fill_wifi);
    service_timeout(10, emit_wifi_changed);
    run_for(80 * 1000);
    g_assert_cmpuint(service_calls, ==, 2);
    g_assert_cmpuint(fill_calls, ==, 1);
    gtk_widget_set_visible(owner, TRUE);
    run_for(60 * 1000);
    g_assert_cmpuint(service_calls, ==, 3);
    g_assert_cmpuint(fill_calls, ==, 2);
    g_assert_cmpstr(last_ssid, ==, "fresh");

    /* A clean remap without hidden changes must not reload. */
    gtk_widget_set_visible(owner, FALSE);
    run_for(10 * 1000);
    gtk_widget_set_visible(owner, TRUE);
    run_for(60 * 1000);
    g_assert_cmpuint(service_calls, ==, 3);
    g_assert_cmpuint(fill_calls, ==, 2);

    gtk_window_destroy(GTK_WINDOW(window));
    run_for(50 * 1000);
}

static void test_closed_owner_with_reference_is_not_filled(void)
{
    reset_service();
    GtkWidget *window = NULL;
    GtkWidget *owner = window_with_owner(&window);
    load_list(owner, "Network", "ListWifi", fill_wifi);
    g_object_ref(owner);
    GWeakRef weak;
    g_weak_ref_init(&weak, G_OBJECT(owner));
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(300 * 1000);
    g_assert_cmpuint(fill_calls, ==, 0);
    GtkWidget *alive = g_weak_ref_get(&weak);
    g_assert_nonnull(alive);
    g_object_unref(alive);
    g_object_unref(owner);
    g_assert_null(g_weak_ref_get(&weak));
    g_weak_ref_clear(&weak);
}

static void test_destroyed_owner_is_released(void)
{
    reset_service();
    GtkWidget *window = NULL;
    GtkWidget *owner = window_with_owner(&window);
    load_list(owner, "Network", "ListWifi", fill_wifi);
    GWeakRef weak;
    g_weak_ref_init(&weak, G_OBJECT(owner));
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(30 * 1000);
    g_assert_null(g_weak_ref_get(&weak));
    g_weak_ref_clear(&weak);
    run_for(300 * 1000);
    g_assert_cmpuint(fill_calls, ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    setup_service();
    adw_init();
    g_test_add_func("/settings/list-load/newest-reply-wins", test_newest_reply_wins);
    g_test_add_func("/settings/list-load/hidden-owner-waits-for-map", test_hidden_owner_waits_and_requests_once_on_map);
    g_test_add_func("/settings/list-load/closed-owner-with-reference", test_closed_owner_with_reference_is_not_filled);
    g_test_add_func("/settings/list-load/destroyed-owner-released", test_destroyed_owner_is_released);
    return g_test_run();
}
