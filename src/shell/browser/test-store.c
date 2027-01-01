/* Each test has its own data, configuration and state directories. */
#include "store.h"
#include <glib/gstdio.h>
#include <sqlite3.h>
#include <string.h>

static gboolean file_contains(const char *path, const char *needle)
{
    g_autofree char *data = NULL;
    gsize len = 0, n = strlen(needle);
    if (!g_file_get_contents(path, &data, &len, NULL) || len < n)
        return FALSE;
    for (gsize i = 0; i + n <= len; i++)
        if (!memcmp(data + i, needle, n))
            return TRUE;
    return FALSE;
}

static void test_site_permissions(void)
{
    store_init();
    const char *origin = "https://meet.example";
    const char *both[] = { "camera", "microphone", NULL };
    const char *camera[] = { "camera", NULL };
    const char *screen[] = { "screen", NULL };
    g_assert_cmpint(store_site_decision(origin, both), ==, SITE_ASK);
    store_set_site(origin, "camera", "allow");
    g_assert_cmpint(store_site_decision(origin, camera), ==, SITE_ALLOW);
    g_assert_cmpint(store_site_decision(origin, both), ==, SITE_ASK); /* microphone has not been allowed */
    store_set_site(origin, "microphone", "block");
    g_assert_cmpint(store_site_decision(origin, both), ==, SITE_BLOCK); /* a block wins over an allow */
    g_assert_cmpint(store_site_decision(origin, camera), ==, SITE_ALLOW);
    store_set_site(origin, "microphone", "allow");
    g_assert_cmpint(store_site_decision(origin, both), ==, SITE_ALLOW);
    store_set_site(origin, "screen", "allow");
    g_assert_cmpint(store_site_decision(origin, screen), ==, SITE_ASK); /* screen sharing always asks */
    store_set_site(origin, "screen", "block");
    g_assert_cmpint(store_site_decision(origin, screen), ==, SITE_BLOCK);
    g_assert_cmpint(store_site_decision(origin, NULL), ==, SITE_ASK);
    store_close();
}

typedef struct {
    GMainLoop *loop;
    GPtrArray *result;
    gboolean cancelled;
} SuggestWait;

static void on_suggest_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    SuggestWait *wait = data;
    g_autoptr(GError) error = NULL;
    wait->result = store_suggest_finish(result, &error);
    wait->cancelled = !wait->result && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_main_loop_quit(wait->loop);
}

static void test_async_suggestions(void)
{
    store_init();
    store_set_bookmark("https://example.org/bookmark", "Saved", TRUE);
    store_visit("https://example.org/other", "History only");
    SuggestWait wait = { .loop = g_main_loop_new(NULL, FALSE) };
    store_suggest_async("example", 7, TRUE, NULL, on_suggest_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_nonnull(wait.result);
    g_assert_cmpuint(wait.result->len, ==, 2);
    g_ptr_array_unref(wait.result);

    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_cancellable_cancel(cancel);
    wait.result = NULL;
    wait.cancelled = FALSE;
    store_suggest_async("example", 7, TRUE, cancel, on_suggest_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_null(wait.result);
    g_assert_true(wait.cancelled);

    g_main_loop_unref(wait.loop);
    store_close();
}

typedef struct {
    GMainLoop *loop;
    GPtrArray *result;
    gboolean cancelled;
    int which; /* 0: history, 1: bookmarks */
} SearchWait;

static void on_search_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    SearchWait *wait = data;
    g_autoptr(GError) error = NULL;
    wait->result = wait->which ? store_bookmarks_finish(result, &error) : store_history_finish(result, &error);
    wait->cancelled = !wait->result && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_main_loop_quit(wait->loop);
}

static void test_async_searches(void)
{
    store_init();
    store_visit("https://example.org/one", "Example one");
    store_visit("https://other.test/two", "Other two");
    store_set_bookmark("https://saved.test/item", "Saved example", TRUE);
    SearchWait wait = { .loop = g_main_loop_new(NULL, FALSE) };

    store_history_async("example", 400, NULL, on_search_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_nonnull(wait.result);
    g_assert_cmpuint(wait.result->len, ==, 1);
    g_assert_cmpstr(((Entry *)wait.result->pdata[0])->uri, ==, "https://example.org/one");
    g_clear_pointer(&wait.result, g_ptr_array_unref);

    wait.which = 1;
    store_bookmarks_async("example", NULL, on_search_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_nonnull(wait.result);
    g_assert_cmpuint(wait.result->len, ==, 1);
    g_assert_cmpstr(((Entry *)wait.result->pdata[0])->uri, ==, "https://saved.test/item");
    g_clear_pointer(&wait.result, g_ptr_array_unref);

    wait.which = 0;
    wait.cancelled = FALSE;
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_cancellable_cancel(cancel);
    store_history_async("example", 400, cancel, on_search_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_null(wait.result);
    g_assert_true(wait.cancelled);

    g_main_loop_unref(wait.loop);
    store_close();
}

static void test_forgetting(void)
{
    store_init();
    const char *uri = "https://secret.example/private-page";
    store_visit(uri, "Secret");
    store_forget(uri);
    g_autoptr(GPtrArray) left = store_history("secret", 10);
    g_assert_cmpuint(left->len, ==, 0);
    g_autofree char *dir = g_build_filename(g_get_user_data_dir(), "andesite-browser", NULL);
    g_autofree char *db = g_build_filename(dir, "history.db", NULL);
    g_autofree char *wal = g_build_filename(dir, "history.db-wal", NULL);
    g_assert_false(file_contains(db, "secret.example"));
    g_assert_false(file_contains(wal, "secret.example"));
    store_close();
}

typedef struct {
    GMainLoop *loop;
    gboolean ok;
    GError *error;
    int op;
} ForgetWait;

static void on_forget_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    ForgetWait *wait = data;
    wait->ok = wait->op == 2 ? store_set_bookmark_finish(result, &wait->error)
              : wait->op == 1 ? store_forget_since_finish(result, &wait->error)
              : store_forget_finish(result, &wait->error);
    g_main_loop_quit(wait->loop);
}

static void test_async_forgetting(void)
{
    store_init();
    const char *uri = "https://secret.example/async-page";
    const char *marked = "https://saved.example/bookmark";
    store_visit(uri, "Secret");
    store_set_bookmark(marked, "Saved", TRUE);
    ForgetWait wait = { .loop = g_main_loop_new(NULL, FALSE) };

    wait.op = 1;
    store_forget_since_async(0, NULL, on_forget_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_true(wait.ok);
    g_clear_error(&wait.error);
    g_autoptr(GPtrArray) cleared = store_history("", 10);
    g_assert_cmpuint(cleared->len, ==, 0);
    g_assert_true(store_is_bookmark(marked));

    wait.op = 2;
    store_set_bookmark_async(marked, NULL, FALSE, NULL, on_forget_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_true(wait.ok);
    g_clear_error(&wait.error);
    g_assert_false(store_is_bookmark(marked));

    store_visit(uri, "Secret");
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_cancellable_cancel(cancel);
    wait.op = 0;
    store_forget_async(uri, cancel, on_forget_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_false(wait.ok);
    g_assert_true(g_error_matches(wait.error, G_IO_ERROR, G_IO_ERROR_CANCELLED));
    g_clear_error(&wait.error);
    g_autoptr(GPtrArray) still = store_history("secret", 10);
    g_assert_cmpuint(still->len, ==, 1);

    store_forget_async(uri, NULL, on_forget_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_true(wait.ok);
    g_clear_error(&wait.error);
    g_autofree char *dir = g_build_filename(g_get_user_data_dir(), "andesite-browser", NULL);
    g_autofree char *db = g_build_filename(dir, "history.db", NULL);
    g_autofree char *wal = g_build_filename(dir, "history.db-wal", NULL);
    g_assert_false(file_contains(db, "secret.example"));
    g_assert_false(file_contains(wal, "secret.example"));
    g_main_loop_unref(wait.loop);
    store_close();
}

static sqlite3 *history_fixture(void)
{
    g_autofree char *path = g_build_filename(g_get_user_data_dir(), "andesite-browser", "history.db", NULL);
    sqlite3 *conn = NULL;
    g_assert_cmpint(sqlite3_open_v2(path, &conn, SQLITE_OPEN_READWRITE, NULL), ==, SQLITE_OK);
    sqlite3_busy_timeout(conn, 2000);
    return conn;
}

static void fixture_exec(sqlite3 *conn, const char *sql)
{
    g_assert_cmpint(sqlite3_exec(conn, sql, NULL, NULL, NULL), ==, SQLITE_OK);
}

static int fixture_int(sqlite3 *conn, const char *sql)
{
    sqlite3_stmt *stmt = NULL;
    g_assert_cmpint(sqlite3_prepare_v2(conn, sql, -1, &stmt, NULL), ==, SQLITE_OK);
    g_assert_cmpint(sqlite3_step(stmt), ==, SQLITE_ROW);
    int value = sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    return value;
}

static void test_expired_history_hidden(void)
{
    store_init();
    sqlite3 *conn = history_fixture();
    fixture_exec(conn, "INSERT INTO history VALUES('https://expired.test/one','Old title',42,unixepoch()-367*86400),"
                 "('https://expired.test/bookmarked','Old secret title',99,unixepoch()-367*86400),"
                 "('https://recent.test/one','Recent title',2,unixepoch()-365*86400)");
    sqlite3_close(conn);
    store_close();
    store_init();
    store_set_bookmark("https://expired.test/bookmarked", "Bookmark title", TRUE);
    /* These queries can finish before the startup cleanup worker even starts. */
    g_autoptr(GPtrArray) history = store_history("", 20);
    g_assert_cmpuint(history->len, ==, 1);
    g_assert_cmpstr(((Entry *)history->pdata[0])->uri, ==, "https://recent.test/one");
    g_autoptr(GPtrArray) suggestions = store_suggest("expired.test", 20, TRUE);
    g_assert_cmpuint(suggestions->len, ==, 1);
    g_assert_cmpstr(((Entry *)suggestions->pdata[0])->title, ==, "Bookmark title");
    SearchWait search = { .loop = g_main_loop_new(NULL, FALSE) };
    store_history_async("expired.test", 20, NULL, on_search_ready, &search);
    g_main_loop_run(search.loop);
    g_assert_cmpuint(search.result->len, ==, 0);
    g_ptr_array_unref(search.result);
    SuggestWait suggest = { .loop = search.loop };
    store_suggest_async("Old secret", 20, TRUE, NULL, on_suggest_ready, &suggest);
    g_main_loop_run(suggest.loop);
    g_assert_cmpuint(suggest.result->len, ==, 0);
    g_ptr_array_unref(suggest.result);
    g_main_loop_unref(search.loop);
    store_close();
}

static void test_expired_revisit(void)
{
    store_init();
    sqlite3 *conn = history_fixture();
    fixture_exec(conn, "INSERT INTO history VALUES('https://expired.test/one','Old title',42,unixepoch()-367*86400),"
                 "('https://recent.test/one','Recent title',2,unixepoch()-365*86400)");
    sqlite3_close(conn);
    store_close();
    store_init();
    conn = history_fixture();
    /* A visit on the main connection may beat the cleanup worker. It must
     * have the same count/title as if the expired row was already deleted. */
    store_visit("https://expired.test/one", "");
    store_visit("https://recent.test/one", "");
    g_assert_cmpint(fixture_int(conn, "SELECT visits FROM history WHERE uri='https://expired.test/one'"), ==, 1);
    g_assert_cmpint(fixture_int(conn, "SELECT title='' FROM history WHERE uri='https://expired.test/one'"), ==, 1);
    g_assert_cmpint(fixture_int(conn, "SELECT visits FROM history WHERE uri='https://recent.test/one'"), ==, 3);
    g_assert_cmpint(fixture_int(conn, "SELECT title='Recent title' FROM history WHERE uri='https://recent.test/one'"), ==, 1);
    sqlite3_close(conn);
    store_close();
}

static void on_prune_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    ForgetWait *wait = data;
    wait->ok = store_prune_finish(result, &wait->error);
    g_main_loop_quit(wait->loop);
}

static void test_prune_history(void)
{
    store_init();
    sqlite3 *conn = history_fixture();
    fixture_exec(conn, "WITH RECURSIVE n(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM n WHERE i < 2501) "
                 "INSERT INTO history SELECT 'https://expired.test/item-' || i,'Expired marker',42,unixepoch()-367*86400 FROM n");
    store_set_bookmark("https://expired.test/item-4", "Saved", TRUE);
    store_visit("https://recent.test/one", "Recent title");
    ForgetWait wait = { .loop = g_main_loop_new(NULL, FALSE) };
    store_prune_async(on_prune_ready, &wait);
    /* A new visit must survive whether it runs before or between batches. */
    store_visit("https://expired.test/item-2501", "Revisited");
    g_main_loop_run(wait.loop);
    g_assert_no_error(wait.error);
    g_assert_true(wait.ok);
    g_assert_cmpint(fixture_int(conn, "SELECT count(*) FROM history"), ==, 2);
    g_assert_cmpint(fixture_int(conn, "SELECT visits FROM history WHERE uri='https://expired.test/item-2501'"), ==, 1);
    g_assert_true(store_is_bookmark("https://expired.test/item-4"));
    sqlite3_close(conn);
    g_main_loop_unref(wait.loop);
    g_autofree char *dir = g_build_filename(g_get_user_data_dir(), "andesite-browser", NULL);
    g_autofree char *path = g_build_filename(dir, "history.db", NULL);
    g_autofree char *wal = g_build_filename(dir, "history.db-wal", NULL);
    g_assert_false(file_contains(path, "Expired marker"));
    g_assert_false(file_contains(wal, "Expired marker"));
    store_close();
}

static void test_restore(void)
{
    store_init();
    g_autofree char *path = g_build_filename(g_get_user_state_dir(), "andesite", "browser-session", NULL);
    g_autoptr(GKeyFile) windows = g_key_file_new();
    const char *tabs[] = { "https://one.example/", "https://two.example/?a;b" };
    g_key_file_set_string_list(windows, "Window 1", "tabs", tabs, G_N_ELEMENTS(tabs));
    g_key_file_set_integer(windows, "Window 1", "selected", 1);
    store_save_session(windows);
    GStatBuf st;
    g_assert_cmpint(g_stat(path, &st), ==, 0);
    g_assert_cmpint(st.st_mode & 0077, ==, 0);
    g_autoptr(GKeyFile) saved = store_load_session();
    g_assert_nonnull(saved);
    g_auto(GStrv) urls = g_key_file_get_string_list(saved, "Window 1", "tabs", NULL, NULL);
    g_assert_cmpstr(urls[1], ==, tabs[1]);
    g_assert_cmpint(g_key_file_get_integer(saved, "Window 1", "selected", NULL), ==, 1);

    pref_set("restore", "false");
    g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
    store_save_session(windows); /* a delayed save */
    g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
    g_assert_null(store_load_session());
    store_close();

    /* An older version saved tabs even when restoration was disabled. */
    g_assert_true(g_key_file_save_to_file(windows, path, NULL));
    store_init();
    g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
    pref_set("restore", "true");
    g_assert_null(store_load_session());
    store_save_session(windows);
    g_assert_true(g_file_test(path, G_FILE_TEST_EXISTS));
    g_autoptr(GKeyFile) empty = g_key_file_new();
    store_save_session(empty);
    g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
    store_close();
}

static void test_suggestions(void)
{
    store_init();
    const char *marked = "https://example.org/bookmark";
    store_set_bookmark(marked, "Saved", TRUE);
    store_visit(marked, "Visited");
    store_visit("https://example.org/other", "History only");
    g_autoptr(GPtrArray) full = store_suggest("example", 7, TRUE);
    g_assert_cmpuint(full->len, ==, 2);
    g_autoptr(GPtrArray) bookmarks = store_suggest("example", 7, FALSE);
    g_assert_cmpuint(bookmarks->len, ==, 1);
    Entry *entry = bookmarks->pdata[0];
    g_assert_cmpstr(entry->uri, ==, marked);
    g_assert_cmpstr(entry->title, ==, "Saved");
    g_autoptr(GPtrArray) hidden = store_suggest("Visited", 7, FALSE);
    g_assert_cmpuint(hidden->len, ==, 0);
    store_forget_since(0);
    g_autoptr(GPtrArray) cleared = store_history("", 7);
    g_assert_cmpuint(cleared->len, ==, 0);
    g_assert_true(store_is_bookmark(marked));
    store_close();
}

static void test_origins(void)
{
    g_autofree char *a = origin_of("https://[2001:db8::1]:8443/path?q=2");
    g_autofree char *b = origin_of("https://example.org:0/path");
    g_autofree char *c = origin_of("https://example.org/path");
    g_autofree char *d = origin_of("HTTPS://Example.ORG:443/path");
    g_autofree char *e = origin_of("http://Example.org:80/");
    g_autofree char *f = origin_of("https://[2001:DB8::1]:443/path");
    g_assert_cmpstr(a, ==, "https://[2001:db8::1]:8443");
    g_assert_cmpstr(b, ==, "https://example.org:0");
    g_assert_cmpstr(c, ==, "https://example.org");
    g_assert_cmpstr(d, ==, "https://example.org");
    g_assert_cmpstr(e, ==, "http://example.org");
    g_assert_cmpstr(f, ==, "https://[2001:db8::1]");
    g_assert_null(origin_of("about:blank"));
}

static void test_site_settings(void)
{
    store_init();
    const char *v6 = "https://[2001:db8::1]:8443";
    store_set_site(v6, "zoom", "1.25");
    g_autofree char *zoom = store_site(v6, "zoom");
    g_assert_cmpstr(zoom, ==, "1.25");
    store_set_site("https://example.org", "block", "off");
    store_set_site("https://example.org", "camera", "block");
    g_autofree char *camera = store_site("https://example.org", "camera");
    g_assert_cmpstr(camera, ==, "block");
    store_set_site(v6, "zoom", NULL);
    g_autofree char *gone = store_site(v6, "zoom");
    g_assert_cmpstr(gone, ==, "");
    pref_set("search", "google");
    store_forget_sites();
    g_autofree char *cleared = store_site("https://example.org", "camera");
    g_assert_cmpstr(cleared, ==, "");
    g_autofree char *search = pref_get("search", "duckduckgo");
    g_assert_cmpstr(search, ==, "google");
    store_close();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    g_test_add_func("/browser/restore", test_restore);
    g_test_add_func("/browser/expired-history-hidden", test_expired_history_hidden);
    g_test_add_func("/browser/expired-revisit", test_expired_revisit);
    g_test_add_func("/browser/prune-history", test_prune_history);
    g_test_add_func("/browser/suggestions", test_suggestions);
    g_test_add_func("/browser/async-suggestions", test_async_suggestions);
    g_test_add_func("/browser/async-searches", test_async_searches);
    g_test_add_func("/browser/origins", test_origins);
    g_test_add_func("/browser/site-settings", test_site_settings);
    g_test_add_func("/browser/site-permissions", test_site_permissions);
    g_test_add_func("/browser/forgetting", test_forgetting);
    g_test_add_func("/browser/async-forgetting", test_async_forgetting);
    return g_test_run();
}
