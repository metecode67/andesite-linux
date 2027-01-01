/* The system service client must not block the main loop, and a job must always finish. */
#include "andesite.h"
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

static const char host_xml[] =
    "<node>"
    " <interface name='org.andesite.System1.Host'>"
    "  <property name='Hostname' type='s' access='read'/>"
    "  <property name='OsName' type='s' access='read'/>"
    "  <property name='OsVersion' type='s' access='read'/>"
    "  <property name='Kernel' type='s' access='read'/>"
    "  <property name='Model' type='s' access='read'/>"
    "  <property name='Cpu' type='s' access='read'/>"
    "  <property name='Gpu' type='s' access='read'/>"
    "  <property name='MemoryTotal' type='t' access='read'/>"
    "  <property name='Firmware' type='s' access='read'/>"
    "  <property name='Live' type='b' access='read'/>"
    "  <method name='SetHostname'><arg name='hostname' type='s' direction='in'/></method>"
    " </interface>"
    "</node>";

typedef struct {
    int delay_ms;
    guint calls;
} Service;

static GVariant *service_get(GDBusConnection *conn, const char *sender, const char *path, const char *iface,
                             const char *prop, GError **error, gpointer data)
{
    Service *s = data;
    if (s->delay_ms > 0)
        g_usleep((gulong)s->delay_ms * 1000);
    if (strcmp(prop, "Live") == 0)
        return g_variant_ref_sink(g_variant_new_boolean(TRUE));
    if (strcmp(prop, "MemoryTotal") == 0)
        return g_variant_ref_sink(g_variant_new_uint64(4096));
    if (strcmp(prop, "Hostname") == 0)
        return g_variant_ref_sink(g_variant_new_string("slow-host"));
    return g_variant_ref_sink(g_variant_new_string("test"));
}

static void service_method(GDBusConnection *conn, const char *sender, const char *path, const char *iface,
                           const char *method, GVariant *params, GDBusMethodInvocation *inv, gpointer data)
{
    Service *s = data;
    if (strcmp(method, "SetHostname") == 0)
        s->calls++;
    g_dbus_method_invocation_return_value(inv, NULL);
}

static void name_acquired(GDBusConnection *conn, const char *name, gpointer data)
{
    g_print("ready\n");
    fflush(stdout);
}

static int run_service(const char *address, int delay_ms)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) conn = g_dbus_connection_new_for_address_sync(
        address, G_DBUS_CONNECTION_FLAGS_AUTHENTICATION_CLIENT | G_DBUS_CONNECTION_FLAGS_MESSAGE_BUS_CONNECTION,
        NULL, NULL, &error);
    if (!conn) {
        g_printerr("service connection: %s\n", error->message);
        return 1;
    }
    g_autoptr(GDBusNodeInfo) node = g_dbus_node_info_new_for_xml(host_xml, &error);
    if (!node) {
        g_printerr("service XML: %s\n", error->message);
        return 1;
    }
    static const GDBusInterfaceVTable vtable = { service_method, service_get, NULL, { 0 } };
    Service service = { .delay_ms = delay_ms };
    if (!g_dbus_connection_register_object(conn, "/org/andesite/System1", node->interfaces[0], &vtable,
                                           &service, NULL, &error)) {
        g_printerr("service object: %s\n", error->message);
        return 1;
    }
    g_bus_own_name_on_connection(conn, "org.andesite.System1", G_BUS_NAME_OWNER_FLAGS_NONE,
                                 name_acquired, NULL, NULL, NULL);
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_main_loop_run(loop);
    return 0;
}

/* --- Non-blocking proxy creation and queued calls -------------------------- */

typedef struct {
    gboolean live;
    char *hostname;
    int *destroyed;
} ReadyResult;

static gboolean saw_live, call_ok;
static char *call_error;
static gint64 last_tick, max_gap;
static GMainLoop *proxy_loop;
static int watch_calls, ready_calls, ready_destroyed;

static void watched(gpointer data)
{
    watch_calls++;
    g_autofree char *hostname = andesite_get_string("Host", "Hostname", "");
    if (andesite_get_bool("Host", "Live", FALSE) && g_str_equal(hostname, "slow-host"))
        saw_live = TRUE;
}

static void ready_now(gpointer data)
{
    ReadyResult *r = data;
    ready_calls++;
    r->live = andesite_get_bool("Host", "Live", FALSE);
    r->hostname = andesite_get_string("Host", "Hostname", "");
}

static void ready_freed(gpointer data)
{
    ReadyResult *r = data;
    (*r->destroyed)++;
    g_free(r->hostname);
    g_free(r);
}

static void called(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (error)
        call_error = g_strdup(error->message);
    call_ok = reply != NULL && error == NULL;
}

static gboolean proxy_tick(gpointer data)
{
    gint64 now = g_get_monotonic_time();
    if (now - last_tick > max_gap)
        max_gap = now - last_tick;
    last_tick = now;
    if (saw_live && call_ok && ready_calls > 0)
        g_main_loop_quit(proxy_loop);
    return G_SOURCE_CONTINUE;
}

static gboolean timed_out;

static gboolean timeout(gpointer data)
{
    timed_out = TRUE;
    g_main_loop_quit(data);
    return G_SOURCE_REMOVE;
}

static void nonblocking_proxy(gconstpointer data)
{
    if (!g_test_subprocess()) {
        g_test_trap_subprocess(NULL, 10 * G_USEC_PER_SEC, 0);
        g_test_trap_assert_passed();
        return;
    }

    g_autoptr(GTestDBus) bus = g_test_dbus_new(G_TEST_DBUS_NONE);
    g_test_dbus_up(bus);
    const char *address = g_test_dbus_get_bus_address(bus);
    g_setenv("DBUS_SYSTEM_BUS_ADDRESS", address, TRUE);

    g_autofree char *exe = g_file_read_link("/proc/self/exe", NULL);
    g_assert_nonnull(exe);
    g_autofree char *delay = g_strdup_printf("%d", 80);
    const char *argv[] = { exe, "--service", address, delay, NULL };
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE);
    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) service = g_subprocess_launcher_spawnv(launcher, argv, &error);
    g_assert_no_error(error);
    g_autoptr(GDataInputStream) out = g_data_input_stream_new(g_subprocess_get_stdout_pipe(service));
    g_autofree char *line = g_data_input_stream_read_line(out, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpstr(line, ==, "ready");

    /* The service delays every property, so creating the proxy would block for 800 ms. */
    gint64 started = g_get_monotonic_time();
    gboolean first_live = andesite_get_bool("Host", "Live", FALSE);
    gint64 elapsed = g_get_monotonic_time() - started;

    g_autoptr(GObject) lifetime = g_object_new(G_TYPE_OBJECT, NULL);
    proxy_loop = g_main_loop_new(NULL, FALSE);
    gint64 now = g_get_monotonic_time();
    last_tick = now;
    max_gap = 0;
    andesite_watch("Host", lifetime, watched, NULL);
    ReadyResult *ready = g_new0(ReadyResult, 1);
    ready->destroyed = &ready_destroyed;
    andesite_when_ready("Host", lifetime, ready_now, ready, ready_freed);
    andesite_call("Host", "SetHostname", g_variant_new("(s)", "new-name"), "test", NULL, called, NULL);
    guint tick_id = g_timeout_add(10, proxy_tick, NULL);
    guint timeout_id = g_timeout_add_seconds(5, timeout, proxy_loop);
    g_main_loop_run(proxy_loop);
    g_source_remove(tick_id);
    if (!timed_out)
        g_source_remove(timeout_id);
    g_clear_pointer(&proxy_loop, g_main_loop_unref);

    g_subprocess_force_exit(service);
    g_subprocess_wait(service, NULL, NULL);
    g_test_dbus_down(bus);

    g_assert_false(first_live);
    g_assert_cmpint(elapsed, <, 250 * 1000);
    g_assert_true(saw_live);
    g_assert_cmpint(watch_calls, ==, 2);
    g_assert_cmpint(ready_calls, ==, 1);
    g_assert_cmpint(ready_destroyed, ==, 1);
    g_assert_true(call_ok);
    g_assert_null(call_error);
    g_assert_cmpint(max_gap, <, 300 * 1000);

    /* Once the proxy is ready the callback runs at once and is freed at once. */
    int destroyed = 0;
    ReadyResult *r = g_new0(ReadyResult, 1);
    r->destroyed = &destroyed;
    andesite_when_ready("Host", lifetime, ready_now, r, ready_freed);
    g_assert_cmpint(ready_calls, ==, 2);
    g_assert_cmpint(destroyed, ==, 1);
}

/* --- Jobs finish even without a system bus --------------------------------- */

typedef struct {
    GMainLoop *loop;
    int *done;
    gboolean ok;
    gboolean is_finished;
    char *message;
} JobWait;

static void job_finished(AndesiteJob *job, gboolean ok, const char *message, gpointer data)
{
    JobWait *w = data;
    w->ok = ok;
    w->is_finished = andesite_job_is_finished(job);
    w->message = g_strdup(message);
    if (++*w->done == 2)
        g_main_loop_quit(w->loop);
}

static void job_without_bus(gconstpointer data)
{
    if (!g_test_subprocess()) {
        g_test_trap_subprocess(NULL, 5 * G_USEC_PER_SEC, 0);
        g_test_trap_assert_passed();
        return;
    }

    g_autofree char *dir = g_dir_make_tmp("andesite-system-test-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *address = g_strdup_printf("unix:path=%s/no-bus", dir);
    g_setenv("DBUS_SYSTEM_BUS_ADDRESS", address, TRUE);

    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    int done = 0;
    JobWait first = { .loop = loop, .done = &done }, second = { .loop = loop, .done = &done };
    g_autoptr(AndesiteJob) a = andesite_job_new("/org/andesite/System1/job/1");
    g_autoptr(AndesiteJob) b = andesite_job_new("not an object path");
    g_autoptr(GObject) lifetime = g_object_new(G_TYPE_OBJECT, NULL);
    int ready_destroyed_no_bus = 0;
    ReadyResult *r = g_new0(ReadyResult, 1);
    r->destroyed = &ready_destroyed_no_bus;
    andesite_when_ready("Host", lifetime, ready_now, r, ready_freed);
    g_signal_connect(a, "finished", G_CALLBACK(job_finished), &first);
    g_signal_connect(b, "finished", G_CALLBACK(job_finished), &second);
    guint timeout_id = g_timeout_add_seconds(2, timeout, loop);
    g_main_loop_run(loop);
    if (!timed_out)
        g_source_remove(timeout_id);

    g_assert_cmpint(done, ==, 2);
    g_assert_true(first.is_finished);
    g_assert_true(second.is_finished);
    g_assert_nonnull(first.message);
    g_assert_nonnull(second.message);
    g_assert_false(first.ok);
    g_assert_false(second.ok);
    g_assert_cmpint(ready_calls, ==, 1);
    g_assert_cmpint(ready_destroyed_no_bus, ==, 1);
    g_free(first.message);
    g_free(second.message);
    g_rmdir(dir);
}

int main(int argc, char **argv)
{
    if (argc == 4 && strcmp(argv[1], "--service") == 0)
        return run_service(argv[2], atoi(argv[3]));
    g_test_init(&argc, &argv, NULL);
    g_test_add_data_func("/system/nonblocking-proxy", NULL, nonblocking_proxy);
    g_test_add_data_func("/system/job-without-bus", NULL, job_without_bus);
    return g_test_run();
}
