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

static gboolean has_uri(GPtrArray *entries, const char *uri)
{
    for (guint i = 0; i < entries->len; i++)
        if (g_str_equal(((Entry *)entries->pdata[i])->uri, uri))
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

    /* Private windows ask for bookmarks only, also through the async API. */
    wait.result = NULL;
    wait.cancelled = FALSE;
    store_suggest_async("example", 7, FALSE, NULL, on_suggest_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_nonnull(wait.result);
    g_assert_cmpuint(wait.result->len, ==, 1);
    g_assert_cmpstr(((Entry *)wait.result->pdata[0])->uri, ==, "https://example.org/bookmark");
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
    wait.result = NULL;
    wait.cancelled = FALSE;
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_cancellable_cancel(cancel);
    store_history_async("example", 400, cancel, on_search_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_null(wait.result);
    g_assert_true(wait.cancelled);

    wait.which = 1;
    wait.result = NULL;
    wait.cancelled = FALSE;
    g_autoptr(GCancellable) cancel_bookmarks = g_cancellable_new();
    g_cancellable_cancel(cancel_bookmarks);
    store_bookmarks_async("example", cancel_bookmarks, on_search_ready, &wait);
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

    /* A cancelled bookmark change must leave the bookmark as it was. */
    wait.op = 2;
    store_set_bookmark_async(marked, "Saved", TRUE, NULL, on_forget_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_true(wait.ok);
    g_clear_error(&wait.error);
    g_assert_true(store_is_bookmark(marked));
    g_autoptr(GCancellable) cancel_bookmark = g_cancellable_new();
    g_cancellable_cancel(cancel_bookmark);
    wait.ok = TRUE;
    store_set_bookmark_async(marked, NULL, FALSE, cancel_bookmark, on_forget_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_false(wait.ok);
    g_assert_true(g_error_matches(wait.error, G_IO_ERROR, G_IO_ERROR_CANCELLED));
    g_clear_error(&wait.error);
    g_assert_true(store_is_bookmark(marked));

    store_visit(uri, "Secret");
    g_autoptr(GCancellable) cancel_since = g_cancellable_new();
    g_cancellable_cancel(cancel_since);
    wait.op = 1;
    wait.ok = TRUE;
    store_forget_since_async(0, cancel_since, on_forget_ready, &wait);
    g_main_loop_run(wait.loop);
    g_assert_false(wait.ok);
    g_assert_true(g_error_matches(wait.error, G_IO_ERROR, G_IO_ERROR_CANCELLED));
    g_clear_error(&wait.error);
    g_autoptr(GPtrArray) kept = store_history("secret", 10);
    g_assert_cmpuint(kept->len, ==, 1);

    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_cancellable_cancel(cancel);
    wait.op = 0;
    wait.ok = TRUE;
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

static void test_top_sites(void)
{
    store_init();
    const char *alpha = "https://alpha.example/";
    const char *beta = "https://beta.example/";
    const char *once = "https://once.example/";
    const char *expired = "https://expired.example/";
    for (int i = 0; i < 3; i++)
        store_visit(alpha, "Old alpha");
    for (int i = 0; i < 2; i++)
        store_visit(beta, "Beta");
    store_visit(once, "Once");
    for (int i = 0; i < 4; i++)
        store_visit(expired, "Expired");
    GString *long_uri = g_string_new("https://long.example/");
    while (long_uri->len < 125)
        g_string_append_c(long_uri, 'x');
    for (int i = 0; i < 5; i++)
        store_visit(long_uri->str, "Long");
    store_title(alpha, "Updated alpha");

    /* Move the heavily visited page beyond the 60-day top-site window. */
    g_autofree char *dir = g_build_filename(g_get_user_data_dir(), "andesite-browser", NULL);
    g_autofree char *path = g_build_filename(dir, "history.db", NULL);
    sqlite3 *db = NULL;
    g_assert_cmpint(sqlite3_open(path, &db), ==, SQLITE_OK);
    sqlite3_busy_timeout(db, 2000);
    g_assert_cmpint(sqlite3_exec(db, "UPDATE history SET last = unixepoch() - 61 * 86400 "
                                      "WHERE uri = 'https://expired.example/'", NULL, NULL, NULL), ==, SQLITE_OK);
    sqlite3_close(db);

    g_autoptr(GPtrArray) top = store_top(10);
    g_assert_cmpuint(top->len, ==, 2);
    Entry *first = top->pdata[0], *second = top->pdata[1];
    g_assert_cmpstr(first->uri, ==, alpha);
    g_assert_cmpstr(first->title, ==, "Updated alpha");
    g_assert_cmpstr(second->uri, ==, beta);
    g_assert_false(has_uri(top, once));
    g_assert_false(has_uri(top, expired));
    g_assert_false(has_uri(top, long_uri->str));

    g_autoptr(GPtrArray) limited = store_top(1);
    g_assert_cmpuint(limited->len, ==, 1);
    g_assert_cmpstr(((Entry *)limited->pdata[0])->uri, ==, alpha);
    g_string_free(long_uri, TRUE);
    store_close();
}

static void test_literal_searches(void)
{
    store_init();
    const char *pct = "https://percent.example/100%25";
    const char *under = "https://underscore.example/a_b";
    const char *slash = "https://slash.example/a\\b";
    const char *plain = "https://plain.example/";
    const char *marked = "https://marked.example/special";
    const char *plain_marked = "https://plain.example/bookmark";
    const char *renamed = "https://renamed.example/page";
    store_visit(pct, "100% complete");
    store_visit(under, "a_b title");
    store_visit(slash, "a\\b title");
    store_visit(plain, "Plain title");
    store_visit(renamed, "Old heading");
    store_title(renamed, "Updated heading");
    store_set_bookmark(marked, "50%_\\ bookmark", TRUE);
    store_set_bookmark(plain_marked, "Plain bookmark", TRUE);

    const char *queries[] = { "%", "_", "\\" };
    const char *history_uris[] = { pct, under, slash };
    for (guint i = 0; i < G_N_ELEMENTS(queries); i++) {
        g_autoptr(GPtrArray) history = store_history(queries[i], 20);
        g_assert_cmpuint(history->len, ==, 1);
        g_assert_cmpstr(((Entry *)history->pdata[0])->uri, ==, history_uris[i]);
        g_autoptr(GPtrArray) bookmarks = store_bookmarks(queries[i]);
        g_assert_cmpuint(bookmarks->len, ==, 1);
        g_assert_cmpstr(((Entry *)bookmarks->pdata[0])->uri, ==, marked);
        g_autoptr(GPtrArray) suggestions = store_suggest(queries[i], 20, TRUE);
        g_assert_cmpuint(suggestions->len, ==, 2);
        g_assert_true(has_uri(suggestions, history_uris[i]));
        g_assert_true(has_uri(suggestions, marked));
    }
    g_autoptr(GPtrArray) bookmark_only = store_suggest("%", 20, FALSE);
    g_assert_cmpuint(bookmark_only->len, ==, 1);
    g_assert_cmpstr(((Entry *)bookmark_only->pdata[0])->uri, ==, marked);

    g_autoptr(GPtrArray) updated = store_history("Updated heading", 20);
    g_assert_cmpuint(updated->len, ==, 1);
    g_assert_cmpstr(((Entry *)updated->pdata[0])->title, ==, "Updated heading");
    g_autoptr(GPtrArray) old = store_history("Old heading", 20);
    g_assert_cmpuint(old->len, ==, 0);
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
    g_test_add_func("/browser/top-sites", test_top_sites);
    g_test_add_func("/browser/literal-searches", test_literal_searches);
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
