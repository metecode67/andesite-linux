/* Test the archive subprocess contract without needing external archivers. */
#include "archive.h"
#include <glib/gstdio.h>

typedef struct {
  GMainLoop *loop;
  char *result;
  GError *error;
} Outcome;

static void extracted(GObject *source, GAsyncResult *res, gpointer data)
{
  (void)source;
  Outcome *o = data;
  o->result = archive_finish(res, &o->error);
  g_main_loop_quit(o->loop);
}

static void test_unzip_failure(void)
{
  g_autoptr(GError) error = NULL;
  g_autofree char *root = g_dir_make_tmp("andesite-archive-XXXXXX", &error);
  g_assert_no_error(error);
  g_autofree char *bin = g_build_filename(root, "bin", NULL);
  g_autofree char *work = g_build_filename(root, "work", NULL);
  g_autofree char *unzip = g_build_filename(bin, "unzip", NULL);
  g_autofree char *archive = g_build_filename(work, "bad.zip", NULL);
  g_assert_no_errno(g_mkdir(bin, 0700));
  g_assert_no_errno(g_mkdir(work, 0700));
  g_assert_true(g_file_set_contents(archive, "not a ZIP", -1, &error));
  g_assert_no_error(error);
  /* The libarchive unzip provider uses status 1 for fatal errors. Simulate a
   * tool which unpacked a file before finding a corrupt archive. */
  g_assert_true(g_file_set_contents(unzip,
    "#!/bin/sh\n"
    "set -e\n"
    "printf partial > \"$7/partial.txt\"\n"
    "printf 'Cannot read archive\\n' >&2\n"
    "exit 1\n", -1, &error));
  g_assert_no_error(error);
  g_assert_no_errno(g_chmod(unzip, 0700));
  g_assert_true(g_setenv("PATH", bin, TRUE));

  Outcome o = { .loop = g_main_loop_new(NULL, FALSE) };
  archive_extract_async(archive, work, NULL, extracted, &o);
  g_main_loop_run(o.loop);
  g_assert_error(o.error, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_assert_cmpstr(o.error->message, ==, "Cannot read archive");
  g_assert_null(o.result);
  g_clear_error(&o.error);
  g_main_loop_unref(o.loop);

  /* No partial output, and no hidden staging directory, may survive. */
  GDir *dir = g_dir_open(work, 0, &error);
  g_assert_no_error(error);
  g_assert_cmpstr(g_dir_read_name(dir), ==, "bad.zip");
  g_assert_null(g_dir_read_name(dir));
  g_dir_close(dir);
  g_assert_no_errno(g_remove(archive));
  g_assert_no_errno(g_remove(unzip));
  g_assert_no_errno(g_rmdir(work));
  g_assert_no_errno(g_rmdir(bin));
  g_assert_no_errno(g_rmdir(root));
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/archive/unzip-failure", test_unzip_failure);
  return g_test_run();
}
