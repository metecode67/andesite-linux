/* A failed StartDiscovery must not leave the Bluetooth page believing it is
 * still scanning: back off and retry once BlueZ is ready, ignore obsolete
 * replies from an old adapter, and reconcile Start/Stop ownership while
 * visibility changes with calls still pending. */
#include "settings.h"

#define ADAPTER0_PATH "/org/bluez/hci0"
#define ADAPTER1_PATH "/org/bluez/hci1"

typedef struct {
    GDBusMethodInvocation *invocation;
    char *path;
} PendingCall;

typedef struct {
    gboolean start;
    char path[64];
    gint64 when;
} ScanEvent;

static GDBusConnection *service_bus;
static gboolean name_owned;
static char active_adapter[64] = ADAPTER0_PATH;
static ScanEvent events[64];
static int event_count, start_calls, stop_calls;
static gboolean hold_start, hold_stop, announce_on_start, refresh_toggle;
static int fail_starts, fail_stops;
static const char *fail_start_error = "org.bluez.Error.NotReady";
static const char *fail_start_message = "Resource Not Ready";
static GQueue pending_starts = G_QUEUE_INIT;
static GQueue pending_stops = G_QUEUE_INIT;

static const char bluez_xml[] =
    "<node>"
    "<interface name='org.freedesktop.DBus.ObjectManager'>"
    "<method name='GetManagedObjects'><arg type='a{oa{sa{sv}}}' direction='out'/></method>"
    "</interface>"
    "<interface name='org.bluez.Adapter1'>"
    "<method name='StartDiscovery'/><method name='StopDiscovery'/>"
    "<property name='Powered' type='b' access='read'/>"
    "<property name='Discovering' type='b' access='read'/>"
    "</interface>"
    "<interface name='org.bluez.AgentManager1'>"
    "<method name='RegisterAgent'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
    "<method name='RequestDefaultAgent'><arg type='o' direction='in'/></method>"
    "</interface>"
    "<interface name='org.bluez.Device1'>"
    "<property name='Paired' type='b' access='read'/>"
    "<property name='Connected' type='b' access='read'/>"
    "<property name='Name' type='s' access='read'/>"
    "<property name='Alias' type='s' access='read'/>"
    "</interface>"
    "</node>";

static void record_event(gboolean start, const char *path)
{
    if (start)
        start_calls++;
    else
        stop_calls++;
    g_assert_cmpint(event_count, <, (int)G_N_ELEMENTS(events));
    ScanEvent *event = &events[event_count++];
    event->start = start;
    g_strlcpy(event->path, path, sizeof(event->path));
    event->when = g_get_monotonic_time();
}

static void enqueue_pending(GQueue *queue, GDBusMethodInvocation *invocation, const char *path)
{
    PendingCall *call = g_new0(PendingCall, 1);
    call->invocation = invocation;
    call->path = g_strdup(path);
    g_queue_push_tail(queue, call);
}

static GVariant *managed_objects(void)
{
    GVariantBuilder objects;
    g_variant_builder_init(&objects, G_VARIANT_TYPE("a{oa{sa{sv}}}"));
    g_variant_builder_open(&objects, G_VARIANT_TYPE("{oa{sa{sv}}}"));
    g_variant_builder_add(&objects, "o", active_adapter);
    g_variant_builder_open(&objects, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_open(&objects, G_VARIANT_TYPE("{sa{sv}}"));
    g_variant_builder_add(&objects, "s", "org.bluez.Adapter1");
    g_variant_builder_open(&objects, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&objects, "{sv}", "Powered", g_variant_new_boolean(TRUE));
    g_variant_builder_close(&objects);
    g_variant_builder_close(&objects);
    g_variant_builder_close(&objects);
    g_variant_builder_close(&objects);
    return g_variant_builder_end(&objects);
}

static void announce_device(void)
{
    GVariantBuilder ifaces;
    g_variant_builder_init(&ifaces, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_open(&ifaces, G_VARIANT_TYPE("{sa{sv}}"));
    g_variant_builder_add(&ifaces, "s", "org.bluez.Device1");
    g_variant_builder_open(&ifaces, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&ifaces, "{sv}", "Name", g_variant_new_string("Test speaker"));
    g_variant_builder_add(&ifaces, "{sv}", "Alias", g_variant_new_string("Test speaker"));
    g_variant_builder_add(&ifaces, "{sv}", "Paired", g_variant_new_boolean(FALSE));
    g_variant_builder_add(&ifaces, "{sv}", "Connected", g_variant_new_boolean(FALSE));
    g_variant_builder_close(&ifaces);
    g_variant_builder_close(&ifaces);
    g_autofree char *device = g_strdup_printf("%s/dev_01", active_adapter);
    g_autoptr(GError) error = NULL;
    g_dbus_connection_emit_signal(service_bus, NULL, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
        g_variant_new("(o@a{sa{sv}})", device, g_variant_builder_end(&ifaces)), &error);
    g_assert_no_error(error);
}

static void on_object_manager(GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                              const char *method, GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    if (g_str_equal(method, "GetManagedObjects")) {
        GVariant *objects[] = { managed_objects() };
        g_dbus_method_invocation_return_value(invocation, g_variant_new_tuple(objects, 1));
    } else {
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownMethod", method);
    }
}

static void on_adapter(GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                       const char *method, GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    if (g_str_equal(method, "StartDiscovery")) {
        record_event(TRUE, path);
        if (hold_start) {
            enqueue_pending(&pending_starts, invocation, path);
            return;
        }
        if (fail_starts > 0) {
            fail_starts--;
            g_dbus_method_invocation_return_dbus_error(invocation, fail_start_error, fail_start_message);
            return;
        }
        g_dbus_method_invocation_return_value(invocation, NULL);
        if (announce_on_start)
            announce_device();
    } else if (g_str_equal(method, "StopDiscovery")) {
        record_event(FALSE, path);
        if (hold_stop) {
            enqueue_pending(&pending_stops, invocation, path);
            return;
        }
        if (fail_stops > 0) {
            fail_stops--;
            g_dbus_method_invocation_return_dbus_error(invocation, "org.bluez.Error.InProgress", "Operation already in progress");
            return;
        }
        g_dbus_method_invocation_return_value(invocation, NULL);
    } else {
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownMethod", method);
    }
}

static void on_agent_manager(GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                             const char *method, GVariant *params, GDBusMethodInvocation *invocation, gpointer data)
{
    if (g_str_equal(method, "RegisterAgent") || g_str_equal(method, "RequestDefaultAgent"))
        g_dbus_method_invocation_return_value(invocation, NULL);
    else
        g_dbus_method_invocation_return_dbus_error(invocation, "org.freedesktop.DBus.Error.UnknownMethod", method);
}

static GVariant *adapter_property(GDBusConnection *bus, const char *sender, const char *path, const char *iface,
                                  const char *name, GError **error, gpointer data)
{
    if (g_str_equal(name, "Powered"))
        return g_variant_new_boolean(TRUE);
    if (g_str_equal(name, "Discovering"))
        return g_variant_new_boolean(refresh_toggle);
    g_set_error(error, G_DBUS_ERROR, G_DBUS_ERROR_UNKNOWN_PROPERTY, "unknown property");
    return NULL;
}

static GDBusInterfaceInfo *find_interface(GDBusNodeInfo *info, const char *name)
{
    for (guint i = 0; info->interfaces[i]; i++)
        if (g_str_equal(info->interfaces[i]->name, name))
            return info->interfaces[i];
    g_assert_not_reached();
}

static void on_name_acquired(GDBusConnection *bus, const char *name, gpointer data) { name_owned = TRUE; }

static void pump_for(gint64 microseconds)
{
    gint64 end = g_get_monotonic_time() + microseconds;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}

static gboolean wait_for_start_calls(int count, gint64 microseconds)
{
    gint64 end = g_get_monotonic_time() + microseconds;
    while (start_calls < count && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return start_calls >= count;
}

static gboolean wait_for_stop_calls(int count, gint64 microseconds)
{
    gint64 end = g_get_monotonic_time() + microseconds;
    while (stop_calls < count && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return stop_calls >= count;
}

static gboolean wait_for_queue(GQueue *queue, guint count, gint64 microseconds)
{
    gint64 end = g_get_monotonic_time() + microseconds;
    while (g_queue_get_length(queue) < count && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return g_queue_get_length(queue) >= count;
}

static gboolean has_label(GtkWidget *widget, const char *text)
{
    if (GTK_IS_LABEL(widget) && g_str_equal(gtk_label_get_text(GTK_LABEL(widget)), text))
        return TRUE;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        if (has_label(child, text))
            return TRUE;
    return FALSE;
}

static gboolean wait_for_label(GtkWidget *page, const char *text, gint64 microseconds)
{
    gint64 end = g_get_monotonic_time() + microseconds;
    while (!has_label(page, text) && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return has_label(page, text);
}

static void emit_refresh_property(void)
{
    refresh_toggle = !refresh_toggle;
    GVariantBuilder changed, invalidated;
    g_variant_builder_init(&changed, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&changed, "{sv}", "Discovering", g_variant_new_boolean(refresh_toggle));
    g_variant_builder_init(&invalidated, G_VARIANT_TYPE("as"));
    g_autoptr(GError) error = NULL;
    g_dbus_connection_emit_signal(service_bus, NULL, active_adapter, "org.freedesktop.DBus.Properties", "PropertiesChanged",
        g_variant_new("(sa{sv}as)", "org.bluez.Adapter1", &changed, &invalidated), &error);
    g_assert_no_error(error);
}

static void set_active_adapter(const char *path)
{
    g_assert_false(g_str_equal(active_adapter, path));
    g_autoptr(GError) error = NULL;
    GVariantBuilder removed;
    g_variant_builder_init(&removed, G_VARIANT_TYPE("as"));
    g_variant_builder_add(&removed, "s", "org.bluez.Adapter1");
    g_dbus_connection_emit_signal(service_bus, NULL, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved",
        g_variant_new("(o@as)", active_adapter, g_variant_builder_end(&removed)), &error);
    g_assert_no_error(error);
    g_strlcpy(active_adapter, path, sizeof(active_adapter));
    GVariantBuilder ifaces;
    g_variant_builder_init(&ifaces, G_VARIANT_TYPE("a{sa{sv}}"));
    g_variant_builder_open(&ifaces, G_VARIANT_TYPE("{sa{sv}}"));
    g_variant_builder_add(&ifaces, "s", "org.bluez.Adapter1");
    g_variant_builder_open(&ifaces, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&ifaces, "{sv}", "Powered", g_variant_new_boolean(TRUE));
    g_variant_builder_close(&ifaces);
    g_variant_builder_close(&ifaces);
    g_dbus_connection_emit_signal(service_bus, NULL, "/", "org.freedesktop.DBus.ObjectManager", "InterfacesAdded",
        g_variant_new("(o@a{sa{sv}})", active_adapter, g_variant_builder_end(&ifaces)), &error);
    g_assert_no_error(error);
    pump_for(50 * G_TIME_SPAN_MILLISECOND);
}

static PendingCall *take_pending(GQueue *queue, guint index)
{
    g_assert_cmpuint(g_queue_get_length(queue), >, index);
    return g_queue_pop_nth(queue, index);
}

static void reply_pending_ok(GQueue *queue, guint index)
{
    PendingCall *call = take_pending(queue, index);
    g_dbus_method_invocation_return_value(call->invocation, NULL);
    g_free(call->path);
    g_free(call);
}

static void reply_pending_error(GQueue *queue, guint index, const char *name, const char *message)
{
    PendingCall *call = take_pending(queue, index);
    g_dbus_method_invocation_return_dbus_error(call->invocation, name, message);
    g_free(call->path);
    g_free(call);
}

static void reset_fixture(void)
{
    g_assert_cmpuint(g_queue_get_length(&pending_starts), ==, 0);
    g_assert_cmpuint(g_queue_get_length(&pending_stops), ==, 0);
    g_assert_cmpstr(active_adapter, ==, ADAPTER0_PATH);
    event_count = start_calls = stop_calls = 0;
    hold_start = hold_stop = announce_on_start = refresh_toggle = FALSE;
    fail_starts = fail_stops = 0;
    fail_start_error = "org.bluez.Error.NotReady";
    fail_start_message = "Resource Not Ready";
}

static GtkWidget *make_window(GtkWidget **page_out)
{
    GtkWidget *window = gtk_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 600, 500);
    GtkWidget *page = page_bluetooth_new();
    gtk_window_set_child(GTK_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    if (page_out)
        *page_out = page;
    return window;
}

static void destroy_window(GtkWidget *window)
{
    gtk_window_destroy(GTK_WINDOW(window));
    pump_for(200 * G_TIME_SPAN_MILLISECOND);
}

static void test_retries_not_ready_and_announces_device(void)
{
    reset_fixture();
    fail_starts = 1;
    announce_on_start = TRUE;
    GtkWidget *page = NULL;
    GtkWidget *window = make_window(&page);

    /* First StartDiscovery is rejected; the page retries and finds a device. */
    g_assert_true(wait_for_start_calls(1, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(start_calls, ==, 1);
    g_assert_true(wait_for_start_calls(2, 5 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(start_calls, ==, 2);
    g_assert_true(wait_for_label(page, "Test speaker", 3 * G_TIME_SPAN_SECOND));
    pump_for(1500 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint(start_calls, ==, 2);
    g_assert_cmpint(stop_calls, ==, 0);

    destroy_window(window);
    g_assert_true(wait_for_stop_calls(1, 2 * G_TIME_SPAN_SECOND));
    pump_for(100 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint(start_calls, ==, 2);
}

static void test_refresh_does_not_cancel_backoff(void)
{
    reset_fixture();
    fail_starts = 1;
    fail_start_error = "org.bluez.Error.InProgress";
    fail_start_message = "Operation already in progress";
    GtkWidget *window = make_window(NULL);

    g_assert_true(wait_for_start_calls(1, 3 * G_TIME_SPAN_SECOND));
    pump_for(50 * G_TIME_SPAN_MILLISECOND);
    gint64 failed_at = events[0].when;

    /* Property updates make the page refresh every 300 ms while it backs off. */
    for (int i = 0; i < 3; i++) {
        emit_refresh_property();
        pump_for(250 * G_TIME_SPAN_MILLISECOND);
    }
    g_assert_cmpint(start_calls, ==, 1);

    g_assert_true(wait_for_start_calls(2, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(start_calls, ==, 2);
    g_assert_cmpint(stop_calls, ==, 0);
    g_assert_cmpint(events[1].when - failed_at, >=, 900 * G_TIME_SPAN_MILLISECOND);
    pump_for(1500 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint(start_calls, ==, 2);

    destroy_window(window);
    g_assert_true(wait_for_stop_calls(1, 2 * G_TIME_SPAN_SECOND));
}

static void test_visibility_changes_with_pending_calls(void)
{
    reset_fixture();
    hold_start = hold_stop = TRUE;
    GtkWidget *window = make_window(NULL);
    g_assert_true(wait_for_queue(&pending_starts, 1, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(start_calls, ==, 1);
    g_assert_cmpint(stop_calls, ==, 0);

    /* Hide while StartDiscovery is pending: StopDiscovery is busy. */
    gtk_widget_set_visible(window, FALSE);
    g_assert_true(wait_for_queue(&pending_stops, 1, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(stop_calls, ==, 1);
    reply_pending_error(&pending_stops, 0, "org.bluez.Error.InProgress", "Operation already in progress");
    pump_for(50 * G_TIME_SPAN_MILLISECOND);

    /* Start succeeds while hidden: discovery must be stopped again. */
    reply_pending_ok(&pending_starts, 0);
    g_assert_true(wait_for_queue(&pending_stops, 1, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(stop_calls, ==, 2);
    reply_pending_error(&pending_stops, 0, "org.bluez.Error.InProgress", "Operation already in progress");
    pump_for(100 * G_TIME_SPAN_MILLISECOND);

    /* Showing again while discovery is active must not start a duplicate. */
    gtk_window_present(GTK_WINDOW(window));
    pump_for(600 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint(start_calls, ==, 1);
    g_assert_cmpint(stop_calls, ==, 2);
    g_assert_cmpuint(g_queue_get_length(&pending_starts), ==, 0);
    g_assert_cmpuint(g_queue_get_length(&pending_stops), ==, 0);

    /* Final hide still sends StopDiscovery for the active session. */
    gtk_widget_set_visible(window, FALSE);
    g_assert_true(wait_for_queue(&pending_stops, 1, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(stop_calls, ==, 3);
    g_assert_cmpstr(events[2].path, ==, ADAPTER0_PATH);
    reply_pending_ok(&pending_stops, 0);
    pump_for(1500 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint(start_calls, ==, 1);
    g_assert_cmpint(stop_calls, ==, 3);

    destroy_window(window);
}

static void test_obsolete_failure_after_adapter_change(void)
{
    reset_fixture();
    hold_start = hold_stop = TRUE;
    GtkWidget *window = make_window(NULL);
    g_assert_true(wait_for_queue(&pending_starts, 1, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(start_calls, ==, 1);
    g_assert_cmpstr(events[0].path, ==, ADAPTER0_PATH);

    /* Replace the adapter while its first StartDiscovery is still pending. */
    set_active_adapter(ADAPTER1_PATH);
    g_assert_true(wait_for_queue(&pending_starts, 2, 4 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(start_calls, ==, 2);
    g_assert_cmpstr(events[1].path, ==, ADAPTER1_PATH);

    reply_pending_ok(&pending_starts, 1);
    pump_for(100 * G_TIME_SPAN_MILLISECOND);
    reply_pending_error(&pending_starts, 0, "org.bluez.Error.NotReady", "Resource Not Ready");
    pump_for(1500 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint(start_calls, ==, 2);
    g_assert_cmpint(stop_calls, ==, 0);

    /* The successful scan on the new adapter is still active, so hide stops it. */
    gtk_widget_set_visible(window, FALSE);
    g_assert_true(wait_for_queue(&pending_stops, 1, 3 * G_TIME_SPAN_SECOND));
    g_assert_cmpint(stop_calls, ==, 1);
    g_assert_cmpstr(events[2].path, ==, ADAPTER1_PATH);
    reply_pending_ok(&pending_stops, 0);
    pump_for(100 * G_TIME_SPAN_MILLISECOND);
    destroy_window(window);

    set_active_adapter(ADAPTER0_PATH);
    pump_for(200 * G_TIME_SPAN_MILLISECOND);
    reset_fixture();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    const char *session = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    g_assert_nonnull(session);
    g_setenv("DBUS_SYSTEM_BUS_ADDRESS", session, TRUE);
    adw_init();

    g_autoptr(GError) error = NULL;
    service_bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(service_bus);

    GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(bluez_xml, &error);
    g_assert_no_error(error);
    static const GDBusInterfaceVTable om_vtable = { .method_call = on_object_manager };
    static const GDBusInterfaceVTable adapter_vtable = { .method_call = on_adapter, .get_property = adapter_property };
    static const GDBusInterfaceVTable agent_vtable = { .method_call = on_agent_manager };
    guint om_id = g_dbus_connection_register_object(service_bus, "/", find_interface(info, "org.freedesktop.DBus.ObjectManager"),
                                                    &om_vtable, NULL, NULL, &error);
    g_assert_no_error(error);
    guint adapter0_id = g_dbus_connection_register_object(service_bus, ADAPTER0_PATH, find_interface(info, "org.bluez.Adapter1"),
                                                         &adapter_vtable, NULL, NULL, &error);
    g_assert_no_error(error);
    guint adapter1_id = g_dbus_connection_register_object(service_bus, ADAPTER1_PATH, find_interface(info, "org.bluez.Adapter1"),
                                                         &adapter_vtable, NULL, NULL, &error);
    g_assert_no_error(error);
    guint agent_id = g_dbus_connection_register_object(service_bus, "/org/bluez", find_interface(info, "org.bluez.AgentManager1"),
                                                       &agent_vtable, NULL, NULL, &error);
    g_assert_no_error(error);
    guint owner = g_bus_own_name_on_connection(service_bus, "org.bluez", G_BUS_NAME_OWNER_FLAGS_NONE, on_name_acquired, NULL, NULL, NULL);
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!name_owned && g_get_monotonic_time() < deadline) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    g_assert_true(name_owned);

    test_retries_not_ready_and_announces_device();
    test_refresh_does_not_cancel_backoff();
    test_visibility_changes_with_pending_calls();
    test_obsolete_failure_after_adapter_change();

    g_bus_unown_name(owner);
    g_dbus_connection_unregister_object(service_bus, om_id);
    g_dbus_connection_unregister_object(service_bus, adapter0_id);
    g_dbus_connection_unregister_object(service_bus, adapter1_id);
    g_dbus_connection_unregister_object(service_bus, agent_id);
    g_clear_object(&service_bus);
    g_dbus_node_info_unref(info);
    return 0;
}
