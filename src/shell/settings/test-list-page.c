/* Settings keeps visited pages in a GtkStack. Exercise the real Network
 * page, including a group which is hidden until a device is found. Only
 * the system-service boundary is replaced; no Wi-Fi or devices are touched. */
#include "settings.h"
#include <time.h>

typedef struct {
    GWeakRef owner;
    AndesiteSignalFunc fn;
} Signal;

static Signal wifi, devices;
static GQueue pending = G_QUEUE_INIT;
static guint requests, replied;

gboolean fixture_available(void) { return TRUE; }

void fixture_watch(const char *iface, gpointer owner, AndesiteFunc fn, gpointer data)
{
    fn(data);
}

void fixture_signal(const char *iface, const char *name, gpointer owner, AndesiteSignalFunc fn, gpointer data)
{
    g_assert_cmpstr(iface, ==, "Network");
    g_assert_true(owner == data);
    g_assert_true(g_str_equal(name, "WifiChanged") || g_str_equal(name, "DevicesChanged"));
    Signal *s = g_str_equal(name, "WifiChanged") ? &wifi : &devices;
    g_weak_ref_set(&s->owner, owner);
    s->fn = fn;
}

gboolean fixture_bool(const char *iface, const char *prop, gboolean fallback)
{
    return g_str_equal(prop, "HasWifi") || g_str_equal(prop, "WifiEnabled") || fallback;
}

char *fixture_string(const char *iface, const char *prop, const char *fallback) { return g_strdup(fallback); }
gint64 fixture_int(const char *iface, const char *prop, gint64 fallback) { return fallback; }

void fixture_call(const char *iface, const char *method, GVariant *params, const char *reason,
                  GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    g_assert_cmpstr(iface, ==, "Network");
    g_assert_true(g_str_equal(method, "ListWifi") || g_str_equal(method, "ListDevices"));
    GTask *task = g_task_new(NULL, cancel, callback, data);
    /* Simulate a service that may still deliver a successful, superseded
     * reply after cancellation. The list owner must discard it itself. */
    g_task_set_check_cancellable(task, FALSE);
    g_task_set_task_data(task, g_strdup(method), g_free);
    g_queue_push_tail(&pending, task);
    requests++;
}

static void drain(void) { while (g_main_context_iteration(NULL, FALSE)); }

static void change(Signal *s)
{
    g_autoptr(GtkWidget) owner = g_weak_ref_get(&s->owner);
    if (owner)
        s->fn(NULL, owner);
}

static void respond(guint networks, const char *name, gboolean has_device)
{
    while (!g_queue_is_empty(&pending)) {
        g_autoptr(GTask) task = g_queue_pop_head(&pending);
        GVariantBuilder a;
        g_variant_builder_init(&a, G_VARIANT_TYPE("aa{sv}"));
        gboolean supply_wifi = g_str_equal(g_task_get_task_data(task), "ListWifi");
        for (guint i = 0; i < (supply_wifi ? networks : (guint)has_device); i++) {
            g_variant_builder_open(&a, G_VARIANT_TYPE_VARDICT);
            if (supply_wifi) {
                g_autofree char *ssid = g_strdup_printf("%s %u", name, i);
                g_variant_builder_add(&a, "{sv}", "ssid", g_variant_new_string(ssid));
                g_variant_builder_add(&a, "{sv}", "security", g_variant_new_string("open"));
            } else {
                g_variant_builder_add(&a, "{sv}", "name", g_variant_new_string("fixture0"));
                g_variant_builder_add(&a, "{sv}", "type", g_variant_new_string("ethernet"));
            }
            g_variant_builder_close(&a);
        }
        GVariant *reply = g_variant_ref_sink(g_variant_new("(aa{sv})", &a));
        g_task_return_pointer(task, reply, (GDestroyNotify)g_variant_unref);
        replied++;
    }
    drain();
}

static guint nrows(Signal *s)
{
    g_autoptr(GtkWidget) owner = g_weak_ref_get(&s->owner);
    GPtrArray *rows = g_object_get_data(G_OBJECT(owner), "rows");
    return rows ? rows->len : 0;
}

static void assert_first_wifi(const char *name)
{
    g_autoptr(GtkWidget) owner = g_weak_ref_get(&wifi.owner);
    GPtrArray *rows = g_object_get_data(G_OBJECT(owner), "rows");
    g_assert_nonnull(rows);
    g_assert_cmpuint(rows->len, >, 0);
    g_assert_cmpstr(adw_preferences_row_get_title(rows->pdata[0]), ==, name);
}

static void reset(void)
{
    g_assert_true(g_queue_is_empty(&pending));
    requests = replied = 0;
}

static void test_cached_page(void)
{
    reset();
    GtkWidget *window = gtk_window_new(), *stack = gtk_stack_new();
    gtk_window_set_child(GTK_WINDOW(window), stack);
    gtk_stack_add_named(GTK_STACK(stack), gtk_label_new("Other page"), "other");
    GtkWidget *page = page_network_new();
    gtk_stack_add_named(GTK_STACK(stack), page, "network");
    gtk_window_present(GTK_WINDOW(window));
    drain();
    /* Construction and deltas arriving before the first visit need one
     * read of each list, not a read for every invisible change. */
    change(&wifi);
    g_assert_cmpuint(requests, ==, 0);
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "network");
    drain();
    g_assert_true(gtk_widget_get_mapped(page));
    g_assert_cmpuint(requests, ==, 2);
    respond(2, "initial", FALSE);
    assert_first_wifi("initial 0");
    g_assert_cmpuint(nrows(&devices), ==, 0);

    change(&wifi);
    GTask *delayed = g_queue_pop_head(&pending);
    g_assert_nonnull(delayed);
    change(&wifi);
    respond(2, "current", FALSE);
    g_assert_true(g_cancellable_is_cancelled(g_task_get_cancellable(delayed)));
    g_queue_push_tail(&pending, delayed);
    respond(2, "preceding", FALSE);
    assert_first_wifi("current 0");

    change(&wifi);
    GTask *task = g_queue_peek_tail(&pending);
    g_autoptr(GCancellable) in_flight = g_object_ref(g_task_get_cancellable(task));
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "other");
    drain();
    g_assert_nonnull(gtk_widget_get_root(page));
    g_assert_false(gtk_widget_get_mapped(page));
    g_assert_true(g_cancellable_is_cancelled(in_flight));
    respond(2, "obsolete", TRUE);
    assert_first_wifi("current 0");
    guint before = requests;
    for (int i = 0; i < 8; i++) {
        change(&wifi);
        change(&devices);
        respond(2, "hidden", TRUE);
    }
    g_assert_cmpuint(requests, ==, before);
    assert_first_wifi("current 0");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "network");
    drain();
    g_assert_cmpuint(requests, ==, before + 2);
    respond(3, "fresh", TRUE);
    assert_first_wifi("fresh 0");
    g_assert_cmpuint(nrows(&wifi), ==, 3);
    g_assert_cmpuint(nrows(&devices), ==, 1); /* Started out hidden. */

    before = requests;
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "other");
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "network");
    drain();
    g_assert_cmpuint(requests, ==, before);
    g_assert_cmpuint(replied, ==, requests);
    gtk_window_destroy(GTK_WINDOW(window));
    drain();
}

static void test_retained_close(void)
{
    reset();
    GtkWidget *window = gtk_window_new(), *page = page_network_new();
    gtk_window_set_child(GTK_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    drain();
    g_assert_cmpuint(requests, ==, 2);
    GTask *task = g_queue_peek_head(&pending);
    g_autoptr(GCancellable) in_flight = g_object_ref(g_task_get_cancellable(task));
    /* Other running callbacks may retain both the parent and page. */
    g_object_ref(window);
    g_object_ref(page);
    gtk_window_destroy(GTK_WINDOW(window));
    drain();
    g_assert_true(g_cancellable_is_cancelled(in_flight));
    change(&wifi);
    change(&devices);
    respond(3, "closed", TRUE);
    g_assert_cmpuint(requests, ==, 2);
    g_assert_cmpuint(nrows(&wifi), ==, 0);
    g_assert_cmpuint(nrows(&devices), ==, 0);
    g_object_unref(page);
    g_object_unref(window);
    drain();
}

/* Users supplies a page as the load owner; embedders may use a group
 * directly. Both must detach without retaining the widget and must retry
 * an interrupted read even if no newer change arrives while detached. */
static void count_fill(GtkWidget *owner, GVariant *list)
{
    guint n = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(owner), "test-fills"));
    g_object_set_data(G_OBJECT(owner), "test-fills", GUINT_TO_POINTER(n + 1));
    g_assert_cmpuint(g_variant_n_children(list), ==, 1);
}

static void test_detach(void)
{
    for (int type = 0; type < 2; type++) {
        reset();
        GtkWidget *window = gtk_window_new();
        GtkWidget *owner = type ? GTK_WIDGET(adw_preferences_page_new()) : GTK_WIDGET(adw_preferences_group_new());
        g_object_ref_sink(owner);
        GWeakRef weak;
        g_weak_ref_init(&weak, owner);
        gtk_window_set_child(GTK_WINDOW(window), owner);
        gtk_window_present(GTK_WINDOW(window));
        drain();
        load_list(owner, "Network", "ListWifi", count_fill);
        g_assert_cmpuint(requests, ==, 1);
        gtk_window_set_child(GTK_WINDOW(window), NULL);
        drain();
        GTask *old = g_queue_peek_head(&pending);
        g_assert_true(g_cancellable_is_cancelled(g_task_get_cancellable(old)));
        respond(1, "detached", FALSE);
        g_assert_null(g_object_get_data(G_OBJECT(owner), "test-fills"));
        gtk_window_set_child(GTK_WINDOW(window), owner);
        drain();
        g_assert_cmpuint(requests, ==, 2);
        respond(1, "attached", FALSE);
        g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(owner), "test-fills")), ==, 1);
        load_list(owner, "Network", "ListWifi", count_fill);
        g_object_unref(owner);
        gtk_window_destroy(GTK_WINDOW(window));
        drain();
        g_assert_null(g_weak_ref_get(&weak));
        g_weak_ref_clear(&weak);
        respond(1, "freed", FALSE);
    }
}

/* Optional repeatable workload: run the test binary with -m perf -p
 * /settings/list-page/hidden-work; do not assert on host-dependent times. */
static gboolean end_quiet(gpointer loop)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static gint64 thread_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return ts.tv_sec * G_GINT64_CONSTANT(1000000) + ts.tv_nsec / 1000;
}

static void measure_hidden_work(void)
{
    reset();
    GtkWidget *window = gtk_window_new(), *stack = gtk_stack_new();
    gtk_window_set_child(GTK_WINDOW(window), stack);
    GtkWidget *page = page_network_new();
    gtk_stack_add_named(GTK_STACK(stack), page, "network");
    gtk_stack_add_named(GTK_STACK(stack), gtk_label_new("Other page"), "other");
    gtk_window_present(GTK_WINDOW(window));
    drain();
    respond(64, "initial", TRUE);
    assert_first_wifi("initial 0");
    g_assert_cmpuint(nrows(&wifi), ==, 64);
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "other");
    drain();
    g_assert_false(gtk_widget_get_mapped(page));
    gint64 wall = g_get_monotonic_time(), cpu = thread_us(), longest = 0;
    guint before = requests;
    for (guint i = 0; i < 8; i++) {
        gint64 tick = g_get_monotonic_time();
        change(&wifi);
        change(&devices);
        respond(64, "latest", TRUE);
        longest = MAX(longest, g_get_monotonic_time() - tick);
    }
    gint64 hidden_cpu = thread_us() - cpu, hidden_wall = g_get_monotonic_time() - wall;
    guint hidden = requests - before;
    g_assert_nonnull(gtk_widget_get_root(page));
    cpu = thread_us();
    wall = g_get_monotonic_time();
    before = requests;
    gtk_stack_set_visible_child_name(GTK_STACK(stack), "network");
    drain();
    respond(64, "latest", TRUE);
    gint64 show_cpu = thread_us() - cpu, show_wall = g_get_monotonic_time() - wall;
    assert_first_wifi("latest 0");
    g_assert_cmpuint(nrows(&wifi), ==, 64);
    g_assert_cmpuint(nrows(&devices), ==, 1);
    g_test_message("METRIC hidden_requests=%u catchup_requests=%u hidden_cpu_us=%" G_GINT64_FORMAT
            " hidden_wall_us=%" G_GINT64_FORMAT " max_batch_us=%" G_GINT64_FORMAT
            " catchup_cpu_us=%" G_GINT64_FORMAT " catchup_wall_us=%" G_GINT64_FORMAT,
            hidden, requests - before, hidden_cpu, hidden_wall, longest, show_cpu, show_wall);
    guint after = requests;
    /* Leave the ordinary event loop running without polling or input. */
    g_autoptr(GMainLoop) quiet = g_main_loop_new(NULL, FALSE);
    cpu = thread_us();
    g_timeout_add(2000, end_quiet, quiet);
    g_main_loop_run(quiet);
    g_test_message("quiet 2s: extra requests=%u main-thread CPU=%" G_GINT64_FORMAT " us",
                   requests - after, thread_us() - cpu);
    g_assert_cmpuint(requests, ==, after);
    gtk_window_destroy(GTK_WINDOW(window));
    drain();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_weak_ref_init(&wifi.owner, NULL);
    g_weak_ref_init(&devices.owner, NULL);
    g_test_add_func("/settings/list-page/cached", test_cached_page);
    g_test_add_func("/settings/list-page/retained-close", test_retained_close);
    g_test_add_func("/settings/list-page/detach-reattach", test_detach);
    if (g_test_perf())
        g_test_add_func("/settings/list-page/hidden-work", measure_hidden_work);
    int status = g_test_run();
    g_weak_ref_clear(&wifi.owner);
    g_weak_ref_clear(&devices.owner);
    return status;
}
