/* Tests of ops.c. Uses two file systems when it can: the build directory (or $TMPDIR)
 * and /dev/shm. */
#include "ops.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <linux/posix_acl.h>
#include <mntent.h>
#include <sched.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <sys/xattr.h>
#include <unistd.h>

static char *root, *disk, *shm;   /* shm is NULL without a second file system */

static char *at(const char *dir, const char *rel) { return g_build_filename(dir, rel, NULL); }

static void put(const char *dir, const char *rel, const char *text)
{
  g_autofree char *p = at(dir, rel), *parent = g_path_get_dirname(p);
  g_assert_no_errno(g_mkdir_with_parents(parent, 0755));
  g_assert_true(g_file_set_contents(p, text, -1, NULL));
}

static void assert_text(const char *dir, const char *rel, const char *want)
{
  g_autofree char *p = at(dir, rel), *text = NULL;
  g_autoptr(GError) e = NULL;
  g_file_get_contents(p, &text, NULL, &e);
  g_assert_no_error(e);
  g_assert_cmpstr(text, ==, want);
}

static gboolean have(const char *dir, const char *rel)
{
  g_autofree char *p = at(dir, rel);
  struct stat st;
  return lstat(p, &st) == 0;
}

static guint count(const char *dir)
{
  guint n = 0;
  GDir *d = g_dir_open(dir, 0, NULL);
  while (d && g_dir_read_name(d))
    n++;
  if (d)
    g_dir_close(d);
  return n;
}

static void wipe(const char *path)
{
  const char *paths[] = { path, NULL };
  FileOp *op = file_op_new(OP_DELETE, paths, NULL);
  g_autoptr(GError) e = NULL;
  file_op_run(op, NULL, &e);
  g_assert_no_error(e);
  file_op_free(op);
  g_assert_cmpint(g_access(path, F_OK), ==, -1);
}

static char *fresh(const char *base)
{
  char *p = g_build_filename(base, "t-XXXXXX", NULL);
  g_assert_nonnull(g_mkdtemp(p));
  return p;
}

typedef struct { ConflictAnswer answer; gboolean all; int asked; } Answer;
static ConflictAnswer on_conflict(FileOp *op, const char *s, const char *t, gboolean dirs, gboolean can, gboolean *all, gpointer data)
{
  Answer *a = data;
  a->asked++;
  *all = a->all;
  return a->answer;
}

typedef struct { TroubleAnswer answer; int asked; } Trouble;

static FileOp *run(OpKind kind, const char *from, const char *dest, Answer *answer, GCancellable *c, GError **error)
{
  const char *paths[] = { from, NULL };
  FileOp *op = file_op_new(kind, paths, dest);
  if (answer)
    file_op_set_callbacks(op, on_conflict, NULL, answer);
  file_op_run(op, c, error);
  return op;
}

static void run_ok(OpKind kind, const char *from, const char *dest, Answer *answer)
{
  g_autoptr(GError) e = NULL;
  FileOp *op = run(kind, from, dest, answer, NULL, &e);
  g_assert_no_error(e);
  file_op_free(op);
}

static void make_tree(const char *dir)
{
  put(dir, "tree/a.txt", "alpha");
  put(dir, "tree/sub/b.txt", "beta");
  put(dir, "tree/sub/deep/c.txt", "");
  g_autofree char *link = at(dir, "tree/link"), *dangling = at(dir, "tree/dangling"), *up = at(dir, "tree/up");
  g_assert_no_errno(symlink("sub/b.txt", link));
  g_assert_no_errno(symlink("/nonexistent", dangling));
  g_assert_no_errno(symlink("..", up));      /* a loop, if anybody followed it */
  g_autofree char *b = at(dir, "tree/sub/b.txt"), *deep = at(dir, "tree/sub/deep");
  g_assert_no_errno(chmod(b, 0640));
  g_assert_no_errno(chmod(deep, 0750));
  struct timespec t[2] = { { 1000000000, 0 }, { 1000000000, 123000000 } };
  g_assert_no_errno(utimensat(AT_FDCWD, b, t, 0));
  g_assert_no_errno(utimensat(AT_FDCWD, deep, t, 0));
}

static void check_tree(const char *dir)
{
  assert_text(dir, "tree/a.txt", "alpha");
  assert_text(dir, "tree/sub/b.txt", "beta");
  assert_text(dir, "tree/link", "beta");
  assert_text(dir, "tree/sub/deep/c.txt", "");
  g_autofree char *l = at(dir, "tree/up"), *target = g_file_read_link(l, NULL);
  g_assert_cmpstr(target, ==, "..");
  g_assert_true(have(dir, "tree/dangling"));
  struct stat st;
  g_autofree char *b = at(dir, "tree/sub/b.txt"), *deep = at(dir, "tree/sub/deep"), *tree = at(dir, "tree");
  g_assert_no_errno(stat(b, &st));
  g_assert_cmpint(st.st_mode & 0777, ==, 0640);
  g_assert_cmpint(st.st_mtim.tv_sec, ==, 1000000000);
  g_assert_cmpint(st.st_mtim.tv_nsec, ==, 123000000);
  g_assert_no_errno(stat(deep, &st));
  g_assert_cmpint(st.st_mode & 0777, ==, 0750);
  g_assert_cmpint(st.st_mtim.tv_sec, ==, 1000000000);
  g_assert_cmpuint(count(tree), ==, 5);
}

/* Runs a test with source and destination on the same and on different file systems. */
static void on_both(void (*fn)(const char *src, const char *dst))
{
  const char *bases[] = { disk, shm };
  for (int i = 0; i < 4; i++) {
    if (!bases[i & 1] || !bases[i >> 1])
      continue;
    g_autofree char *s = fresh(bases[i & 1]), *d = fresh(bases[i >> 1]);
    fn(s, d);
    wipe(s);
    wipe(d);
  }
}

static void copy_tree(const char *s, const char *d)
{
  make_tree(s);
  g_autofree char *tree = at(s, "tree");
  g_autoptr(GError) e = NULL;
  FileOp *op = run(OP_COPY, tree, d, NULL, NULL, &e);
  g_assert_no_error(e);
  check_tree(s);
  check_tree(d);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
  OpProgress p;
  file_op_get_progress(op, &p);
  g_assert_cmpuint(p.bytes_done, ==, p.bytes_total);
  g_assert_cmpuint(p.items_done, ==, p.items_total);
  g_assert_cmpuint(p.items_total, ==, 9);
  file_op_free(op);
}
static void test_copy(void) { on_both(copy_tree); }

static void move_tree(const char *s, const char *d)
{
  make_tree(s);
  g_autofree char *tree = at(s, "tree");
  g_autoptr(GError) e = NULL;
  FileOp *op = run(OP_MOVE, tree, d, NULL, NULL, &e);
  g_assert_no_error(e);
  check_tree(d);
  g_assert_false(have(s, "tree"));
  /* and back again, as undo does */
  FileOp *undo = file_op_new_pairs(OP_MOVE, file_op_get_results(op), TRUE);
  g_assert_true(file_op_run(undo, NULL, &e));
  g_assert_no_error(e);
  check_tree(s);
  g_assert_false(have(d, "tree"));
  file_op_free(undo);
  file_op_free(op);
}
static void test_move(void) { on_both(move_tree); }

static void conflicts(const char *s, const char *d)
{
  OpKind kinds[] = { OP_COPY, OP_MOVE };
  for (int k = 0; k < 2; k++) {
    g_autofree char *f = at(s, "f.txt");
    g_autoptr(GError) e = NULL;
    put(s, "f.txt", "new");
    put(d, "f.txt", "old");

    /* nobody to ask: cancelled, nothing changes */
    file_op_free(run(kinds[k], f, d, NULL, NULL, &e));
    g_assert_error(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    assert_text(d, "f.txt", "old");
    assert_text(s, "f.txt", "new");

    Answer a = { CONFLICT_SKIP };
    run_ok(kinds[k], f, d, &a);
    assert_text(d, "f.txt", "old");
    assert_text(s, "f.txt", "new");

    a.answer = CONFLICT_KEEP_BOTH;
    run_ok(kinds[k], f, d, &a);
    assert_text(d, "f.txt", "old");
    assert_text(d, "f (2).txt", "new");
    g_assert_cmpint(have(s, "f.txt"), ==, k == 0);

    put(s, "f.txt", "newer");
    a.answer = CONFLICT_REPLACE;
    run_ok(kinds[k], f, d, &a);
    assert_text(d, "f.txt", "newer");
    g_assert_cmpint(have(s, "f.txt"), ==, k == 0);
    g_assert_cmpint(a.asked, ==, 3);

    /* a file never replaces a folder, whatever the answer */
    put(s, "x", "file");
    put(d, "x/inside", "precious");
    g_autofree char *x = at(s, "x");
    run_ok(kinds[k], x, d, &a);
    assert_text(d, "x/inside", "precious");
    assert_text(s, "x", "file");
    /* nor a folder a file */
    put(s, "y/inside", "folder");
    put(d, "y", "precious");
    g_autofree char *y = at(s, "y");
    run_ok(kinds[k], y, d, &a);
    assert_text(d, "y", "precious");
    assert_text(s, "y/inside", "folder");
    wipe(x);
    wipe(y);
    g_autofree char *f2 = at(d, "f (2).txt");
    wipe(f2);
  }
}
static void test_conflicts(void) { on_both(conflicts); }

static void merge(const char *s, const char *d)
{
  put(s, "m/same", "new");
  put(s, "m/only-source", "1");
  put(s, "m/sub/x", "2");
  put(d, "m/same", "old");
  put(d, "m/only-target", "3");
  put(d, "m/sub/y", "4");
  g_autofree char *m = at(s, "m");
  Answer a = { CONFLICT_REPLACE, TRUE };
  run_ok(OP_MOVE, m, d, &a);
  assert_text(d, "m/same", "new");
  assert_text(d, "m/only-source", "1");
  assert_text(d, "m/only-target", "3");
  assert_text(d, "m/sub/x", "2");
  assert_text(d, "m/sub/y", "4");
  g_assert_false(have(s, "m"));
  /* once for folders, once for files */
  g_assert_cmpint(a.asked, ==, 2);
}
static void test_merge(void) { on_both(merge); }

/* Merging, but keeping the existing file: the skipped source must stay. */
static ConflictAnswer merge_skip(FileOp *op, const char *s, const char *t, gboolean dirs, gboolean can, gboolean *all, gpointer data)
{
  return dirs ? CONFLICT_REPLACE : CONFLICT_SKIP;
}
static void merge_skipping(const char *s, const char *d)
{
  put(s, "m/same", "new");
  put(s, "m/other", "1");
  put(d, "m/same", "old");
  g_autofree char *m = at(s, "m");
  const char *paths[] = { m, NULL };
  FileOp *op = file_op_new(OP_MOVE, paths, d);
  file_op_set_callbacks(op, merge_skip, NULL, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  assert_text(d, "m/same", "old");
  assert_text(d, "m/other", "1");
  assert_text(s, "m/same", "new");
  g_assert_false(have(s, "m/other"));
  g_assert_cmpuint(file_op_get_skipped(op), ==, 1);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 0);   /* half done: no undo */
  file_op_free(op);
}
static void test_merge_skipping(void) { on_both(merge_skipping); }

static void test_same_place(void)
{
  g_autofree char *d = fresh(disk);
  put(d, "a.tar.gz", "x");
  g_autofree char *a = at(d, "a.tar.gz");
  run_ok(OP_COPY, a, d, NULL);
  run_ok(OP_COPY, a, d, NULL);
  assert_text(d, "a (2).tar.gz", "x");
  assert_text(d, "a (3).tar.gz", "x");
  run_ok(OP_MOVE, a, d, NULL);
  g_assert_cmpuint(count(d), ==, 3);

  /* a second name of the same file must not be truncated by "replace" */
  g_autofree char *sub = at(d, "sub"), *hard = at(d, "sub/a.tar.gz");
  g_assert_no_errno(g_mkdir(sub, 0755));
  g_assert_no_errno(link(a, hard));
  Answer ans = { CONFLICT_REPLACE };
  run_ok(OP_COPY, a, sub, &ans);
  run_ok(OP_MOVE, a, sub, &ans);
  assert_text(d, "a.tar.gz", "x");
  assert_text(d, "sub/a.tar.gz", "x");
  wipe(d);
}

static void test_into_itself(void)
{
  g_autofree char *d = fresh(disk);
  make_tree(d);
  g_autofree char *tree = at(d, "tree"), *deep = at(d, "tree/sub/deep"), *alias = at(d, "alias");
  g_assert_no_errno(symlink("tree/sub", alias));
  const char *targets[] = { tree, deep, alias };
  for (int i = 0; i < 3; i++)
    for (int k = OP_COPY; k <= OP_MOVE; k++) {
      g_autoptr(GError) e = NULL;
      file_op_free(run(k, tree, targets[i], NULL, NULL, &e));
      g_assert_error(e, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE);
      check_tree(d);
    }
  wipe(d);
}

/* Cancel at the first checkpoint after a chunk has been copied. Racing a
 * polling thread against the disk can miss the copy or hang on early failure. */
static FileOp *watched;
gboolean __real_g_cancellable_set_error_if_cancelled(GCancellable *, GError **);
static GCancellable *swap_files_target;
static int swap_files_at, swap_files_calls;
static char *swap_files_path, *swap_backup_path, *swap_outside_path;
static gboolean swap_files_done;
static void swap_trash_files_hook(GCancellable *c)
{
  g_assert_true(c != NULL);
  g_assert_no_errno(rename(swap_files_path, swap_backup_path));
  g_assert_no_errno(symlink(swap_outside_path, swap_files_path));
  swap_files_done = TRUE;
}
gboolean __wrap_g_cancellable_set_error_if_cancelled(GCancellable *c, GError **error)
{
  if (swap_files_at && c == swap_files_target && ++swap_files_calls == swap_files_at)
    swap_trash_files_hook(c);
  if (watched && c) {
    OpProgress p;
    file_op_get_progress(watched, &p);
    if (p.bytes_done > 0 && p.bytes_done < p.bytes_total)
      g_cancellable_cancel(c);
  }
  return __real_g_cancellable_set_error_if_cancelled(c, error);
}

static void cancel(const char *s, const char *d)
{
  struct stat a, b;
  g_assert_no_errno(stat(s, &a));
  g_assert_no_errno(stat(d, &b));
  g_autofree char *big = at(s, "big"), *data = g_strnfill(8 << 20, 'x');
  g_assert_true(g_file_set_contents(big, data, 8 << 20, NULL));
  const char *paths[] = { big, NULL };
  g_autoptr(GCancellable) c = g_cancellable_new();
  FileOp *op = file_op_new(a.st_dev == b.st_dev ? OP_COPY : OP_MOVE, paths, d);
  g_autoptr(GError) e = NULL;
  watched = op;
  g_assert_false(file_op_run(op, c, &e));
  watched = NULL;
  g_assert_error(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  OpProgress p;
  file_op_get_progress(op, &p);
  g_assert_cmpuint(p.bytes_done, ==, 0);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 0);
  g_assert_cmpuint(count(d), ==, 0);
  assert_text(s, "big", data);
  file_op_free(op);
}
static void test_cancel(void) { on_both(cancel); }

/* Failing a directory flush must keep the source, even after the regular
 * file itself was written and synced successfully. */
static const char *fail_sync;
static GCancellable *cancel_in_fsync;
static int fsync_calls;
int __real_fsync(int);
int __wrap_fsync(int fd)
{
  fsync_calls++;
  if (cancel_in_fsync) {
    g_cancellable_cancel(cancel_in_fsync);
    cancel_in_fsync = NULL;
  }
  struct stat a, b;
  if (fail_sync && !stat(fail_sync, &a) && !fstat(fd, &b) &&
      a.st_dev == b.st_dev && a.st_ino == b.st_ino) {
    errno = EIO;
    return -1;
  }
  return __real_fsync(fd);
}

/* Interpose syncfs() so the batched move can be checked and made to fail. */
static gboolean fail_syncfs;
static int syncfs_calls;
int syncfs(int fd)
{
  syncfs_calls++;
  if (fail_syncfs) {
    errno = EIO;
    return -1;
  }
  return (int)syscall(SYS_syncfs, fd);
}

/* Count mount table scans; the trash path should do it once per operation. */
static int mount_scans;
FILE *setmntent(const char *name, const char *mode)
{
  if (!strcmp(name, "/proc/self/mounts"))
    mount_scans++;
  return fopen(name, mode);
}

static void sync_error(const char *s, const char *d)
{
  /* Merging two folders exercises the copy path on one file system too. */
  put(s, "folder/new", "original");
  put(d, "folder/keep", "untouched");
  g_autofree char *from = at(s, "folder"), *to = at(d, "folder");
  const char *targets[] = { to, d };
  for (guint i = 0; i < G_N_ELEMENTS(targets); i++) {
    g_autoptr(GError) e = NULL;
    Answer a = { CONFLICT_REPLACE };
    fail_sync = targets[i];
    FileOp *op = run(OP_MOVE, from, d, &a, NULL, &e);
    fail_sync = NULL;
    g_assert_error(e, G_IO_ERROR, (int)g_io_error_from_errno(EIO));
    g_assert_cmpuint(file_op_get_results(op)->len, ==, 0);
    assert_text(s, "folder/new", "original");
    assert_text(d, "folder/keep", "untouched");
    assert_text(d, "folder/new", "original");
    file_op_free(op);
  }
}
static void test_sync_error(void) { on_both(sync_error); }

/* Cancel arrives during the flush after copying: the copy must still be
 * rolled back, the original kept, and no partial file left behind. */
static void cancel_fsync(const char *s, const char *d)
{
  struct stat a, b;
  if (!stat(s, &a) && !stat(d, &b) && a.st_dev == b.st_dev)
    return;
  g_autofree char *data = g_strnfill(1 << 20, 'x');
  put(s, "big", data);
  g_autofree char *big = at(s, "big");
  const char *paths[] = { big, NULL };
  g_autoptr(GCancellable) c = g_cancellable_new();
  FileOp *op = file_op_new(OP_MOVE, paths, d);
  cancel_in_fsync = c;
  g_autoptr(GError) e = NULL;
  g_assert_false(file_op_run(op, c, &e));
  cancel_in_fsync = NULL;
  g_assert_error(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  assert_text(s, "big", data);
  g_assert_cmpuint(count(d), ==, 0);
  OpProgress p;
  file_op_get_progress(op, &p);
  g_assert_cmpuint(p.bytes_done, ==, 0);
  file_op_free(op);
}
static void test_cancel_fsync(void) { on_both(cancel_fsync); }

/* Moving many items flushes the destination once, not once per file, and a
 * failed flush keeps every source. */
static void batch_sync(const char *s, const char *d)
{
  struct stat a, b;
  if (!stat(s, &a) && !stat(d, &b) && a.st_dev == b.st_dev)
    return;
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("m/f%02d", i);
    put(s, rel, "data");
  }
  g_autofree char *m = at(s, "m");
  g_autoptr(GError) e = NULL;
  fsync_calls = 0;
  syncfs_calls = 0;
  FileOp *op = run(OP_MOVE, m, d, NULL, NULL, &e);
  g_assert_no_error(e);
  g_assert_cmpint(fsync_calls, ==, 0);
  g_assert_cmpint(syncfs_calls, ==, 1);
  g_assert_false(have(s, "m"));
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("m/f%02d", i);
    assert_text(d, rel, "data");
  }
  file_op_free(op);

  /* Several selected items are still one flush and one source cleanup. */
  GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("top%02d", i);
    put(s, rel, "top");
    g_ptr_array_add(paths, at(s, rel));
  }
  g_ptr_array_add(paths, NULL);
  fsync_calls = 0;
  syncfs_calls = 0;
  op = file_op_new(OP_MOVE, (const char *const *)paths->pdata, d);
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  g_assert_cmpint(fsync_calls, ==, 0);
  g_assert_cmpint(syncfs_calls, ==, 1);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 40);
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("top%02d", i);
    assert_text(d, rel, "top");
    g_assert_false(have(s, rel));
  }
  file_op_free(op);
  g_ptr_array_unref(paths);

  /* A failed flush leaves the sources where they were. */
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("n/f%02d", i);
    put(s, rel, "keep");
  }
  g_autofree char *n = at(s, "n");
  const char *npaths[] = { n, NULL };
  op = file_op_new(OP_MOVE, npaths, d);
  fsync_calls = 0;
  syncfs_calls = 0;
  fail_syncfs = TRUE;
  g_assert_false(file_op_run(op, NULL, &e));
  fail_syncfs = FALSE;
  g_assert_error(e, G_IO_ERROR, (int)g_io_error_from_errno(EIO));
  g_assert_cmpint(fsync_calls, ==, 0);
  g_assert_cmpint(syncfs_calls, ==, 1);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 0);
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("n/f%02d", i);
    assert_text(s, rel, "keep");
  }
  file_op_free(op);
  g_clear_error(&e);
  wipe(n);
}
static void test_batch_sync(void) { on_both(batch_sync); }

/* The target runs full: the move fails and keeps everything. */
static void test_full(void)
{
  if (geteuid() != 0) {
    g_test_skip("needs root to mount a small file system");
    return;
  }
  if (unshare(CLONE_NEWNS) || mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) {
    g_test_skip_printf("cannot isolate test mounts: %s", g_strerror(errno));
    return;
  }
  g_autofree char *s = fresh(disk), *d = fresh(disk);
  if (mount("small", d, "tmpfs", MS_NOSUID | MS_NODEV, "size=1m") != 0) {
    g_test_skip_printf("cannot mount a private tmpfs: %s", g_strerror(errno));
    wipe(s);
    wipe(d);
    return;
  }
  g_autofree char *data = g_strnfill(700 * 1024, 'x');
  put(s, "m/one", data);
  put(s, "m/two", data);
  g_autofree char *m = at(s, "m");
  g_autoptr(GError) e = NULL;
  file_op_free(run(OP_MOVE, m, d, NULL, NULL, &e));
  g_assert_error(e, G_IO_ERROR, G_IO_ERROR_NO_SPACE);
  g_assert_true(have(s, "m/one") && have(s, "m/two"));
  g_assert_cmpuint(count(d), ==, 0);
  g_assert_no_errno(umount(d));
  wipe(s);
  wipe(d);
}

static TroubleAnswer on_trouble(FileOp *op, const char *path, const GError *error, gboolean *all, gpointer data)
{
  Trouble *t = data;
  t->asked++;
  return t->answer;
}

/* Failing to open the directory stream must be an error, not a silent success. */
static gboolean fail_dup;
int __real_dup(int fd);
int __wrap_dup(int fd)
{
  if (fail_dup) {
    errno = EMFILE;
    return -1;
  }
  return __real_dup(fd);
}

static void test_delete_read_error(void)
{
  g_autofree char *d = fresh(disk);
  put(d, "folder/file", "keep");
  g_autofree char *folder = at(d, "folder");
  const char *paths[] = { folder, NULL };
  FileOp *op = file_op_new(OP_DELETE, paths, NULL);
  g_autoptr(GError) e = NULL;
  fail_dup = TRUE;
  gboolean ok = file_op_run(op, NULL, &e);
  fail_dup = FALSE;
  g_assert_false(ok);
  g_assert_error(e, G_IO_ERROR, G_IO_ERROR_TOO_MANY_OPEN_FILES);
  assert_text(d, "folder/file", "keep");
  file_op_free(op);
  wipe(folder);
  wipe(d);
}
static void test_delete_errors(void) { test_delete_read_error(); }

/* A socket cannot be copied: skipping it must keep it, and move the rest. */
static void trouble(const char *s, const char *d)
{
  struct stat a, b;
  put(s, "m/ok", "1");
  g_autofree char *m = at(s, "m");
  g_assert_no_errno(stat(s, &a));
  g_assert_no_errno(stat(d, &b));
  if (a.st_dev == b.st_dev)
    return;
  /* TMPDIR can be longer than a Unix socket address. */
  int dirfd = open(m, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  g_assert_no_errno(dirfd);
  struct sockaddr_un addr = { .sun_family = AF_UNIX };
  g_snprintf(addr.sun_path, sizeof addr.sun_path, "/proc/self/fd/%d/dev", dirfd);
  int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  g_assert_no_errno(fd);
  g_assert_no_errno(bind(fd, (struct sockaddr *)&addr, sizeof addr));
  close(fd);
  close(dirfd);
  const char *paths[] = { m, NULL };
  Trouble t = { TROUBLE_CANCEL, 0 };
  FileOp *op = file_op_new(OP_MOVE, paths, d);
  file_op_set_callbacks(op, NULL, on_trouble, &t);
  g_autoptr(GError) e = NULL;
  g_assert_false(file_op_run(op, NULL, &e));
  g_assert_error(e, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
  g_assert_true(have(s, "m/ok") && have(s, "m/dev"));
  file_op_free(op);
  g_clear_error(&e);

  g_autofree char *dm = at(d, "m");
  wipe(dm);
  t = (Trouble){ TROUBLE_SKIP, 0 };
  op = file_op_new(OP_MOVE, paths, d);
  file_op_set_callbacks(op, NULL, on_trouble, &t);
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_cmpint(t.asked, ==, 1);
  assert_text(d, "m/ok", "1");
  g_assert_false(have(s, "m/ok"));
  g_assert_true(have(s, "m/dev"));
  file_op_free(op);
}
static void test_trouble(void) { on_both(trouble); }

static void test_delete_links(void)
{
  g_autofree char *d = fresh(disk);
  put(d, "keep/precious", "gold");
  put(d, "victim/x", "1");
  g_autofree char *l = at(d, "victim/link"), *victim = at(d, "victim"), *ro = at(d, "victim/ro"), *keep = at(d, "keep");
  g_assert_no_errno(symlink(keep, l));
  put(d, "victim/ro/file", "1");
  g_assert_no_errno(chmod(ro, 0555));
  wipe(victim);
  assert_text(d, "keep/precious", "gold");
  /* deleting a link to a folder deletes the link */
  g_autofree char *direct = at(d, "direct");
  g_assert_no_errno(symlink("keep", direct));
  wipe(direct);
  assert_text(d, "keep/precious", "gold");
  wipe(d);
}

static void trash_on(const char *base)
{
  g_autofree char *d = fresh(base);
  put(d, "sub/50% ü\n.txt", "one");
  put(d, "sub/folder/x", "two");
  g_autofree char *a = at(d, "sub/50% ü\n.txt"), *f = at(d, "sub/folder"), *sub = at(d, "sub");
  const char *paths[] = { a, f, NULL };
  FileOp *op = file_op_new(OP_TRASH, paths, NULL);
  g_autoptr(GError) e = NULL;
  file_op_run(op, NULL, &e);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)) {
    g_test_message("%s has no trash", base);
    file_op_free(op);
    wipe(d);
    return;
  }
  g_assert_no_error(e);
  g_assert_cmpuint(count(sub), ==, 0);
  GPtrArray *res = file_op_get_results(op);
  g_assert_cmpuint(res->len, ==, 2);
  g_autofree char *orig = trash_original_path(((OpResult *)res->pdata[0])->to);
  g_autofree char *real = realpath(d, NULL), *want = at(real, "sub/50% ü\n.txt");
  g_assert_cmpstr(orig, ==, want);
  g_assert_true(trash_path_is_inside(((OpResult *)res->pdata[0])->to));

  g_autoptr(GPtrArray) items = trash_list();
  int found = 0;
  for (guint i = 0; i < items->len; i++) {
    TrashItem *t = items->pdata[i];
    if (!g_strcmp0(t->original, want)) {
      found++;
      g_assert_cmpint(ABS(t->deleted - g_get_real_time() / G_USEC_PER_SEC), <, 60);
    }
  }
  g_assert_cmpint(found, ==, 1);

  /* restoring recreates a missing folder */
  wipe(sub);
  FileOp *undo = file_op_new_pairs(OP_RESTORE, res, TRUE);
  g_assert_true(file_op_run(undo, NULL, &e));
  g_assert_no_error(e);
  assert_text(d, "sub/50% ü\n.txt", "one");
  assert_text(d, "sub/folder/x", "two");
  for (int i = 0; i < 2; i++) {
    g_autofree char *info = trash_info_path(((OpResult *)res->pdata[i])->to);
    g_assert_null(info);
  }
  file_op_free(undo);
  file_op_free(op);

  /* restoring does not overwrite what took the place */
  g_autofree char *left = NULL;
  for (int i = 0; i < 2; i++) {
    put(d, "again", i ? "second" : "first");
    g_autofree char *again = at(d, "again");
    op = file_op_new(OP_TRASH, (const char *[]){ again, NULL }, NULL);
    g_assert_true(file_op_run(op, NULL, &e));
    if (!i) {
      g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
      OpResult *item = g_ptr_array_index(file_op_get_results(op), 0);
      left = g_strdup(item->to);
    } else {
      put(d, "again", "newer");
      undo = file_op_new_pairs(OP_RESTORE, file_op_get_results(op), TRUE);
      Answer ans = { CONFLICT_KEEP_BOTH };
      file_op_set_callbacks(undo, on_conflict, NULL, &ans);
      g_assert_true(file_op_run(undo, NULL, &e));
      assert_text(d, "again", "newer");
      assert_text(d, "again (2)", "second");
      file_op_free(undo);
    }
    file_op_free(op);
  }
  /* Empty only the item we created, even on a shared trash volume. */
  g_autofree char *info = trash_info_path(left);
  g_assert_nonnull(info);
  wipe(left);
  g_assert_false(g_file_test(info, G_FILE_TEST_EXISTS));
  wipe(d);
}
static void test_trash(void)
{
  trash_on(disk);
  if (shm)
    trash_on(shm);
}

/* Trashing many items scans mounts once, flushes the metadata once with
 * syncfs(), and removes no source when that flush fails. */
static void test_trash_batch(void)
{
  g_autofree char *trash = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
  g_autofree char *infos = g_build_filename(trash, "info", NULL);
  guint info_before = count(infos);

  g_autofree char *d = fresh(disk);
  GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("many/f%02d", i);
    put(d, rel, "data");
    g_ptr_array_add(paths, at(d, rel));
  }
  g_ptr_array_add(paths, NULL);
  mount_scans = fsync_calls = syncfs_calls = 0;
  FileOp *op = file_op_new(OP_TRASH, (const char *const *)paths->pdata, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  g_assert_cmpint(mount_scans, ==, 1);
  g_assert_cmpint(fsync_calls, ==, 0);
  g_assert_cmpint(syncfs_calls, ==, 1);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 40);
  for (guint i = 0; i < 40; i++) {
    OpResult *r = g_ptr_array_index(file_op_get_results(op), i);
    g_autofree char *name = g_path_get_basename(r->to);
    g_autofree char *info_name = g_strconcat(name, ".trashinfo", NULL);
    g_autofree char *info = g_build_filename(infos, info_name, NULL);
    g_assert_true(g_file_test(r->to, G_FILE_TEST_EXISTS));
    g_assert_true(g_file_test(info, G_FILE_TEST_IS_REGULAR));
  }
  g_autofree char *many = at(d, "many");
  g_assert_cmpuint(count(many), ==, 0);

  FileOp *undo = file_op_new_pairs(OP_RESTORE, file_op_get_results(op), TRUE);
  g_assert_true(file_op_run(undo, NULL, &e));
  g_assert_no_error(e);
  file_op_free(undo);
  file_op_free(op);
  g_assert_cmpuint(count(many), ==, 40);
  g_assert_cmpuint(count(infos), ==, info_before);
  wipe(many);
  wipe(d);
  g_ptr_array_unref(paths);

  /* A failed flush leaves every source and removes the reserved info files. */
  g_autofree char *d2 = fresh(disk);
  GPtrArray *paths2 = g_ptr_array_new_with_free_func(g_free);
  for (int i = 0; i < 40; i++) {
    g_autofree char *rel = g_strdup_printf("fail/f%02d", i);
    put(d2, rel, "keep");
    g_ptr_array_add(paths2, at(d2, rel));
  }
  g_ptr_array_add(paths2, NULL);
  info_before = count(infos);
  mount_scans = fsync_calls = syncfs_calls = 0;
  fail_syncfs = TRUE;
  op = file_op_new(OP_TRASH, (const char *const *)paths2->pdata, NULL);
  g_assert_false(file_op_run(op, NULL, &e));
  fail_syncfs = FALSE;
  g_assert_error(e, G_IO_ERROR, (int)g_io_error_from_errno(EIO));
  g_assert_cmpint(mount_scans, ==, 1);
  g_assert_cmpint(fsync_calls, ==, 0);
  g_assert_cmpint(syncfs_calls, ==, 1);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 0);
  g_autofree char *fail = at(d2, "fail");
  g_assert_cmpuint(count(fail), ==, 40);
  g_assert_cmpuint(count(infos), ==, info_before);
  file_op_free(op);
  g_clear_error(&e);
  wipe(fail);
  wipe(d2);
  g_ptr_array_unref(paths2);
}
static void test_trash_sync(void) { test_trash_batch(); }

/* A cached trash directory is revalidated for every item: replacing files/
 * with a link to another directory must not move later items outside Trash. */
static void test_trash_identity(void)
{
  g_autofree char *trash = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
  g_autofree char *files = g_build_filename(trash, "files", NULL);
  g_autofree char *infos = g_build_filename(trash, "info", NULL);
  g_assert_no_errno(g_mkdir_with_parents(files, 0700));
  g_assert_no_errno(g_mkdir_with_parents(infos, 0700));
  g_autofree char *d = fresh(disk);
  put(d, "pair/a", "A");
  put(d, "pair/b", "B");
  g_autofree char *pa = at(d, "pair/a"), *pb = at(d, "pair/b");
  g_autofree char *outside = g_build_filename(d, "outside", NULL);
  g_assert_no_errno(g_mkdir(outside, 0700));
  g_autofree char *backup = g_build_filename(trash, "files.identity-test", NULL);
  g_assert_false(g_file_test(backup, G_FILE_TEST_EXISTS));

  g_autoptr(GCancellable) c = g_cancellable_new();
  swap_files_path = files;
  swap_backup_path = backup;
  swap_outside_path = outside;
  swap_files_target = c;
  swap_files_at = 2;
  swap_files_calls = 0;
  swap_files_done = FALSE;
  const char *paths[] = { pa, pb, NULL };
  FileOp *op = file_op_new(OP_TRASH, paths, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_false(file_op_run(op, c, &e));
  swap_files_target = NULL;
  swap_files_at = 0;
  swap_files_path = swap_backup_path = swap_outside_path = NULL;

  g_assert_true(swap_files_done);
  g_assert_nonnull(e);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
  assert_text(d, "pair/b", "B");
  g_assert_false(have(outside, "b"));
  g_autofree char *info_b = g_build_filename(infos, "b.trashinfo", NULL);
  g_assert_false(g_file_test(info_b, G_FILE_TEST_EXISTS));

  /* Put the real files directory back and remove the item that was moved. */
  g_assert_no_errno(g_unlink(files));
  g_assert_no_errno(rename(backup, files));
  OpResult *moved = g_ptr_array_index(file_op_get_results(op), 0);
  g_autofree char *moved_to = g_strdup(moved->to);
  g_autofree char *moved_info = trash_info_path(moved_to);
  g_assert_nonnull(moved_info);
  wipe(moved_to);
  g_assert_false(g_file_test(moved_info, G_FILE_TEST_EXISTS));
  file_op_free(op);
  g_clear_error(&e);
  wipe(d);
}

/* Cancelling during a batched metadata flush stops before the next source is
 * moved; only the already committed item stays in the trash. */
static void test_trash_cancel(void)
{
  g_autofree char *trash = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
  g_autofree char *infos = g_build_filename(trash, "info", NULL);
  guint info_before = count(infos);
  put(trash, "files/collide", "old");
  g_autofree char *old = at(trash, "files/collide");
  g_autofree char *d = fresh(disk);
  GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
  put(d, "collide", "new");
  g_ptr_array_add(paths, at(d, "collide"));
  for (int i = 0; i < 39; i++) {
    g_autofree char *rel = g_strdup_printf("rest/f%02d", i);
    put(d, rel, "keep");
    g_ptr_array_add(paths, at(d, rel));
  }
  g_ptr_array_add(paths, NULL);

  g_autoptr(GCancellable) c = g_cancellable_new();
  fsync_calls = syncfs_calls = 0;
  fail_syncfs = FALSE;
  cancel_in_fsync = c;
  FileOp *op = file_op_new(OP_TRASH, (const char *const *)paths->pdata, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_false(file_op_run(op, c, &e));
  cancel_in_fsync = NULL;
  g_assert_error(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_assert_cmpint(fsync_calls, ==, 1);
  g_assert_cmpint(syncfs_calls, ==, 1);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
  OpResult *moved = g_ptr_array_index(file_op_get_results(op), 0);
  g_assert_true(g_str_has_suffix(moved->to, "/collide.2"));
  g_assert_false(have(d, "collide"));
  g_autofree char *rest = at(d, "rest");
  g_assert_cmpuint(count(rest), ==, 39);
  g_assert_cmpuint(count(infos), ==, info_before + 1);

  g_autofree char *moved_to = g_strdup(moved->to);
  wipe(moved_to);
  wipe(old);
  file_op_free(op);
  g_clear_error(&e);
  wipe(rest);
  wipe(d);
  g_ptr_array_unref(paths);
  g_assert_cmpuint(count(infos), ==, info_before);
}

/* Small trash operations keep the per-file fsync flush. */
static void test_trash_small_sync(void)
{
  g_autofree char *d = fresh(disk);
  put(d, "one/file", "data");
  g_autofree char *path = at(d, "one/file");
  mount_scans = fsync_calls = syncfs_calls = 0;
  const char *paths[] = { path, NULL };
  FileOp *op = file_op_new(OP_TRASH, paths, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  g_assert_cmpint(mount_scans, ==, 1);
  g_assert_cmpint(fsync_calls, ==, 1);
  g_assert_cmpint(syncfs_calls, ==, 0);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
  g_autofree char *trashed = g_strdup(((OpResult *)g_ptr_array_index(file_op_get_results(op), 0))->to);
  file_op_free(op);
  wipe(trashed);
  g_autofree char *one = at(d, "one");
  wipe(one);
  wipe(d);
}

/* A file already at the destination without metadata is skipped, also in a batch. */
static void test_trash_collision(void)
{
  g_autofree char *trash = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
  g_autofree char *files = g_build_filename(trash, "files", NULL);
  g_autofree char *info_dir = g_build_filename(trash, "info", NULL);
  guint info_before = count(info_dir);
  put(trash, "files/collide", "old");
  g_autofree char *d = fresh(disk);
  GPtrArray *paths = g_ptr_array_new_with_free_func(g_free);
  put(d, "collide", "new");
  g_ptr_array_add(paths, at(d, "collide"));
  for (int i = 0; i < 39; i++) {
    g_autofree char *rel = g_strdup_printf("c/f%02d", i);
    put(d, rel, "data");
    g_ptr_array_add(paths, at(d, rel));
  }
  g_ptr_array_add(paths, NULL);
  FileOp *op = file_op_new(OP_TRASH, (const char *const *)paths->pdata, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 40);
  int renamed = 0;
  for (guint i = 0; i < file_op_get_results(op)->len; i++) {
    OpResult *r = g_ptr_array_index(file_op_get_results(op), i);
    if (g_str_has_suffix(r->to, "/collide.2"))
      renamed++;
  }
  g_assert_cmpint(renamed, ==, 1);
  assert_text(trash, "files/collide", "old");
  g_autofree char *old = at(trash, "files/collide");
  g_assert_null(trash_info_path(old));

  FileOp *undo = file_op_new_pairs(OP_RESTORE, file_op_get_results(op), TRUE);
  g_assert_true(file_op_run(undo, NULL, &e));
  g_assert_no_error(e);
  file_op_free(undo);
  file_op_free(op);
  assert_text(d, "collide", "new");
  g_assert_cmpuint(count(info_dir), ==, info_before);
  wipe(old);
  wipe(d);
  g_ptr_array_unref(paths);
}

/* Trashing a symlink moves the link and never its target. */
static void test_trash_symlink(void)
{
  g_autofree char *d = fresh(disk);
  put(d, "keep/precious", "gold");
  g_autofree char *link = at(d, "link");
  g_assert_no_errno(symlink("keep", link));
  const char *paths[] = { link, NULL };
  FileOp *op = file_op_new(OP_TRASH, paths, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
  g_autofree char *trashed = g_strdup(((OpResult *)g_ptr_array_index(file_op_get_results(op), 0))->to);
  struct stat st;
  g_assert_no_errno(lstat(trashed, &st));
  g_assert_true(S_ISLNK(st.st_mode));
  g_autofree char *target = g_file_read_link(trashed, NULL);
  g_assert_cmpstr(target, ==, "keep");
  assert_text(d, "keep/precious", "gold");
  file_op_free(op);
  wipe(trashed);
  g_autofree char *keep = at(d, "keep");
  wipe(keep);
  wipe(d);
}

static void test_ordinary_files_folder(void)
{
  g_autofree char *d = fresh(disk), *item = at(d, "files/note");
  const char *info = "[Trash Info]\nPath=/old/note\n";
  put(d, "files/note", "mine");
  put(d, "info/note.trashinfo", info);
  wipe(item);
  assert_text(d, "info/note.trashinfo", info);
  g_assert_null(trash_info_path(item));
  g_assert_null(trash_original_path(item));
  wipe(d);
}

/* Metadata must be a plain, small file: never follow a link to read it. */
static void test_trash_info_links(void)
{
  g_autofree char *home = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
  g_autofree char *files = g_build_filename(home, "files", NULL);
  g_autofree char *infos = g_build_filename(home, "info", NULL);
  g_assert_no_errno(g_mkdir_with_parents(files, 0700));
  g_assert_no_errno(g_mkdir_with_parents(infos, 0700));
  put(home, "files/linked-item", "data");
  put(home, "outside.info", "[Trash Info]\nPath=/home/user/evil\nDeletionDate=2026-01-01T00:00:00\n");
  g_autofree char *outside = g_build_filename(home, "outside.info", NULL);
  g_autofree char *info = g_build_filename(infos, "linked-item.trashinfo", NULL);
  g_assert_no_errno(symlink(outside, info));
  g_autofree char *item = g_build_filename(files, "linked-item", NULL);
  g_assert_null(trash_original_path(item));
  g_assert_no_errno(g_unlink(info));
  g_assert_no_errno(g_unlink(outside));
  wipe(item);
}

/* A project folder named like a drive's trash folder is not the trash. */
static void test_trash_like_folder(void)
{
  g_autofree char *d = fresh(disk);
  g_autofree char *own = g_strdup_printf(".Trash-%u", (unsigned)getuid());
  g_autofree char *folder = g_build_filename(d, own, NULL);
  g_autofree char *inside = g_build_filename(folder, "note", NULL);
  g_assert_no_errno(g_mkdir(folder, 0755));
  g_assert_true(g_file_set_contents(inside, "mine", -1, NULL));
  g_assert_false(trash_path_is_inside(inside));

  const char *paths[] = { folder, NULL };
  FileOp *op = file_op_new(OP_TRASH, paths, NULL);
  g_autoptr(GError) e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  g_assert_cmpuint(file_op_get_results(op)->len, ==, 1);
  g_assert_false(have(d, own));
  g_autofree char *trashed = g_strdup(((OpResult *)g_ptr_array_index(file_op_get_results(op), 0))->to);
  g_assert_true(trash_path_is_inside(trashed));
  file_op_free(op);
  wipe(trashed);
  wipe(d);
}

/* Paths in metadata are interpreted only for the kind of trash folder that
 * contains them: home metadata is absolute, drive metadata is relative. */
static void test_trash_info_paths(void)
{
  g_autofree char *home = g_build_filename(g_get_user_data_dir(), "Trash", NULL);
  g_autofree char *home_files = g_build_filename(home, "files", NULL);
  g_assert_no_errno(g_mkdir_with_parents(home_files, 0700));

  put(home, "files/relative-item", "data");
  put(home, "info/relative-item.trashinfo",
      "[Trash Info]\nPath=tmp/escape\nDeletionDate=2026-01-01T00:00:00\n");
  g_autofree char *home_item = g_build_filename(home_files, "relative-item", NULL);
  g_assert_nonnull(trash_info_path(home_item));
  g_assert_null(trash_original_path(home_item));
  wipe(home_item);

  if (shm) {
    g_autofree char *own = g_strdup_printf(".Trash-%u", (unsigned)getuid());
    g_autofree char *trash = g_build_filename("/dev/shm", own, NULL);
    g_autofree char *files = g_build_filename(trash, "files", NULL);
    g_assert_no_errno(g_mkdir_with_parents(files, 0700));
    put(trash, "files/absolute-item", "data");
    put(trash, "info/absolute-item.trashinfo",
        "[Trash Info]\nPath=/etc/passwd\nDeletionDate=2026-01-01T00:00:00\n");
    g_autofree char *item = g_build_filename(files, "absolute-item", NULL);
    g_assert_null(trash_original_path(item));
    wipe(item);

    put(trash, "files/escaped-item", "data");
    put(trash, "info/escaped-item.trashinfo",
        "[Trash Info]\nPath=../../escape\nDeletionDate=2026-01-01T00:00:00\n");
    g_autofree char *escaped = g_build_filename(files, "escaped-item", NULL);
    g_assert_null(trash_original_path(escaped));
    wipe(escaped);
  }
}

static void test_trash_matching(void)
{
  TrashItem item = { .path = "/trash/files/Todo.txt", .original = "/home/user/Café notes.TXT" };
  g_assert_true(trash_item_matches(&item, NULL));
  g_assert_true(trash_item_matches(&item, ""));
  g_assert_true(trash_item_matches(&item, "CAFÉ"));
  g_assert_true(trash_item_matches(&item, "Cafe\xcc\x81 notes"));
  g_assert_false(trash_item_matches(&item, "Todo"));
  TrashItem unnamed = { .path = "/trash/files/report.PDF", .original = NULL };
  g_assert_true(trash_item_matches(&unnamed, "REPORT"));
  g_assert_false(trash_item_matches(&unnamed, "todo"));
}

static void test_names(void)
{
  g_autofree char *d = fresh(disk);
  g_autoptr(GError) e = NULL;
  g_assert_nonnull(ops_name_problem(""));
  g_assert_nonnull(ops_name_problem(".."));
  g_assert_nonnull(ops_name_problem("a/b"));
  g_assert_null(ops_name_problem("-rf *"));
  g_autofree char *a = ops_create(d, "New folder", TRUE, &e), *b = ops_create(d, "New folder", TRUE, &e);
  g_autofree char *want = at(d, "New folder (2)");
  g_assert_cmpstr(b, ==, want);
  put(d, "f", "1");
  g_autofree char *f = at(d, "f");
  g_assert_null(ops_rename(f, "New folder", &e));
  g_assert_error(e, G_IO_ERROR, G_IO_ERROR_EXISTS);
  g_clear_error(&e);
  g_autofree char *r = ops_rename(f, "g", &e);
  g_assert_no_error(e);
  assert_text(d, "g", "1");
  /* names at the limit of 255 bytes */
  g_autofree char *stem = g_strnfill(253, 'u'), *longest = g_strconcat(stem, "é", NULL);
  g_autofree char *longest_path = at(d, longest);
  int fd = open(longest_path, O_CREAT | O_WRONLY, 0644);
  g_assert_no_errno(fd);
  close(fd);
  g_autofree char *free_name = ops_free_name(d, longest), *base = g_path_get_basename(free_name);
  g_assert_cmpuint(strlen(base), <=, 255);
  g_assert_true(g_utf8_validate(base, -1, NULL));
  wipe(d);
}

/* Copying a named pipe over an existing file follows the conflict answer. */
static void fifo_replace(const char *s, const char *d)
{
  put(d, "pipe", "old");
  g_autofree char *pipe = at(s, "pipe"), *target = at(d, "pipe");
  g_assert_no_errno(mkfifo(pipe, 0600));
  g_assert_no_errno(chmod(pipe, 0666));
  Answer a = { CONFLICT_REPLACE };
  run_ok(OP_COPY, pipe, d, &a);
  struct stat st;
  g_assert_no_errno(lstat(target, &st));
  g_assert_true(S_ISFIFO(st.st_mode));
  g_assert_cmpint(st.st_mode & 0777, ==, 0666);
  g_assert_true(have(s, "pipe"));
  wipe(pipe);
  wipe(target);
}
static void test_fifo_replace(void) { on_both(fifo_replace); }

/* Metadata-only copies must not open either end of a pipe. */
static void fifo_modes(const char *s, const char *d)
{
  g_autofree char *pipe = at(s, "pipe"), *target = at(d, "pipe");
  const struct timespec times[] = { { 1000000000, 123000000 }, { 1000000001, 456000000 } };
  Answer a = { CONFLICT_REPLACE };
  for (int move = 0; move <= 1; move++) {
    put(d, "pipe", "old");
    g_assert_no_errno(mkfifo(pipe, 0600));
    g_assert_no_errno(chmod(pipe, 0222));
    g_assert_no_errno(utimensat(AT_FDCWD, pipe, times, 0));
    mode_t mask = umask(0022);
    run_ok(move ? OP_MOVE : OP_COPY, pipe, d, &a);
    umask(mask);
    struct stat st;
    g_assert_no_errno(lstat(target, &st));
    g_assert_true(S_ISFIFO(st.st_mode));
    g_assert_cmpint(st.st_mode & 0777, ==, 0222);
    g_assert_cmpint(st.st_atim.tv_sec, ==, times[0].tv_sec);
    g_assert_cmpint(st.st_atim.tv_nsec, ==, times[0].tv_nsec);
    g_assert_cmpint(st.st_mtim.tv_sec, ==, times[1].tv_sec);
    g_assert_cmpint(st.st_mtim.tv_nsec, ==, times[1].tv_nsec);
    g_assert_cmpint(have(s, "pipe"), ==, !move);
    if (!move)
      wipe(pipe);
    wipe(target);
  }
}
static void test_fifo_modes(void) { on_both(fifo_modes); }

static gboolean fail_fifo_time;
int __real_utimensat(int, const char *, const struct timespec [2], int);
int __wrap_utimensat(int fd, const char *name, const struct timespec ts[2], int flags)
{
  if (fail_fifo_time && (flags & AT_EMPTY_PATH) && !*name) {
    errno = EIO;
    return -1;
  }
  return __real_utimensat(fd, name, ts, flags);
}

static void fifo_rollback(const char *s, const char *d)
{
  struct stat a, b;
  g_assert_no_errno(stat(s, &a));
  g_assert_no_errno(stat(d, &b));
  g_autofree char *pipe = at(s, "pipe");
  g_assert_no_errno(mkfifo(pipe, 0600));
  put(d, "pipe", "keep this");
  Answer ans = { CONFLICT_REPLACE };
  g_autoptr(GError) e = NULL;
  fail_fifo_time = TRUE;
  file_op_free(run(a.st_dev == b.st_dev ? OP_COPY : OP_MOVE, pipe, d, &ans, NULL, &e));
  fail_fifo_time = FALSE;
  g_assert_error(e, G_IO_ERROR, (int)g_io_error_from_errno(EIO));
  g_assert_true(have(s, "pipe"));
  assert_text(d, "pipe", "keep this");
  g_assert_cmpuint(count(d), ==, 1);  /* no staging file remains */
}
static void test_fifo_rollback(void) { on_both(fifo_rollback); }

/* The ACL wire format is little-endian: version, then tag/perm and ID pairs.
 * Use a mapped ID so this also works inside a single-ID user namespace. */
static void test_fifo_acl(void)
{
  g_autofree char *s = fresh(disk), *d = fresh(disk), *pipe = at(s, "pipe"), *target = at(d, "pipe");
  const char access[] = "system.posix_acl_access";
  const guint32 acl[] = {
    GUINT32_TO_LE(2),
    GUINT32_TO_LE(ACL_USER_OBJ | (2u << 16)), G_MAXUINT32,
    GUINT32_TO_LE(ACL_USER | (2u << 16)), GUINT32_TO_LE(geteuid()),
    GUINT32_TO_LE(ACL_GROUP_OBJ | (2u << 16)), G_MAXUINT32,
    GUINT32_TO_LE(ACL_MASK | (2u << 16)), G_MAXUINT32,
    GUINT32_TO_LE(ACL_OTHER | (2u << 16)), G_MAXUINT32,
  };
  g_assert_no_errno(mkfifo(pipe, 0600));
  if (setxattr(pipe, access, acl, sizeof acl, 0) && errno == EOPNOTSUPP) {
    g_test_skip("this file system has no POSIX ACLs");
  } else {
    guint32 got[G_N_ELEMENTS(acl)];
    /* No inherited ACL at the destination: the source ACL must supply it. */
    g_assert_cmpint(getxattr(pipe, access, got, sizeof got), ==, sizeof got);
    run_ok(OP_COPY, pipe, d, NULL);
    g_assert_cmpint(getxattr(target, access, got, sizeof got), ==, sizeof got);
    g_assert_cmpmem(got, sizeof got, acl, sizeof acl);
    /* Conversely a default ACL on the destination folder must not grant
     * access that the source did not have. */
    g_assert_no_errno(removexattr(pipe, access));
    g_assert_no_errno(setxattr(d, "system.posix_acl_default", acl, sizeof acl, 0));
    Answer a = { CONFLICT_REPLACE };
    run_ok(OP_COPY, pipe, d, &a);
    g_assert_cmpint(getxattr(target, access, got, sizeof got), ==, -1);
    g_assert_cmpint(errno, ==, ENODATA);
  }
  wipe(s);
  wipe(d);
}

static void test_xattr(void)
{
  g_autofree char *d = fresh(disk), *sub = at(d, "sub"), *f = at(d, "f"), *t = at(d, "sub/f");
  put(d, "f", "1");
  g_assert_no_errno(g_mkdir(sub, 0755));
  if (setxattr(f, "user.test", "v", 1, 0) == 0) {
    char v[4];
    run_ok(OP_COPY, f, sub, NULL);
    g_assert_cmpint(getxattr(t, "user.test", v, sizeof v), ==, 1);
  } else {
    g_test_skip("no extended attributes here");
  }
  wipe(d);
}

int main(int argc, char **argv)
{
  root = g_strdup_printf("%s/andesite-ops-XXXXXX", g_getenv("ANDESITE_TEST_DIR") ? g_getenv("ANDESITE_TEST_DIR") : g_get_tmp_dir());
  g_assert_nonnull(g_mkdtemp(root));
  disk = at(root, "disk");
  g_assert_no_errno(g_mkdir(disk, 0755));
  g_autofree char *data = at(root, "data");
  g_setenv("XDG_DATA_HOME", data, TRUE);
  g_test_init(&argc, &argv, NULL);
  struct stat a, b;
  if (!stat("/dev/shm", &a) && !stat(disk, &b) && a.st_dev != b.st_dev) {
    shm = g_strdup("/dev/shm/andesite-ops-XXXXXX");
    if (!g_mkdtemp(shm))
      g_clear_pointer(&shm, g_free);
  }
  g_test_message("second file system: %s", shm ? shm : "none");
  g_test_add_func("/ops/copy", test_copy);
  g_test_add_func("/ops/move", test_move);
  g_test_add_func("/ops/conflicts", test_conflicts);
  g_test_add_func("/ops/merge", test_merge);
  g_test_add_func("/ops/merge-skipping", test_merge_skipping);
  g_test_add_func("/ops/same-place", test_same_place);
  g_test_add_func("/ops/into-itself", test_into_itself);
  g_test_add_func("/ops/cancel", test_cancel);
  g_test_add_func("/ops/sync-error", test_sync_error);
  g_test_add_func("/ops/cancel-fsync", test_cancel_fsync);
  g_test_add_func("/ops/batch-sync", test_batch_sync);
  g_test_add_func("/ops/full", test_full);
  g_test_add_func("/ops/trouble", test_trouble);
  g_test_add_func("/ops/delete-links", test_delete_links);
  g_test_add_func("/ops/delete-read-errors", test_delete_errors);
  g_test_add_func("/ops/trash", test_trash);
  g_test_add_func("/ops/trash-sync", test_trash_sync);
  g_test_add_func("/ops/trash-identity", test_trash_identity);
  g_test_add_func("/ops/trash-cancel", test_trash_cancel);
  g_test_add_func("/ops/trash-small-sync", test_trash_small_sync);
  g_test_add_func("/ops/trash-collision", test_trash_collision);
  g_test_add_func("/ops/trash-symlink", test_trash_symlink);
  g_test_add_func("/ops/fifo-replace", test_fifo_replace);
  g_test_add_func("/ops/fifo-modes", test_fifo_modes);
  g_test_add_func("/ops/fifo-acl", test_fifo_acl);
  g_test_add_func("/ops/fifo-rollback", test_fifo_rollback);
  g_test_add_func("/ops/ordinary-files-folder", test_ordinary_files_folder);
  g_test_add_func("/ops/trash-like-folder", test_trash_like_folder);
  g_test_add_func("/ops/trash-info-paths", test_trash_info_paths);
  g_test_add_func("/ops/trash-info-links", test_trash_info_links);
  g_test_add_func("/ops/trash-matching", test_trash_matching);
  g_test_add_func("/ops/names", test_names);
  g_test_add_func("/ops/xattr", test_xattr);
  int rc = g_test_run();
  wipe(root);
  if (shm)
    wipe(shm);
  return rc;
}
