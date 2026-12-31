#include "screenshot-file.h"
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

static char *capture(const char *dir)
{
    g_autoptr(GError) error = NULL;
    char *path = NULL;
    int fd = screenshot_file_create(dir, "Screenshot test", &path, &error);
    g_assert_no_error(error);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(write(fd, path, strlen(path)), ==, (ssize_t)strlen(path));
    g_assert_cmpint(close(fd), ==, 0);
    return path;
}

static gpointer concurrent_capture(gpointer dir)
{
    return capture(dir);
}

static void collisions(void)
{
    g_autofree char *tmp = g_dir_make_tmp("andesite-shot-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    g_autofree char *dir = g_build_filename(tmp, "Screenshots", NULL);
    g_autofree char *first = capture(dir);
    g_autofree char *expected = g_build_filename(dir, "Screenshot test.png", NULL);
    g_assert_cmpstr(first, ==, expected);

    /* Neither an existing file nor a dangling symlink may be opened for writing. */
    g_autofree char *link = g_build_filename(dir, "Screenshot test (2).png", NULL);
    g_autofree char *absent = g_build_filename(tmp, "absent", NULL);
    g_assert_cmpint(symlink(absent, link), ==, 0);
    GThread *threads[8];
    for (guint i = 0; i < G_N_ELEMENTS(threads); i++)
        threads[i] = g_thread_new("capture", concurrent_capture, dir);
    GHashTable *paths = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_hash_table_add(paths, g_strdup(first));
    for (guint i = 0; i < G_N_ELEMENTS(threads); i++) {
        char *path = g_thread_join(threads[i]);
        g_assert_true(g_hash_table_add(paths, path));
    }
    g_assert_false(g_file_test(absent, G_FILE_TEST_EXISTS));
    g_assert_true(g_file_test(link, G_FILE_TEST_IS_SYMLINK));
    g_assert_cmpint(g_unlink(link), ==, 0);
    GHashTableIter iter;
    gpointer path;
    g_hash_table_iter_init(&iter, paths);
    while (g_hash_table_iter_next(&iter, &path, NULL)) {
        GStatBuf st;
        g_assert_cmpint(g_stat(path, &st), ==, 0);
        g_assert_cmpint(st.st_mode & 0077, ==, 0);
        g_autofree char *text = NULL;
        g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
        g_assert_cmpstr(text, ==, (const char *)path);
        g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_hash_table_unref(paths);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_assert_cmpint(g_rmdir(tmp), ==, 0);
}

static void writes(void)
{
    g_autofree char *tmp = g_dir_make_tmp("andesite-shot-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    g_autofree char *dir = g_build_filename(tmp, "Screenshots", NULL);
    static const char first[] = "first picture", second[] = "second picture";
    g_autoptr(GBytes) one = g_bytes_new_static(first, sizeof first - 1);
    g_autoptr(GBytes) two = g_bytes_new_static(second, sizeof second - 1);
    g_autofree char *path = NULL;
    g_autoptr(GError) error = NULL;
    g_assert_true(screenshot_file_write(dir, "Screenshot test", one, &path, &error));
    g_assert_no_error(error);
    g_autofree char *expected = g_build_filename(dir, "Screenshot test.png", NULL);
    g_assert_cmpstr(path, ==, expected);
    g_autofree char *text = NULL;
    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, first);
    GStatBuf st;
    g_assert_cmpint(g_stat(path, &st), ==, 0);
    g_assert_cmpint(st.st_mode & 0077, ==, 0);

    g_autofree char *second_path = NULL;
    error = NULL;
    g_assert_true(screenshot_file_write(dir, "Screenshot test", two, &second_path, &error));
    g_assert_no_error(error);
    g_autofree char *expected_second = g_build_filename(dir, "Screenshot test (2).png", NULL);
    g_assert_cmpstr(second_path, ==, expected_second);
    g_assert_true(g_file_get_contents(second_path, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, second);
    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, first);

    g_autofree char *file = g_build_filename(tmp, "not-a-directory", NULL);
    g_assert_true(g_file_set_contents(file, "keep", -1, NULL));
    g_autofree char *bad = NULL;
    error = NULL;
    g_assert_false(screenshot_file_write(file, "Screenshot test", one, &bad, &error));
    g_assert_nonnull(error);
    g_assert_null(bad);
    g_assert_true(g_file_get_contents(file, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, "keep");

    g_assert_cmpint(g_unlink(file), ==, 0);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_unlink(second_path), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_assert_cmpint(g_rmdir(tmp), ==, 0);
}

static void invalid_directory(void)
{
    g_autofree char *tmp = g_dir_make_tmp("andesite-shot-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    g_autofree char *file = g_build_filename(tmp, "not-a-directory", NULL);
    g_assert_true(g_file_set_contents(file, "keep", -1, NULL));
    g_autoptr(GError) error = NULL;
    char *path = NULL;
    g_assert_cmpint(screenshot_file_create(file, "Screenshot test", &path, &error), ==, -1);
    g_assert_nonnull(error);
    g_assert_null(path);
    g_autofree char *text = NULL;
    g_assert_true(g_file_get_contents(file, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, "keep");
    g_assert_cmpint(g_unlink(file), ==, 0);
    g_assert_cmpint(g_rmdir(tmp), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/screenshot-file/collisions", collisions);
    g_test_add_func("/screenshot-file/writes", writes);
    g_test_add_func("/screenshot-file/invalid-directory", invalid_directory);
    return g_test_run();
}
