/* Bounded bookmark queries and batched Library/start-page rows with a large DB. */
#include "browser.h"
#include <glib/gstdio.h>
#include <sqlite3.h>
#include <stdarg.h>

#define BOOKMARK_COUNT 10000
#define LIBRARY_ROWS STORE_BOOKMARK_LIMIT
#define START_ROWS 12

static AdwApplication *app;
static gint wrapped_limit = -1;

GtkApplication *browser_app(void) { return GTK_APPLICATION(app); }

WebKitNetworkSession *browser_session(gboolean private) { (void)private; return NULL; }
WebKitWebContext *browser_context(void) { return NULL; }
WebKitSettings *browser_settings(void) { return NULL; }
WebKitUserContentFilter *browser_filter(void) { return NULL; }
void session_changed(void) {}
BrowserTab *browser_window_open(BrowserWindow *window, const char *uri, gboolean select)
{
    (void)window;
    (void)uri;
    (void)select;
    return NULL;
}
char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    (void)iface;
    (void)prop;
    return g_strdup(fallback);
}
gboolean andesite_system_available(void) { return FALSE; }
void andesite_label(gpointer widget, const char *text) { (void)widget; (void)text; }
void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list args;
    va_start(args, format);
    va_end(args);
}

/* Capture the limit chosen by the start page without hiding the real query. */
extern GPtrArray *__real_store_bookmarks(const char *text, int limit);
GPtrArray *__wrap_store_bookmarks(const char *text, int limit)
{
    wrapped_limit = limit;
    return __real_store_bookmarks(text, limit);
}

static void seed_bookmarks(void)
{
    store_init();
    g_autofree char *dir = g_build_filename(g_get_user_data_dir(), "andesite-browser", NULL);
    g_autofree char *path = g_build_filename(dir, "history.db", NULL);
    sqlite3 *conn = NULL;
    g_assert_cmpint(sqlite3_open(path, &conn), ==, SQLITE_OK);
    g_assert_cmpint(sqlite3_exec(conn, "BEGIN", NULL, NULL, NULL), ==, SQLITE_OK);
    sqlite3_stmt *s = NULL;
    g_assert_cmpint(sqlite3_prepare_v2(conn, "INSERT OR REPLACE INTO bookmarks VALUES(?1, ?2, ?3)",
                                       -1, &s, NULL), ==, SQLITE_OK);
    for (guint i = 0; i < BOOKMARK_COUNT; i++) {
        g_autofree char *uri = g_strdup_printf("https://example.org/page-%05u", i);
        g_autofree char *title = g_strdup_printf("Title %05u example", i);
        sqlite3_bind_text(s, 1, uri, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(s, 2, title, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(s, 3, 1700000000 + i);
        g_assert_cmpint(sqlite3_step(s), ==, SQLITE_DONE);
        sqlite3_reset(s);
        sqlite3_clear_bindings(s);
    }
    sqlite3_finalize(s);
    g_assert_cmpint(sqlite3_exec(conn, "COMMIT", NULL, NULL, NULL), ==, SQLITE_OK);
    sqlite3_close(conn);
}

typedef struct {
    GMainLoop *loop;
    GPtrArray *items;
} BookmarkWait;

static void on_bookmarks_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    (void)source;
    BookmarkWait *wait = data;
    g_autoptr(GError) error = NULL;
    wait->items = store_bookmarks_finish(result, &error);
    g_main_loop_quit(wait->loop);
}

static void test_bookmark_limits(void)
{
    seed_bookmarks();

    g_autoptr(GPtrArray) first = store_bookmarks("", START_ROWS);
    g_assert_cmpuint(first->len, ==, START_ROWS);
    g_assert_cmpstr(((Entry *)first->pdata[0])->title, ==, "Title 00000 example");
    g_assert_cmpstr(((Entry *)first->pdata[START_ROWS - 1])->title, ==, "Title 00011 example");

    g_autoptr(GPtrArray) many = store_bookmarks("", LIBRARY_ROWS);
    g_assert_cmpuint(many->len, ==, LIBRARY_ROWS);
    g_assert_cmpstr(((Entry *)many->pdata[LIBRARY_ROWS - 1])->title, ==, "Title 00399 example");

    g_autoptr(GPtrArray) none = store_bookmarks("", 0);
    g_assert_cmpuint(none->len, ==, 0);
    g_autoptr(GPtrArray) negative = store_bookmarks("", -1);
    g_assert_cmpuint(negative->len, ==, 0);

    g_autoptr(GPtrArray) search = store_bookmarks("09999", LIBRARY_ROWS);
    g_assert_cmpuint(search->len, ==, 1);
    g_assert_cmpstr(((Entry *)search->pdata[0])->uri, ==, "https://example.org/page-09999");

    BookmarkWait wait = { .loop = g_main_loop_new(NULL, FALSE) };
    store_bookmarks_async("", NULL, on_bookmarks_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_nonnull(wait.items);
    g_assert_cmpuint(wait.items->len, ==, STORE_BOOKMARK_LIMIT);
    g_clear_pointer(&wait.items, g_ptr_array_unref);
    g_main_loop_unref(wait.loop);
    store_close();
}

static GtkWidget *find_list(GtkWidget *widget, const char *css_class)
{
    if (GTK_IS_LIST_BOX(widget) && gtk_widget_has_css_class(widget, css_class))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_list(child, css_class);
        if (found)
            return found;
    }
    return NULL;
}

static GtkWidget *find_flow_box(GtkWidget *widget)
{
    if (GTK_IS_FLOW_BOX(widget))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_flow_box(child);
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

static GtkWidget *new_window(void)
{
    GtkWidget *window = GTK_WIDGET(adw_application_window_new(GTK_APPLICATION(app)));
    gtk_window_set_default_size(GTK_WINDOW(window), 700, 600);
    gtk_window_present(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
    return window;
}

static void test_library_bounded_batches(void)
{
    seed_bookmarks();
    GtkWidget *window = new_window();
    library_show((BrowserWindow *)window, "bookmarks");
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    g_assert_nonnull(dialog);
    GtkWidget *list = find_list(GTK_WIDGET(dialog), "boxed-list");
    g_assert_nonnull(list);

    gint64 deadline = g_get_monotonic_time() + 15 * G_TIME_SPAN_SECOND;
    while (count_rows(list) == 0 && g_get_monotonic_time() < deadline) {
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(1000);
    }
    guint rows = count_rows(list);
    g_assert_cmpuint(rows, >, 0);
    g_assert_cmpuint(rows, <, LIBRARY_ROWS);

    guint last = rows, batches = 1;
    double slowest_ms = 0;
    while (rows < LIBRARY_ROWS && g_get_monotonic_time() < deadline) {
        gint64 start = g_get_monotonic_time();
        gboolean ran = g_main_context_iteration(NULL, FALSE);
        double elapsed_ms = (g_get_monotonic_time() - start) / 1000.0;
        if (!ran) {
            g_usleep(1000);
            continue;
        }
        if (elapsed_ms > slowest_ms)
            slowest_ms = elapsed_ms;
        rows = count_rows(list);
        if (rows > last) {
            batches++;
            last = rows;
        }
    }
    g_print("library: %u rows in %u batches, slowest turn %.1f ms\n", rows, batches, slowest_ms);
    g_assert_cmpuint(rows, ==, LIBRARY_ROWS);
    g_assert_cmpuint(batches, >, 1);
    g_assert_cmpfloat(slowest_ms, <, 500.0);

    /* The 10k database never turns into more than the bounded list. */
    gint64 settle = g_get_monotonic_time() + 300 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < settle)
        g_main_context_iteration(NULL, FALSE);
    g_assert_cmpuint(count_rows(list), ==, LIBRARY_ROWS);

    gtk_window_destroy(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
    store_close();
}

static void test_close_library_while_rows_pending(void)
{
    seed_bookmarks();
    GtkWidget *window = new_window();
    library_show((BrowserWindow *)window, "bookmarks");
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(window));
    g_assert_nonnull(dialog);
    GtkWidget *list = find_list(GTK_WIDGET(dialog), "boxed-list");
    g_assert_nonnull(list);

    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while ((count_rows(list) == 0 || count_rows(list) == LIBRARY_ROWS) &&
           g_get_monotonic_time() < deadline) {
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(1000);
    }
    g_assert_cmpuint(count_rows(list), >, 0);
    g_assert_cmpuint(count_rows(list), <, LIBRARY_ROWS);

    gtk_window_destroy(GTK_WINDOW(window));
    gint64 end = g_get_monotonic_time() + 300 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < end)
        g_main_context_iteration(NULL, FALSE);
    store_close();
}

static void test_start_page_limit(void)
{
    seed_bookmarks();
    wrapped_limit = -1;
    BrowserTab *tab = browser_tab_new(FALSE, NULL);
    g_object_ref_sink(tab);
    gint64 start = g_get_monotonic_time();
    browser_tab_open(tab, "");
    double elapsed_ms = (g_get_monotonic_time() - start) / 1000.0;
    GtkWidget *flow = find_flow_box(GTK_WIDGET(tab));
    g_assert_nonnull(flow);
    guint buttons = 0;
    for (GtkWidget *child = gtk_widget_get_first_child(flow); child; child = gtk_widget_get_next_sibling(child))
        buttons++;
    g_print("start page: %u buttons in %.2f ms\n", buttons, elapsed_ms);
    g_assert_cmpint(wrapped_limit, ==, START_ROWS);
    g_assert_cmpuint(buttons, ==, START_ROWS);
    GtkFlowBoxChild *first = gtk_flow_box_get_child_at_index(GTK_FLOW_BOX(flow), 0);
    g_assert_nonnull(first);
    g_assert_cmpstr(g_object_get_data(G_OBJECT(gtk_flow_box_child_get_child(first)), "uri"), ==,
                    "https://example.org/page-00000");
    g_object_unref(tab);
    store_close();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    adw_init();
    app = adw_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    g_test_add_func("/browser/bookmark-limits", test_bookmark_limits);
    g_test_add_func("/library/bounded-batches", test_library_bounded_batches);
    g_test_add_func("/library/close-while-pending", test_close_library_while_rows_pending);
    g_test_add_func("/browser/start-page-limit", test_start_page_limit);
    int result = g_test_run();
    g_object_unref(app);
    return result;
}
