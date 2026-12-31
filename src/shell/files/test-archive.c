/* Tests of the archive subprocess contract and job cancellation. */
#include "archive.h"
#include "ops.h"
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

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
  g_autofree char *old_path = g_strdup(g_getenv("PATH"));
  g_assert_true(g_setenv("PATH", bin, TRUE));

  Outcome o = { .loop = g_main_loop_new(NULL, FALSE) };
  archive_extract_async(archive, work, NULL, extracted, &o);
  g_main_loop_run(o.loop);
  g_assert_error(o.error, G_IO_ERROR, G_IO_ERROR_FAILED);
  g_assert_cmpstr(o.error->message, ==, "Cannot read archive");
  g_assert_null(o.result);
  g_clear_error(&o.error);
  g_main_loop_unref(o.loop);

  if (old_path)
    g_setenv("PATH", old_path, TRUE);
  else
    g_unsetenv("PATH");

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

static GCancellable *cancel_on_move;
static GCancellable *cancel_on_rename;
static int move_cancel_mode;   /* 1: before, 2: after the final move */
static int move_calls;

char *__real_ops_rename(const char *path, const char *new_name, GError **error);
char *__wrap_ops_rename(const char *path, const char *new_name, GError **error)
{
  if (cancel_on_rename) {
    g_cancellable_cancel(cancel_on_rename);
    cancel_on_rename = NULL;
  }
  return __real_ops_rename(path, new_name, error);
}

gboolean __real_file_op_run(FileOp *op, GCancellable *c, GError **error);
gboolean __wrap_file_op_run(FileOp *op, GCancellable *c, GError **error)
{
  GCancellable *target = file_op_get_kind(op) == OP_MOVE ? cancel_on_move : NULL;
  if (target) {
    move_calls++;
    if (move_cancel_mode == 1) {
      cancel_on_move = NULL;
      g_cancellable_cancel(target);
    }
  }
  gboolean ok = __real_file_op_run(op, c, error);
  if (target && move_cancel_mode == 2) {
    cancel_on_move = NULL;
    g_cancellable_cancel(target);
  }
  return ok;
}

static char *fresh(void)
{
  char *p = g_dir_make_tmp("andesite-archive-XXXXXX", NULL);
  g_assert_nonnull(p);
  return p;
}

static void wipe(const char *path)
{
  const char *paths[] = { path, NULL };
  FileOp *op = file_op_new(OP_DELETE, paths, NULL);
  file_op_run(op, NULL, NULL);
  file_op_free(op);
}

static char *at(const char *dir, const char *rel) { return g_build_filename(dir, rel, NULL); }

static void put(const char *dir, const char *rel, const char *text)
{
  g_autofree char *p = at(dir, rel), *parent = g_path_get_dirname(p);
  g_assert_no_errno(g_mkdir_with_parents(parent, 0755));
  g_assert_true(g_file_set_contents(p, text, -1, NULL));
}

static gboolean have(const char *dir, const char *rel)
{
  g_autofree char *p = at(dir, rel);
  struct stat st;
  return lstat(p, &st) == 0;
}

static void assert_text(const char *dir, const char *rel, const char *want)
{
  g_autofree char *p = at(dir, rel), *text = NULL;
  g_autoptr(GError) e = NULL;
  g_file_get_contents(p, &text, NULL, &e);
  g_assert_no_error(e);
  g_assert_cmpstr(text, ==, want);
}

static guint count_entries(const char *dir)
{
  guint n = 0;
  GDir *d = g_dir_open(dir, 0, NULL);
  while (d && g_dir_read_name(d))
    n++;
  if (d)
    g_dir_close(d);
  return n;
}

typedef struct {
  GMainLoop *loop;
  char *path;
  GError *err;
} Wait;

static void done(GObject *src, GAsyncResult *res, gpointer data)
{
  Wait *w = data;
  w->path = archive_finish(res, &w->err);
  g_main_loop_quit(w->loop);
}

static void make_archive(const char *src, const char *name)
{
  const char *names[] = { "a.txt", NULL };
  Wait w = { .loop = g_main_loop_new(NULL, FALSE) };
  archive_create_async(src, names, name, NULL, done, &w);
  g_main_loop_run(w.loop);
  g_assert_no_error(w.err);
  g_assert_nonnull(w.path);
  g_free(w.path);
  g_main_loop_unref(w.loop);
}

/* Cancelled between the tool finishing and the archive being named. */
static void test_create_cancel_late(void)
{
  g_autofree char *root = fresh(), *src = at(root, "src");
  g_assert_no_errno(g_mkdir(src, 0755));
  put(src, "a.txt", "hello");
  const char *names[] = { "a.txt", NULL };
  g_autoptr(GCancellable) c = g_cancellable_new();
  Wait w = { .loop = g_main_loop_new(NULL, FALSE) };
  cancel_on_rename = c;
  archive_create_async(src, names, "pack.tar", c, done, &w);
  g_main_loop_run(w.loop);
  cancel_on_rename = NULL;
  g_assert_null(w.path);
  g_assert_error(w.err, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_clear_error(&w.err);
  g_assert_false(have(src, "pack.tar"));
  g_assert_cmpuint(count_entries(src), ==, 1);  /* no .andesite-part left */
  g_main_loop_unref(w.loop);
  wipe(root);
}

/* Cancelled inside the final move of an extraction. */
static void test_extract_cancel_late(void)
{
  for (int mode = 1; mode <= 2; mode++) {
    g_autofree char *root = fresh(), *src = at(root, "src"), *out = at(root, "out");
    g_assert_no_errno(g_mkdir(src, 0755));
    g_assert_no_errno(g_mkdir(out, 0755));
    put(src, "a.txt", "hello");
    make_archive(src, "pack.tar");
    g_autofree char *archive = at(src, "pack.tar");
    g_autoptr(GCancellable) c = g_cancellable_new();
    Wait w = { .loop = g_main_loop_new(NULL, FALSE) };
    move_cancel_mode = mode;
    move_calls = 0;
    cancel_on_move = c;
    archive_extract_async(archive, out, c, done, &w);
    g_main_loop_run(w.loop);
    cancel_on_move = NULL;
    g_assert_null(w.path);
    g_assert_error(w.err, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_clear_error(&w.err);
    g_assert_cmpint(move_calls, ==, 1);
    g_assert_cmpuint(count_entries(out), ==, 0);  /* no result and no temp folder */
    g_assert_true(have(src, "a.txt"));
    g_assert_true(have(src, "pack.tar"));
    g_main_loop_unref(w.loop);
    wipe(root);
  }
}

static void test_success(void)
{
  g_autofree char *root = fresh(), *src = at(root, "src"), *out = at(root, "out");
  g_assert_no_errno(g_mkdir(src, 0755));
  g_assert_no_errno(g_mkdir(out, 0755));
  put(src, "a.txt", "one");
  put(src, "sub/b.txt", "two");
  const char *names[] = { "a.txt", "sub", NULL };
  Wait c = { .loop = g_main_loop_new(NULL, FALSE) };
  archive_create_async(src, names, "pack.tar", NULL, done, &c);
  g_main_loop_run(c.loop);
  g_assert_no_error(c.err);
  g_assert_nonnull(c.path);
  g_free(c.path);
  g_main_loop_unref(c.loop);
  g_autofree char *archive = at(src, "pack.tar");
  Wait e = { .loop = g_main_loop_new(NULL, FALSE) };
  archive_extract_async(archive, out, NULL, done, &e);
  g_main_loop_run(e.loop);
  g_assert_no_error(e.err);
  g_assert_nonnull(e.path);
  g_autofree char *dest = g_strdup(e.path);
  g_free(e.path);
  g_main_loop_unref(e.loop);
  g_autofree char *rel = g_path_get_basename(dest);
  g_autofree char *rel_a = g_build_filename(rel, "a.txt", NULL);
  g_autofree char *rel_b = g_build_filename(rel, "sub/b.txt", NULL);
  assert_text(out, rel_a, "one");
  assert_text(out, rel_b, "two");
  wipe(root);
}


int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/archive/unzip-failure", test_unzip_failure);
  g_test_add_func("/archive/create-cancel-late", test_create_cancel_late);
  g_test_add_func("/archive/extract-cancel-late", test_extract_cancel_late);
  g_test_add_func("/archive/success", test_success);
  return g_test_run();
}
