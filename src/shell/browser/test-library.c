/* A long Library search appears in idle batches instead of freezing the window
 * while hundreds of rows are created, and closing it mid-load is safe. */
#include "browser.h"
#include <stdarg.h>

#define ENTRY_COUNT 400

static gboolean cancelled_task(GTask *task)
{
    if (!g_task_return_error_if_cancelled(task))
        return FALSE;
    g_object_unref(task);
    return TRUE;
}

void entry_free(Entry *e)
{
    g_free(e->uri);
    g_free(e->title);
    g_free(e);
}

static gboolean on_history_ready(gpointer data)
{
    GTask *task = data;
    if (cancelled_task(task))
        return G_SOURCE_REMOVE;
    GPtrArray *items = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
    for (guint i = 0; i < ENTRY_COUNT; i++) {
        Entry *e = g_new0(Entry, 1);
        e->uri = g_strdup_printf("https://example.org/page-%03u", i);
        e->title = g_strdup_printf("Page %03u", i);
        e->time = g_get_real_time() / G_USEC_PER_SEC - (gint64)i * 60;
        g_ptr_array_add(items, e);
    }
    g_task_return_pointer(task, items, (GDestroyNotify)g_ptr_array_unref);
    g_object_unref(task);
    return G_SOURCE_REMOVE;
}

static gboolean on_empty_ready(gpointer data)
{
    GTask *task = data;
    if (cancelled_task(task))
        return G_SOURCE_REMOVE;
    GPtrArray *items = g_ptr_array_new_with_free_func((GDestroyNotify)entry_free);
    g_task_return_pointer(task, items, (GDestroyNotify)g_ptr_array_unref);
    g_object_unref(task);
    return G_SOURCE_REMOVE;
}

void store_history_async(const char *text, int limit, GCancellable *cancellable,
                         GAsyncReadyCallback callback, gpointer data)
{
    (void)text;
    (void)limit;
    GTask *task = g_task_new(NULL, cancellable, callback, data);
    g_idle_add(on_history_ready, task);
}

GPtrArray *store_history_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

void store_bookmarks_async(const char *text, GCancellable *cancellable,
                           GAsyncReadyCallback callback, gpointer data)
{
    (void)text;
    GTask *task = g_task_new(NULL, cancellable, callback, data);
    g_idle_add(on_empty_ready, task);
}

GPtrArray *store_bookmarks_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

void store_forget_async(const char *uri, GCancellable *c, GAsyncReadyCallback cb, gpointer data)
{ (void)uri; (void)c; (void)cb; (void)data; }
gboolean store_forget_finish(GAsyncResult *result, GError **error)
{ (void)result; (void)error; return FALSE; }
void store_forget_since_async(gint64 since, GCancellable *c, GAsyncReadyCallback cb, gpointer data)
{ (void)since; (void)c; (void)cb; (void)data; }
gboolean store_forget_since_finish(GAsyncResult *result, GError **error)
{ (void)result; (void)error; return FALSE; }
void store_set_bookmark_async(const char *uri, const char *title, gboolean on,
                              GCancellable *c, GAsyncReadyCallback cb, gpointer data)
{ (void)uri; (void)title; (void)on; (void)c; (void)cb; (void)data; }
gboolean store_set_bookmark_finish(GAsyncResult *result, GError **error)
{ (void)result; (void)error; return FALSE; }

GtkApplication *browser_app(void) { return NULL; }
BrowserTab *browser_window_open(BrowserWindow *window, const char *uri, gboolean select)
{ (void)window; (void)uri; (void)select; return NULL; }
char *address_for_display(const char *uri) { return g_strdup(uri); }

static GtkWidget *find_history_list(GtkWidget *widget)
{
    if (GTK_IS_LIST_BOX(widget) && gtk_widget_has_css_class(widget, "navigation-sidebar"))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_history_list(child);
        if (found)
            return found;
    }
    return NULL;
}

static guint count_rows(GtkWidget *list)
{
    guint n = 0;
    for (GtkWidget *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row))
        if (ADW_IS_ACTION_ROW(row))
            n++;
    return n;
}

static GtkApplication *app;

static gboolean test_app_window(GtkWidget **window)
{
    *window = GTK_WIDGET(adw_application_window_new(app));
    gtk_window_set_default_size(GTK_WINDOW(*window), 700, 600);
    gtk_window_present(GTK_WINDOW(*window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
    return TRUE;
}

static void test_library_batches_long_history(void)
{
    GtkWidget *window;
    g_assert_true(test_app_window(&window));
    library_show((BrowserWindow *)window, "history");
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    g_assert_nonnull(dialog);
    GtkWidget *list = find_history_list(GTK_WIDGET(dialog));
    g_assert_nonnull(list);
    g_assert_cmpuint(count_rows(list), <, ENTRY_COUNT);

    guint rows = 0, last = 0, batches = 0;
    double slowest_ms = 0;
    gint64 start = g_get_monotonic_time(), deadline = start + 15 * G_TIME_SPAN_SECOND;
    while (rows < ENTRY_COUNT && g_get_monotonic_time() < deadline) {
        gint64 a = g_get_monotonic_time();
        gboolean ran = g_main_context_iteration(NULL, FALSE);
        double elapsed_ms = (g_get_monotonic_time() - a) / 1000.0;
        if (ran) {
            slowest_ms = MAX(slowest_ms, elapsed_ms);
            rows = count_rows(list);
            if (rows > last) {
                batches++;
                last = rows;
            }
        } else {
            g_usleep(1000);
        }
    }
    double fill_ms = (g_get_monotonic_time() - start) / 1000.0;
    g_print("library: %u rows filled in %.1f ms in %u batches, slowest turn %.1f ms\n",
            rows, fill_ms, batches, slowest_ms);
    g_assert_cmpuint(rows, ==, ENTRY_COUNT);
    g_assert_cmpuint(batches, >, 1);
    g_assert_cmpfloat(slowest_ms, <, 150.0);

    gtk_window_destroy(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

typedef struct { GtkWidget *list; guint count; gboolean ran; } RedrawProbe;

static gboolean at_redraw_priority(gpointer data)
{
    RedrawProbe *probe = data;
    probe->count = count_rows(probe->list);
    probe->ran = TRUE;
    return G_SOURCE_REMOVE;
}

static void test_batches_yield_to_redraw(void)
{
    GtkWidget *window;
    g_assert_true(test_app_window(&window));
    library_show((BrowserWindow *)window, "history");
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    g_assert_nonnull(dialog);
    RedrawProbe probe = { .list = find_history_list(GTK_WIDGET(dialog)) };
    g_assert_nonnull(probe.list);

    gint64 end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (count_rows(probe.list) == 0 && g_get_monotonic_time() < end)
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(1000);
    g_assert_cmpuint(count_rows(probe.list), >, 0);
    g_assert_cmpuint(count_rows(probe.list), <, ENTRY_COUNT);

    /* A ready redraw must get a turn while there are still rows to build.
     * Use its priority rather than depending on a particular screen refresh
     * rate or a fixture being slow enough for a physical frame to be due. */
    g_idle_add_full(GDK_PRIORITY_REDRAW, at_redraw_priority, &probe, NULL);
    while (!probe.ran && g_get_monotonic_time() < end)
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(1000);
    g_assert_true(probe.ran);
    g_assert_cmpuint(probe.count, >, 0);
    g_assert_cmpuint(probe.count, <, ENTRY_COUNT);
    gtk_window_destroy(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static void count_added_rows(GListModel *children, guint pos, guint removed, guint added, guint *total)
{
    for (guint i = 0; i < added; i++) {
        g_autoptr(GObject) child = g_list_model_get_item(children, pos + i);
        if (ADW_IS_ACTION_ROW(child))
            (*total)++;
    }
}

static gboolean drained(gpointer data)
{
    *(gboolean *)data = TRUE;
    return G_SOURCE_REMOVE;
}

static void test_close_while_rows_pending(gconstpointer retain)
{
    GtkWidget *window;
    g_assert_true(test_app_window(&window));
    library_show((BrowserWindow *)window, "history");
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    g_assert_nonnull(dialog);
    GtkWidget *list = find_history_list(GTK_WIDGET(dialog));
    g_assert_nonnull(list);

    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (count_rows(list) == 0 && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpuint(count_rows(list), >, 0);
    g_assert_cmpuint(count_rows(list), <, ENTRY_COUNT);

    /* A pending file open can hold the destroyed owner. Even then no more
     * rows should be built for its closed Library. */
    g_autoptr(GListModel) children = gtk_widget_observe_children(list);
    guint added_after_close = 0;
    g_signal_connect(children, "items-changed", G_CALLBACK(count_added_rows), &added_after_close);
    if (retain)
        g_object_ref(window);
    gtk_window_destroy(GTK_WINDOW(window));

    gboolean idle = FALSE;
    g_idle_add_full(G_PRIORITY_LOW, drained, &idle, NULL);
    while (!idle && g_get_monotonic_time() < deadline)
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(1000);
    g_assert_true(idle);
    g_assert_cmpuint(added_after_close, ==, 0);
    if (retain)
        g_object_unref(window);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    app = GTK_APPLICATION(adw_application_new(NULL, G_APPLICATION_NON_UNIQUE));
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    g_test_add_func("/library/long-history-batches", test_library_batches_long_history);
    g_test_add_func("/library/batches-yield-to-redraw", test_batches_yield_to_redraw);
    g_test_add_data_func("/library/close-while-pending", NULL, test_close_while_rows_pending);
    g_test_add_data_func("/library/retained-owner-closed", GINT_TO_POINTER(TRUE), test_close_while_rows_pending);
    int result = g_test_run();
    g_object_unref(app);
    return result;
}
