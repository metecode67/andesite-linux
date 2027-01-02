#include <gio/gio.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

char *address_from_input(const char *text, const char *search);
char *address_for_display(const char *uri);
gboolean address_is_web(const char *uri);
char *address_file_name(const char *suggested);
char *address_download_path(const char *dir, const char *name);
char *address_download_path_available(const char *dir, const char *name, GHashTable *taken);
void address_download_path_async(const char *dir, const char *name, GHashTable *taken,
                                 GAsyncReadyCallback callback, gpointer user_data);
char *address_download_path_finish(GAsyncResult *result, GError **error);

static GThread *main_thread;

static void expect_download_path(const char *dir, const char *suggested, const char *wanted)
{
    g_autofree char *got = address_download_path(dir, suggested);
    g_autofree char *want = g_build_filename(dir, wanted, NULL);
    if (g_strcmp0(got, want) != 0)
        g_error("%s in %s: got %s, want %s", suggested, dir, got, want);
}

static void test_download_paths(void)
{
    g_autofree char *dir = g_dir_make_tmp("address-download-XXXXXX", NULL);
    g_assert_nonnull(dir);
    g_autofree char *first = g_build_filename(dir, "a.pdf", NULL);
    g_autofree char *second = g_build_filename(dir, "a (2).pdf", NULL);
    expect_download_path(dir, "a.pdf", "a.pdf");
    g_assert_true(g_file_set_contents(first, "x", 1, NULL));
    expect_download_path(dir, "a.pdf", "a (2).pdf");
    g_assert_cmpint(symlink("/nonexistent-target", second), ==, 0); /* dangling symlink is still occupied */
    expect_download_path(dir, "a.pdf", "a (3).pdf");
    expect_download_path(dir, "../../etc/passwd", "passwd");
    g_remove(first);
    g_remove(second);

    /* A destination already promised to an active download is skipped before its file exists. */
    GHashTable *taken = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_autofree char *one = address_download_path_available(dir, "a.pdf", taken);
    g_assert_cmpstr(one, ==, first);
    g_hash_table_add(taken, g_strdup(one));
    g_autofree char *two = address_download_path_available(dir, "a.pdf", taken);
    g_assert_cmpstr(two, ==, second);
    g_hash_table_add(taken, g_strdup(two));
    g_assert_true(g_file_set_contents(first, "x", 1, NULL));
    g_autofree char *three = address_download_path_available(dir, "a.pdf", taken);
    g_autofree char *want_three = g_build_filename(dir, "a (3).pdf", NULL);
    g_assert_cmpstr(three, ==, want_three);
    g_hash_table_unref(taken);
    g_remove(first);
    g_rmdir(dir);
}

typedef struct {
    GMainLoop *loop;
    char *path;
    gboolean done, timed_out;
} AsyncPath;

static gboolean async_path_timeout(gpointer data)
{
    AsyncPath *state = data;
    state->timed_out = TRUE;
    g_main_loop_quit(state->loop);
    return G_SOURCE_REMOVE;
}

static void async_path_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    AsyncPath *state = data;
    g_assert_true(g_thread_self() == main_thread);
    state->path = address_download_path_finish(result, NULL);
    state->done = TRUE;
    g_main_loop_quit(state->loop);
}

static char *wait_async_path(const char *dir, const char *suggested, GHashTable *taken)
{
    AsyncPath state = { .loop = g_main_loop_new(NULL, FALSE) };
    g_assert_nonnull(state.loop);
    address_download_path_async(dir, suggested, taken, async_path_ready, &state);
    g_assert_false(state.done); /* the filesystem work must not run in the caller */
    guint timeout = g_timeout_add_seconds(5, async_path_timeout, &state);
    g_main_loop_run(state.loop);
    if (!state.timed_out)
        g_source_remove(timeout);
    g_assert_false(state.timed_out);
    g_assert_true(state.done);
    g_main_loop_unref(state.loop);
    return state.path;
}

static void test_async_download_paths(void)
{
    g_autofree char *base = g_dir_make_tmp("address-async-XXXXXX", NULL);
    g_assert_nonnull(base);
    g_autofree char *dir = g_build_filename(base, "Downloads", NULL);
    g_autofree char *first = g_build_filename(dir, "a.pdf", NULL);
    g_autofree char *got = wait_async_path(dir, "a.pdf", NULL);
    g_assert_cmpstr(got, ==, first);
    g_assert_true(g_file_test(dir, G_FILE_TEST_IS_DIR));

    /* Existing files and names promised to another download are skipped. */
    g_assert_true(g_file_set_contents(first, "x", 1, NULL));
    GHashTable *taken = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_autofree char *second = g_build_filename(dir, "a (2).pdf", NULL);
    g_hash_table_add(taken, g_strdup(second));
    g_autofree char *got2 = wait_async_path(dir, "a.pdf", taken);
    g_autofree char *third = g_build_filename(dir, "a (3).pdf", NULL);
    g_assert_cmpstr(got2, ==, third);
    g_hash_table_unref(taken);
    g_remove(first);
    g_rmdir(dir);
    g_rmdir(base);
}

int main(void)
{
    main_thread = g_thread_self();
#define S "https://s/?q=%s&x=1"
#define Q(q) "https://s/?q=" q "&x=1"
    static const char *const input[][2] = {
        { "example.org", "https://example.org" }, { " example.org/a?b ", "https://example.org/a?b" }, { "http://x.y/", "http://x.y/" },
        { "localhost:8000/x", "http://localhost:8000/x" }, { "192.168.1.1", "http://192.168.1.1" }, { "[::1]:80", "http://[::1]:80" },
        { "LocalHost:3000", "http://LocalHost:3000" }, { "localhost.example.org", "https://localhost.example.org" },
        { "10.example.org", "https://10.example.org" }, { "192.168.example.org", "https://192.168.example.org" },
        { "172.16.4.1:81/", "http://172.16.4.1:81/" }, { "172.32.4.1", "https://172.32.4.1" },
        { "10.2.3.4", "http://10.2.3.4" }, { "127.0.0.1", "http://127.0.0.1" },
        { "[2001:db8::1]:8443/x", "https://[2001:db8::1]:8443/x" }, { "[fd00::1]", "http://[fd00::1]" },
        { "[notes]", Q("%5Bnotes%5D") }, { "[::1]oops", Q("%5B%3A%3A1%5Doops") },
        { "https://localhost:8080", "https://localhost:8080" }, { "example.org:65536", Q("example.org%3A65536") },
        { "nas:8080", "https://nas:8080" }, { "3.14", Q("3.14") }, { "hello", Q("hello") }, { "node.js tutorial", Q("node.js%20tutorial") },
        { "a&b=c", Q("a%26b%3Dc") }, { "javascript:alert(1)", Q("javascript%3Aalert%281%29") }, { "me@example.org", Q("me%40example.org") },
        { "about:blank", "about:blank" }, { "münchen.de", "https://münchen.de" }, { "what is example.org", Q("what%20is%20example.org") },
        { "1.2.3.4.5", Q("1.2.3.4.5") }, { "..", Q("..") }, { "HTTPS://A.B/", "HTTPS://A.B/" },
        /* Absolute paths become file URIs without a blocking stat, even when missing. */
        { "/nonexistent/address-test", "file:///nonexistent/address-test" }, { "/", "file:///" },
        { "/a b", "file:///a%20b" } };
    for (gsize i = 0; i < G_N_ELEMENTS(input); i++) {
        g_autofree char *r = address_from_input(input[i][0], S);
        g_assert_cmpstr(r, ==, input[i][1]);
    }
    g_assert_null(address_from_input("  ", S));
    static const char *const shown[][2] = {
        { "https://example.org/", "example.org" }, { "https://example.org/a/", "example.org/a/" }, { "http://example.org/", "http://example.org/" },
        { "https://e.org/%C3%BC", "e.org/ü" }, { "https://e.org/a%20b", "e.org/a%20b" }, { "https://e.org/%E2%80%AE", "e.org/%E2%80%AE" },
        { "https://e.org/%2Fx", "e.org/%2Fx" }, { "https://e.org/\xC3", "e.org/\xEF\xBF\xBD" }, { "https://e.org/%FF", "e.org/%FF" },
        { "http://e.org/\xFF", "http://e.org/\xEF\xBF\xBD" }, { "about:blank", "" } };
    for (gsize i = 0; i < G_N_ELEMENTS(shown); i++) {
        g_autofree char *r = address_for_display(shown[i][0]);
        g_assert_cmpstr(r, ==, shown[i][1]);
    }
    static const char *const names[][2] = {
        { "a.pdf", "a.pdf" }, { "../../etc/passwd", "passwd" }, { ".bashrc", "bashrc" }, { "", "download" }, { "a\nb", "a_b" }, { "..", "download" }, { "x/", "download" } };
    for (gsize i = 0; i < G_N_ELEMENTS(names); i++) {
        g_autofree char *r = address_file_name(names[i][0]);
        g_assert_cmpstr(r, ==, names[i][1]);
    }
    g_autofree char *long_name = g_strconcat(g_strnfill(200, 'a'), ".pdf", NULL);
    g_autofree char *long_safe = address_file_name(long_name);
    g_assert_cmpuint(strlen(long_safe), ==, 180);
    g_assert_cmpstr(long_safe + 176, ==, ".pdf");
    g_autoptr(GString) unicode = g_string_new(NULL);
    for (int i = 0; i < 100; i++)
        g_string_append(unicode, "é");
    g_string_append(unicode, ".txt");
    g_autofree char *unicode_safe = address_file_name(unicode->str);
    g_assert_cmpuint(strlen(unicode_safe), ==, 180);
    g_assert_true(g_utf8_validate(unicode_safe, -1, NULL));
    g_assert_true(g_str_has_suffix(unicode_safe, ".txt"));
    g_assert_cmpint(g_utf8_strlen(unicode_safe, -1), ==, 92);
    g_autofree char *long_ext = g_strconcat(g_strnfill(200, 'a'), ".abcdefghijklmnopqrstuvwxyz", NULL);
    g_autofree char *ext_safe = address_file_name(long_ext);
    g_assert_cmpuint(strlen(ext_safe), ==, 180);
    g_assert_true(g_str_has_suffix(ext_safe, "aaa")); /* no short extension: cut on a character boundary */
    g_assert_true(address_is_web("https://a"));
    g_assert_false(address_is_web("mailto:a@b"));
    g_assert_false(address_is_web("javascript:1"));
    test_download_paths();
    test_async_download_paths();
    return 0;
}
