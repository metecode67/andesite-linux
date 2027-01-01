/* Real GTK page and discovery transitions, with local unconnected D-Bus
 * proxies and a delayed in-process service. No system bus or adapter. */
#include "settings.h"
#include <time.h>

static void fixture_call(GDBusProxy *, const gchar *, GVariant *, GDBusCallFlags, gint, GCancellable *, GAsyncReadyCallback, gpointer);
static GVariant *fixture_finish(GDBusProxy *, GAsyncResult *, GError **);
static GList *fixture_objects(GDBusObjectManager *);
static GDBusInterface *fixture_interface(GDBusObject *, const gchar *);
static void fixture_manager(GBusType, GDBusObjectManagerClientFlags, const gchar *, const gchar *, GDBusProxyTypeFunc, gpointer, GDestroyNotify, GCancellable *, GAsyncReadyCallback, gpointer);
#define g_dbus_proxy_call fixture_call
#define g_dbus_proxy_call_finish fixture_finish
#define g_dbus_object_manager_get_objects fixture_objects
#define g_dbus_object_get_interface fixture_interface
#define g_dbus_object_manager_client_new_for_bus fixture_manager
#include "page-bluetooth.c"

static GPtrArray *objects;
static GQueue pending = G_QUEUE_INIT;
static guint starts, stops, snapshots;

static void fixture_manager(GBusType bus, GDBusObjectManagerClientFlags flags, const gchar *name,
                            const gchar *path, GDBusProxyTypeFunc fn, gpointer p, GDestroyNotify free_fn,
                            GCancellable *cancel, GAsyncReadyCallback ready, gpointer data)
{
    /* The fixture supplies its own object manager snapshot after creating
     * the page. Release the reference normally passed to on_manager. */
    g_object_unref(data);
}
static void fixture_call(GDBusProxy *proxy, const gchar *method, GVariant *params, GDBusCallFlags flags,
                         gint timeout, GCancellable *cancel, GAsyncReadyCallback ready, gpointer data)
{
    g_assert_true(g_str_equal(method, "StartDiscovery") || g_str_equal(method, "StopDiscovery"));
    g_assert_nonnull(ready);
    if (g_str_equal(method, "StartDiscovery"))
        starts++;
    else
        stops++;
    GTask *task = g_task_new(proxy, cancel, ready, data);
    g_task_set_task_data(task, g_strdup(method), g_free);
    g_queue_push_tail(&pending, task);
}
static GVariant *fixture_finish(GDBusProxy *proxy, GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
static GList *fixture_objects(GDBusObjectManager *manager)
{
    GList *list = NULL;
    snapshots++;
    for (guint i = 0; i < objects->len; i++)
        list = g_list_prepend(list, g_object_ref(objects->pdata[i]));
    return g_list_reverse(list);
}
static GDBusInterface *fixture_interface(GDBusObject *object, const gchar *name)
{
    GDBusInterface *iface = g_object_get_data(G_OBJECT(object), name);
    return iface ? g_object_ref(iface) : NULL;
}
static GDBusProxy *add_object(const char *path, const char *iface, const char *name)
{
    GDBusObjectSkeleton *obj = g_dbus_object_skeleton_new(path);
    GDBusProxy *proxy = g_object_new(G_TYPE_DBUS_PROXY, "g-name", BLUEZ, "g-object-path", path,
                                    "g-interface-name", iface, NULL);
    if (g_str_equal(iface, BLUEZ ".Adapter1"))
        g_dbus_proxy_set_cached_property(proxy, "Powered", g_variant_new_boolean(TRUE));
    else {
        g_dbus_proxy_set_cached_property(proxy, "Name", g_variant_new_string(name));
        g_dbus_proxy_set_cached_property(proxy, "Alias", g_variant_new_string(name));
    }
    g_object_set_data_full(G_OBJECT(obj), iface, proxy, g_object_unref);
    g_ptr_array_add(objects, obj);
    return proxy;
}
static void drain(void) { while (g_main_context_iteration(NULL, FALSE)); }
static gboolean quit(gpointer loop) { g_main_loop_quit(loop); return G_SOURCE_REMOVE; }
static void pump(guint ms)
{
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_timeout_add(ms, quit, loop);
    g_main_loop_run(loop);
    drain();
}
static void finish(guint i, const char *method, gboolean ok)
{
    g_autoptr(GTask) task = g_queue_pop_nth(&pending, i);
    g_assert_nonnull(task);
    g_assert_cmpstr(g_task_get_task_data(task), ==, method);
    if (ok)
        g_task_return_pointer(task, g_variant_ref_sink(g_variant_new("()")), (GDestroyNotify)g_variant_unref);
    else
        g_task_return_error(task, g_dbus_error_new_for_dbus_error("org.bluez.Error.NotReady", "Synthetic unavailable"));
    drain();
}
static guint rows(Bt *bt)
{
    GPtrArray *r = g_object_get_data(G_OBJECT(bt->found), "rows");
    return r ? r->len : 0;
}
static const char *title(Bt *bt)
{
    GPtrArray *r = g_object_get_data(G_OBJECT(bt->found), "rows");
    g_assert_true(r && r->len);
    return adw_preferences_row_get_title(r->pdata[0]);
}
typedef struct { GtkWidget *window, *stack, *page; Bt *bt; } Harness;
static Harness begin(void)
{
    g_assert_true(g_queue_is_empty(&pending));
    starts = stops = snapshots = 0;
    objects = g_ptr_array_new_with_free_func(g_object_unref);
    add_object("/org/bluez/hci0", BLUEZ ".Adapter1", NULL);
    add_object("/org/bluez/hci0/dev_fixture", BLUEZ ".Device1", "Initial speaker");
    Harness h = { .window = gtk_window_new(), .stack = gtk_stack_new(), .page = page_bluetooth_new() };
    h.bt = g_object_get_data(G_OBJECT(h.page), "bt");
    h.bt->manager = G_DBUS_OBJECT_MANAGER(g_dbus_object_manager_server_new("/"));
    gtk_window_set_child(GTK_WINDOW(h.window), h.stack);
    gtk_stack_add_named(GTK_STACK(h.stack), h.page, "bluetooth");
    gtk_stack_add_named(GTK_STACK(h.stack), gtk_label_new("Elsewhere"), "other");
    gtk_window_present(GTK_WINDOW(h.window));
    refresh(h.bt);
    pump(350);
    g_assert_cmpuint(starts, ==, 1);
    g_assert_cmpuint(rows(h.bt), ==, 1);
    return h;
}
static void end(Harness *h)
{
    gtk_window_destroy(GTK_WINDOW(h->window));
    drain();
    while (!g_queue_is_empty(&pending))
        finish(0, g_task_get_task_data(g_queue_peek_head(&pending)), TRUE);
    g_clear_pointer(&objects, g_ptr_array_unref);
    drain();
}
static void test_replaced_proxy(void)
{
    Harness h = begin();
    g_autoptr(GDBusProxy) old = g_object_ref(h.bt->adapter);
    /* A daemon can remove/re-add an adapter at the same path before the refresh. */
    g_ptr_array_remove_index(objects, 0);
    GDBusProxy *new = add_object("/org/bluez/hci0", BLUEZ ".Adapter1", NULL);
    refresh(h.bt);
    pump(350);
    g_assert_true(h.bt->adapter == new);
    g_assert_true(h.bt->adapter != old);
    g_assert_cmpuint(starts, ==, 2);
    finish(1, "StartDiscovery", TRUE); /* The replacement accepted discovery. */
    finish(0, "StartDiscovery", FALSE); /* The obsolete reply must not cancel it. */
    pump(1100);
    g_assert_cmpuint(starts, ==, 2);
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "other");
    drain();
    g_assert_cmpuint(stops, ==, 1);
    g_assert_true(g_task_get_source_object(g_queue_peek_head(&pending)) == new);
    finish(0, "StopDiscovery", TRUE);
    end(&h);
}
static void test_adapter_selection(void)
{
    Harness h = begin();
    finish(0, "StartDiscovery", TRUE);
    GDBusProxy *selected = h.bt->adapter;
    add_object("/org/bluez/hci1", BLUEZ ".Adapter1", NULL);
    /* The manager enumerates in a different order after an adapter is added. */
    gpointer second = g_ptr_array_steal_index(objects, objects->len - 1);
    g_ptr_array_insert(objects, 0, second);
    refresh(h.bt);
    pump(350);
    g_assert_true(h.bt->adapter == selected);
    g_assert_cmpuint(starts, ==, 1);
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "other");
    drain();
    g_assert_cmpuint(stops, ==, 1);
    g_assert_true(g_task_get_source_object(g_queue_peek_head(&pending)) == selected);
    finish(0, "StopDiscovery", TRUE);
    end(&h);
}

static void test_hidden_refresh(void)
{
    Harness h = begin();
    finish(0, "StartDiscovery", TRUE);
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "other");
    drain();
    finish(0, "StopDiscovery", TRUE);
    g_assert_false(gtk_widget_get_mapped(h.page));
    g_assert_nonnull(gtk_widget_get_root(h.page));
    GDBusProxy *device = g_object_get_data(objects->pdata[1], BLUEZ ".Device1");
    g_dbus_proxy_set_cached_property(device, "Alias", g_variant_new_string("Updated speaker"));
    refresh(h.bt);
    pump(350);
    g_assert_cmpstr(title(h.bt), ==, "Initial speaker");
    g_assert_cmpuint(starts, ==, 1);
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "bluetooth");
    pump(350);
    g_assert_cmpstr(title(h.bt), ==, "Updated speaker");
    g_assert_cmpuint(starts, ==, 2);
    finish(0, "StartDiscovery", TRUE);
    end(&h);
}
static void test_hidden_backoff(void)
{
    Harness h = begin();
    finish(0, "StartDiscovery", FALSE);
    refresh(h.bt);
    pump(350);
    g_assert_cmpuint(starts, ==, 1);
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "other");
    pump(1100);
    g_assert_cmpuint(starts, ==, 1);
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "bluetooth");
    pump(350);
    g_assert_cmpuint(starts, ==, 2);
    finish(0, "StartDiscovery", TRUE);
    end(&h);
}
/* Optional: -m perf -p /bluetooth-refresh/hidden-work. Feed the actual
 * coalesced refresh callback eight synthetic device snapshots. Measure
 * GTK-thread CPU including the single visible catch-up; timer wait is not
 * part of CPU cost and there are no real devices or radio calls. */
static gint64 thread_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return ts.tv_sec * G_GINT64_CONSTANT(1000000) + ts.tv_nsec / 1000;
}

static void measure_hidden_work(void)
{
    Harness h = begin();
    finish(0, "StartDiscovery", TRUE);
    for (guint i = 1; i < 64; i++) {
        g_autofree char *path = g_strdup_printf("/org/bluez/hci0/dev_fixture_%u", i);
        add_object(path, BLUEZ ".Device1", "Other fixture");
    }
    do_refresh(h.bt);
    g_assert_cmpuint(rows(h.bt), ==, 64);
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "other");
    drain();
    finish(0, "StopDiscovery", TRUE);
    GDBusProxy *device = g_object_get_data(objects->pdata[1], BLUEZ ".Device1");
    guint before = snapshots;
    gint64 start = thread_us();
    for (guint i = 0; i < 8; i++) {
        g_autofree char *name = g_strdup_printf("Snapshot %u", i);
        g_dbus_proxy_set_cached_property(device, "Alias", g_variant_new_string(name));
        do_refresh(h.bt);
        drain();
    }
    gint64 hidden = thread_us() - start;
    guint hidden_snapshots = snapshots - before;
    start = thread_us();
    gtk_stack_set_visible_child_name(GTK_STACK(h.stack), "bluetooth");
    pump(350);
    gint64 returning = thread_us() - start;
    g_assert_cmpstr(title(h.bt), ==, "Snapshot 7");
    g_assert_cmpuint(rows(h.bt), ==, 64);
    g_assert_cmpuint(starts, ==, 2);
    finish(0, "StartDiscovery", TRUE);
    g_test_message("METRIC hidden_snapshots=%u hidden_cpu_us=%" G_GINT64_FORMAT
                   " return_cpu_us=%" G_GINT64_FORMAT " total_cpu_us=%" G_GINT64_FORMAT,
                   hidden_snapshots, hidden, returning, hidden + returning);
    end(&h);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/bluetooth-refresh/same-path-replacement", test_replaced_proxy);
    g_test_add_func("/bluetooth-refresh/stable-adapter-selection", test_adapter_selection);
    g_test_add_func("/bluetooth-refresh/hidden-refresh", test_hidden_refresh);
    g_test_add_func("/bluetooth-refresh/hidden-backoff", test_hidden_backoff);
    if (g_test_perf())
        g_test_add_func("/bluetooth-refresh/hidden-work", measure_hidden_work);
    return g_test_run();
}
