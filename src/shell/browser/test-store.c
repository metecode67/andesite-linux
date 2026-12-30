/* Each test has its own data, configuration and state directories. */
#include "store.h"
#include <glib/gstdio.h>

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
    g_assert_cmpstr(a, ==, "https://[2001:db8::1]:8443");
    g_assert_cmpstr(b, ==, "https://example.org:0");
    g_assert_cmpstr(c, ==, "https://example.org");
    g_assert_null(origin_of("about:blank"));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    g_test_add_func("/browser/restore", test_restore);
    g_test_add_func("/browser/suggestions", test_suggestions);
    g_test_add_func("/browser/origins", test_origins);
    return g_test_run();
}
