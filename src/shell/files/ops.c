#include "ops.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <mntent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <sys/xattr.h>
#include <unistd.h>

#ifndef RENAME_NOREPLACE
#define RENAME_NOREPLACE 1
#endif

/* What a copied directory tree consisted of, so that a move deletes exactly
 * what it copied and nothing that appeared since. */
typedef struct {
  char  *path;
  dev_t  dev;
  ino_t  ino;
  gint64 size;
  struct timespec mtime;
  gboolean dir;
} Copied;

/* A move that copies many items flushes the destination file system once with
 * syncfs() before removing any source, instead of one fsync() per file. On a
 * journaling file system each fsync() commits the journal, so thousands of
 * small files take seconds; one syncfs() takes milliseconds. Small moves keep
 * the per-file flush so that they do not wait for unrelated writes. */
#define SYNC_BATCH_ITEMS 32
#define SYNC_PENDING_FLUSH 256

typedef struct {
  char *from, *to, *first;
  gboolean clean, existed;
  GPtrArray *copied;     /* of Copied */
} PendingCopy;

typedef struct {
  dev_t dev;
  ino_t ino;
  uid_t uid;
  gboolean valid;
} DirStamp;

typedef struct {
  char *root, *files, *infos;
  gboolean ready, require_owner;
  DirStamp root_stamp, files_stamp, infos_stamp;
} TrashDir;

typedef struct {
  char *from, *full, *to, *info, *text;
  TrashDir *dir;
  guint n;
} PendingTrash;

struct _FileOp {
  OpKind kind;
  GPtrArray *todo;       /* OpResult; to may be NULL */
  char *dest;
  OpConflictFunc conflict;
  OpTroubleFunc trouble;
  gpointer data;
  GCancellable *cancellable;
  GPtrArray *results;
  guint skipped;
  ConflictAnswer always_files, always_dirs;
  gboolean has_always_files, has_always_dirs, always_skip_trouble;
  GMutex lock;
  OpProgress progress;
  gboolean batch_sync;   /* sync once for the whole move */
  GPtrArray *pending;    /* PendingCopy, copied but source not removed yet */
  GPtrArray *pending_trash; /* PendingTrash, metadata written, source not moved yet */
  GPtrArray *trash_cache;   /* TrashDir usable during this operation */
  GPtrArray *trash_roots;   /* char* trash roots for inside checks */
  gboolean trash_roots_loaded;
  gboolean home_trash_checked, home_trash_ok;
  dev_t home_trash_dev;
  char *home_trash_path;
  TrashDir *home_trash_dir;
  GHashTable *trash_by_top; /* top directory -> TrashDir */
};

static void op_result_free(OpResult *r)
{
  g_free(r->from);
  g_free(r->to);
  g_free(r);
}

static OpResult *op_result_new(const char *from, const char *to)
{
  OpResult *r = g_new0(OpResult, 1);
  r->from = g_strdup(from);
  r->to = g_strdup(to);
  return r;
}

static void copied_free(Copied *c)
{
  g_free(c->path);
  g_free(c);
}

static FileOp *op_alloc(OpKind kind)
{
  FileOp *op = g_new0(FileOp, 1);
  op->kind = kind;
  op->todo = g_ptr_array_new_with_free_func((GDestroyNotify)op_result_free);
  op->results = g_ptr_array_new_with_free_func((GDestroyNotify)op_result_free);
  if (kind == OP_TRASH) {
    op->trash_cache = g_ptr_array_new();
    op->trash_roots = g_ptr_array_new_with_free_func(g_free);
  }
  g_mutex_init(&op->lock);
  return op;
}

/* Without trailing slashes, "." or "..", but links stay as they are. */
static char *clean_path(const char *path)
{
  return g_canonicalize_filename(path, "/");
}

FileOp *file_op_new(OpKind kind, const char *const *paths, const char *dest_dir)
{
  FileOp *op = op_alloc(kind);
  op->dest = dest_dir ? clean_path(dest_dir) : NULL;
  for (; *paths; paths++) {
    g_autofree char *p = clean_path(*paths);
    g_ptr_array_add(op->todo, op_result_new(p, NULL));
  }
  return op;
}

FileOp *file_op_new_pairs(OpKind kind, GPtrArray *results, gboolean reverse)
{
  FileOp *op = op_alloc(kind);
  for (guint i = 0; i < results->len; i++) {
    /* In reverse order, so that nested items come back before what holds them. */
    OpResult *r = results->pdata[reverse ? results->len - 1 - i : i];
    g_ptr_array_add(op->todo, reverse ? op_result_new(r->to, r->from) : op_result_new(r->from, r->to));
  }
  return op;
}

static void pending_free(PendingCopy *p)
{
  g_free(p->from);
  g_free(p->to);
  g_free(p->first);
  g_ptr_array_unref(p->copied);
  g_free(p);
}

static void pending_trash_free(PendingTrash *p)
{
  g_free(p->from);
  g_free(p->full);
  g_free(p->to);
  g_free(p->info);
  g_free(p->text);
  g_free(p);
}

static void trash_dir_free(TrashDir *d)
{
  g_free(d->root);
  g_free(d->files);
  g_free(d->infos);
  g_free(d);
}

void file_op_free(FileOp *op)
{
  if (!op)
    return;
  g_ptr_array_unref(op->todo);
  g_ptr_array_unref(op->results);
  g_clear_pointer(&op->pending, g_ptr_array_unref);
  g_clear_pointer(&op->pending_trash, g_ptr_array_unref);
  if (op->trash_cache) {
    for (guint i = 0; i < op->trash_cache->len; i++)
      trash_dir_free(op->trash_cache->pdata[i]);
    g_ptr_array_unref(op->trash_cache);
  }
  g_clear_pointer(&op->trash_roots, g_ptr_array_unref);
  g_clear_pointer(&op->trash_by_top, g_hash_table_destroy);
  g_free(op->home_trash_path);
  g_mutex_clear(&op->lock);
  g_free(op->dest);
  g_free(op);
}

void file_op_set_callbacks(FileOp *op, OpConflictFunc conflict, OpTroubleFunc trouble, gpointer data)
{
  op->conflict = conflict;
  op->trouble = trouble;
  op->data = data;
}

OpKind file_op_get_kind(FileOp *op) { return op->kind; }
const char *file_op_get_dest(FileOp *op) { return op->dest; }
guint file_op_get_count(FileOp *op) { return op->todo->len; }
GPtrArray *file_op_get_results(FileOp *op) { return op->results; }
guint file_op_get_skipped(FileOp *op) { return op->skipped; }

char **file_op_dup_paths(FileOp *op)
{
  char **paths = g_new0(char *, op->todo->len + 1);
  for (guint i = 0; i < op->todo->len; i++)
    paths[i] = g_strdup(((OpResult *)op->todo->pdata[i])->from);
  return paths;
}

void file_op_get_progress(FileOp *op, OpProgress *progress)
{
  g_mutex_lock(&op->lock);
  *progress = op->progress;
  g_mutex_unlock(&op->lock);
}

static void progress_name(FileOp *op, const char *path)
{
  g_autofree char *name = g_filename_display_basename(path);
  g_mutex_lock(&op->lock);
  g_strlcpy(op->progress.current, name, sizeof op->progress.current);
  g_mutex_unlock(&op->lock);
  /* g_strlcpy may have cut a character in two */
  const char *end;
  if (!g_utf8_validate(op->progress.current, -1, &end)) {
    g_mutex_lock(&op->lock);
    op->progress.current[end - op->progress.current] = 0;
    g_mutex_unlock(&op->lock);
  }
}

static void progress_add(FileOp *op, guint64 bytes, guint64 items)
{
  g_mutex_lock(&op->lock);
  op->progress.bytes_done += bytes;
  op->progress.items_done += items;
  g_mutex_unlock(&op->lock);
}

static gboolean fail(GError **error, int e, const char *path, const char *what)
{
  const char *home = g_get_home_dir();
  size_t n = strlen(home);
  g_autofree char *full = g_filename_display_name(path);
  g_autofree char *name = !strncmp(path, home, n) && path[n] == '/' ? g_strconcat("~", full + n, NULL) : g_strdup(full);
  g_set_error(error, G_IO_ERROR, g_io_error_from_errno(e), "%s “%s”: %s", what, name, g_strerror(e));
  return FALSE;
}

static gboolean is_cancelled(const GError *e)
{
  return g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
}

/* --- Names --------------------------------------------------------------- */

const char *ops_name_problem(const char *name)
{
  if (!*name)
    return "A name cannot be empty";
  if (!strcmp(name, ".") || !strcmp(name, ".."))
    return "This name is reserved";
  if (strchr(name, '/'))
    return "A name cannot contain “/”";
  if (strlen(name) > 255)
    return "This name is too long";
  return NULL;
}

static gboolean exists(const char *path)
{
  struct stat st;
  return lstat(path, &st) == 0 || errno != ENOENT;
}

/* The start of the extension: "a.tar.gz" -> ".tar.gz", ".bashrc" -> "". */
static const char *extension(const char *name)
{
  const char *dot = strrchr(name, '.');
  if (!dot || dot == name || strchr(dot, ' ') || strlen(dot) > 8)
    return name + strlen(name);
  if (dot - name > 4 && !strncmp(dot - 4, ".tar", 4))
    return dot - 4;
  return dot;
}

char *ops_free_name(const char *dir, const char *name)
{
  char *path = g_build_filename(dir, name, NULL);
  if (!exists(path))
    return path;
  const char *ext = extension(name);
  g_autofree char *stem = g_strndup(name, ext - name);
  int n = 2;
  /* "a (2)" becomes "a (3)", not "a (2) (2)" */
  char *open = strrchr(stem, '(');
  if (open && open > stem && open[-1] == ' ') {
    char *end;
    long v = strtol(open + 1, &end, 10);
    if (end > open + 1 && !strcmp(end, ")") && v > 0 && v < 100000) {
      n = v + 1;
      open[-1] = 0;
    }
  }
  for (;; n++) {
    g_free(path);
    g_autofree char *suffix = g_strdup_printf(" (%d)%s", n, ext);
    /* Stay within 255 bytes without splitting a character. */
    size_t room = 255 - strlen(suffix), len = strlen(stem);
    if (len > room) {
      len = room;
      while (len && ((guchar)stem[len] & 0xc0) == 0x80)
        len--;
    }
    g_autofree char *candidate = g_strdup_printf("%.*s%s", (int)len, stem, suffix);
    path = g_build_filename(dir, candidate, NULL);
    if (!exists(path))
      return path;
  }
}

/* rename() that never replaces. File systems without renameat2 flags fall back to
 * link(), which is as safe, and as the last resort (FAT, directories) to a check. */
static int rename_noreplace(const char *from, const char *to)
{
  if (renameat2(AT_FDCWD, from, AT_FDCWD, to, RENAME_NOREPLACE) == 0)
    return 0;
  if (errno != EINVAL && errno != ENOSYS && errno != ENOTSUP)
    return -1;
  struct stat st;
  if (lstat(from, &st))
    return -1;
  if (!S_ISDIR(st.st_mode)) {
    if (linkat(AT_FDCWD, from, AT_FDCWD, to, 0) == 0)
      return unlink(from);
    if (errno == EEXIST)
      return -1;
  }
  if (exists(to)) {
    errno = EEXIST;
    return -1;
  }
  return rename(from, to);
}

char *ops_rename(const char *path, const char *new_name, GError **error)
{
  const char *problem = ops_name_problem(new_name);
  if (problem) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, problem);
    return NULL;
  }
  g_autofree char *dir = g_path_get_dirname(path);
  g_autofree char *to = g_build_filename(dir, new_name, NULL);
  if (!strcmp(path, to))
    return g_steal_pointer(&to);
  if (rename_noreplace(path, to)) {
    int e = errno;
    struct stat a, b;
    /* Changing only the case on a case-insensitive file system */
    if (e == EEXIST && !lstat(path, &a) && !lstat(to, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev &&
        !g_ascii_strcasecmp(path, to) && rename(path, to) == 0)
      return g_steal_pointer(&to);
    if (e == EEXIST)
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_EXISTS, "“%s” already exists here", new_name);
    else
      fail(error, e, path, "Cannot rename");
    return NULL;
  }
  return g_steal_pointer(&to);
}

char *ops_create(const char *dir, const char *name, gboolean directory, GError **error)
{
  const char *problem = ops_name_problem(name);
  if (problem) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_FILENAME, problem);
    return NULL;
  }
  for (;;) {
    g_autofree char *path = ops_free_name(dir, name);
    int rc = directory ? mkdir(path, 0777) : open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
    if (rc >= 0) {
      if (!directory)
        close(rc);
      return g_steal_pointer(&path);
    }
    if (errno != EEXIST) {
      fail(error, errno, path, "Cannot create");
      return NULL;
    }
  }
}

/* --- Questions ----------------------------------------------------------- */

static ConflictAnswer ask_conflict(FileOp *op, const char *from, const char *to, gboolean both_dirs, gboolean can_replace)
{
  if (both_dirs ? op->has_always_dirs : op->has_always_files) {
    ConflictAnswer a = both_dirs ? op->always_dirs : op->always_files;
    if (a != CONFLICT_REPLACE || can_replace)
      return a;
  }
  if (!op->conflict)
    return CONFLICT_CANCEL;
  gboolean all = FALSE;
  ConflictAnswer a = op->conflict(op, from, to, both_dirs, can_replace, &all, op->data);
  if (a == CONFLICT_REPLACE && !can_replace)
    a = CONFLICT_SKIP;
  if (all && both_dirs) {
    op->has_always_dirs = TRUE;
    op->always_dirs = a;
  }
  /* "Keep both" and "skip" for everything mean files as well */
  if (all && (!both_dirs || a != CONFLICT_REPLACE)) {
    op->has_always_files = TRUE;
    op->always_files = a;
  }
  return a;
}

/* TRUE: try again. FALSE: `error` stays set when cancelled, and is cleared when skipped. */
static gboolean ask_retry(FileOp *op, const char *path, GError **error)
{
  gboolean all = FALSE;
  TroubleAnswer a;
  if (is_cancelled(*error))
    return FALSE;
  if (op->always_skip_trouble)
    a = TROUBLE_SKIP;
  else
    a = op->trouble ? op->trouble(op, path, *error, &all, op->data) : TROUBLE_CANCEL;
  if (a == TROUBLE_CANCEL)
    return FALSE;
  g_clear_error(error);
  if (a == TROUBLE_RETRY)
    return TRUE;
  op->always_skip_trouble |= all;
  op->skipped++;
  return FALSE;
}

/* --- Copy ---------------------------------------------------------------- */

static void copy_xattrs(int in, int out)
{
  ssize_t len = flistxattr(in, NULL, 0);
  if (len <= 0)
    return;
  g_autofree char *names = g_malloc(len);
  len = flistxattr(in, names, len);
  for (char *n = names; len > 0 && n < names + len; n += strlen(n) + 1) {
    if (!g_str_has_prefix(n, "user.") && strcmp(n, "system.posix_acl_access") && strcmp(n, "system.posix_acl_default"))
      continue;
    ssize_t size = fgetxattr(in, n, NULL, 0);
    if (size < 0)
      continue;
    g_autofree char *value = g_malloc(size + 1);
    size = fgetxattr(in, n, value, size);
    if (size >= 0 && fsetxattr(out, n, value, size, 0)) { /* not every file system has them */ }
  }
}

/* Mode, owner where permitted, extended attributes and times. */
static void copy_metadata(int in, int out, const struct stat *st)
{
  mode_t mode = st->st_mode & 07777;
  if (geteuid() == 0) {
    if (fchown(out, st->st_uid, st->st_gid))
      mode &= 0777;
  } else if (st->st_uid != geteuid()) {
    mode &= 0777; /* never give away somebody else's setuid bit as our own */
  }
  copy_xattrs(in, out);
  if (fchmod(out, mode)) { /* FAT has no modes */ }
  struct timespec times[2] = { st->st_atim, st->st_mtim };
  futimens(out, times);
}

static gboolean copy_data(FileOp *op, int in, int out, const char *from, const char *to, guint64 *done, GError **error)
{
  gboolean kernel = TRUE;
  g_autofree char *buf = NULL;
  const size_t chunk = 4 << 20;
  for (;;) {
    ssize_t n;
    if (g_cancellable_set_error_if_cancelled(op->cancellable, error))
      return FALSE;
    if (kernel) {
      n = copy_file_range(in, NULL, out, NULL, chunk, 0);
      if (n < 0 && errno == EINTR)
        continue;
      if (n < 0 && errno == EIO)
        return fail(error, errno, from, "Cannot copy");
      if (n < 0 && (errno == ENOSPC || errno == EDQUOT || errno == EFBIG))
        return fail(error, errno, to, "Cannot write");
      /* Some virtual files report nothing here although read() returns data. */
      if (n < 0 || (n == 0 && *done == 0)) {
        kernel = FALSE;
        buf = g_malloc(chunk);
        continue;
      }
    } else {
      n = read(in, buf, chunk);
      if (n < 0 && errno == EINTR)
        continue;
      if (n < 0)
        return fail(error, errno, from, "Cannot read");
      for (ssize_t w, off = 0; off < n; off += w) {
        w = write(out, buf + off, n - off);
        if (w < 0 && errno == EINTR) {
          w = 0;
          continue;
        }
        if (w < 0)
          return fail(error, errno, to, "Cannot write");
      }
    }
    if (n == 0)
      return TRUE;
    *done += n;
    progress_add(op, n, 0);
  }
}

static gboolean same_state(const struct stat *a, const struct stat *b)
{
  return a->st_ino == b->st_ino && a->st_dev == b->st_dev && a->st_size == b->st_size &&
         a->st_mtim.tv_sec == b->st_mtim.tv_sec && a->st_mtim.tv_nsec == b->st_mtim.tv_nsec;
}

static char *temp_name(const char *to)
{
  g_autofree char *dir = g_path_get_dirname(to);
  g_autofree char *name = g_strdup_printf(".andesite-part-%08x%08x", g_random_int(), g_random_int());
  return g_build_filename(dir, name, NULL);
}

/* Give the finished temporary file its name. */
static gboolean commit(const char *temp, const char *to, gboolean replace, GError **error)
{
  if ((replace ? rename(temp, to) : rename_noreplace(temp, to)) == 0)
    return TRUE;
  int e = errno;
  unlink(temp);
  return fail(error, e, to, "Cannot create");
}

static gboolean copy_regular(FileOp *op, const char *from, const char *to, gboolean replace, struct stat *st, GError **error)
{
  int in = open(from, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
  if (in < 0)
    return fail(error, errno, from, "Cannot open");
  if (fstat(in, st) || !S_ISREG(st->st_mode)) {
    close(in);
    return fail(error, EIO, from, "Changed while copying:");
  }
  g_autofree char *temp = temp_name(to);
  int out = open(temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (out < 0) {
    int e = errno;
    close(in);
    return fail(error, e, to, "Cannot create");
  }
  guint64 done = 0;
  struct stat after;
  gboolean ok = copy_data(op, in, out, from, to, &done, error);
  if (ok && (fstat(in, &after) || !same_state(st, &after)))
    ok = fail(error, EBUSY, from, "Changed while copying:");
  if (ok && done != (guint64)st->st_size && st->st_size)
    ok = fail(error, EIO, from, "Could not read all of");
  if (ok)
    copy_metadata(in, out, st);
  /* A move is about to delete the source: the data must have reached the disk.
   * For many items commit_pending() flushes the whole destination once. */
  if (ok && op->kind != OP_COPY && !op->batch_sync && fsync(out))
    ok = fail(error, errno, to, "Cannot write");
  close(in);
  if (close(out) && ok)
    ok = fail(error, errno, to, "Cannot write");
  if (ok && g_cancellable_set_error_if_cancelled(op->cancellable, error))
    ok = FALSE;
  if (!ok) {
    unlink(temp);
    /* forget the progress of the failed file */
    g_mutex_lock(&op->lock);
    op->progress.bytes_done -= MIN(done, op->progress.bytes_done);
    g_mutex_unlock(&op->lock);
    return FALSE;
  }
  return commit(temp, to, replace, error);
}

static gboolean copy_link(const char *from, const char *to, gboolean replace, const struct stat *st, GError **error)
{
  g_autoptr(GError) e = NULL;
  g_autofree char *target = g_file_read_link(from, &e);
  if (!target) {
    g_propagate_error(error, g_steal_pointer(&e));
    return FALSE;
  }
  g_autofree char *temp = temp_name(to);
  if (symlink(target, temp))
    return fail(error, errno, to, "Cannot create the link");
  struct timespec times[2] = { st->st_atim, st->st_mtim };
  utimensat(AT_FDCWD, temp, times, AT_SYMLINK_NOFOLLOW);
  return commit(temp, to, replace, error);
}

/* POSIX access ACLs apply to pipes, but Linux user.* attributes and default
 * ACLs do not. A newly created pipe may inherit its directory's access ACL. */
static int copy_fifo_acl(const char *in, const char *out)
{
  const char acl[] = "system.posix_acl_access";
  ssize_t len = getxattr(in, acl, NULL, 0);
  if (len < 0) {
    if (errno != ENODATA && errno != EOPNOTSUPP)
      return -1;
    if (!removexattr(out, acl) || errno == ENODATA || errno == EOPNOTSUPP)
      return 0;
    return -1;
  }
  g_autofree char *value = g_malloc(MAX(len, 1));
  ssize_t read_len = getxattr(in, acl, value, len);
  if (read_len < 0)
    return -1;
  if (read_len != len) {
    errno = EAGAIN;
    return -1;
  }
  return setxattr(out, acl, value, len, 0);
}

static int finish_fifo(const char *from, const char *temp, const struct stat *original)
{
  /* A data fd on either end changes pipe semantics and can require permissions
   * the user does not have. O_PATH pins the inode without opening the pipe. */
  g_autofd int in = open(from, O_PATH | O_NOFOLLOW | O_CLOEXEC);
  if (in < 0)
    return -1;
  g_autofd int out = open(temp, O_PATH | O_NOFOLLOW | O_CLOEXEC);
  if (out < 0)
    return -1;
  struct stat src, dst;
  if (fstat(in, &src) || fstat(out, &dst))
    return -1;
  if (!S_ISFIFO(src.st_mode) || !S_ISFIFO(dst.st_mode) || !same_state(original, &src)) {
    errno = EBUSY;
    return -1;
  }
  /* xattr and chmod cannot use an O_PATH descriptor directly. These proc
   * paths name the pinned inodes, not the original directory entries. */
  g_autofree char *src_ref = g_strdup_printf("/proc/self/fd/%d", in);
  g_autofree char *dst_ref = g_strdup_printf("/proc/self/fd/%d", out);
  mode_t mode = src.st_mode & 07777;
  if (geteuid() == 0) {
    if (fchownat(out, "", src.st_uid, src.st_gid, AT_EMPTY_PATH))
      mode &= 0777;
  } else if (src.st_uid != geteuid()) {
    mode &= 0777;
  }
  struct timespec times[] = { src.st_atim, src.st_mtim };
  if (copy_fifo_acl(src_ref, dst_ref) || chmod(dst_ref, mode) || utimensat(out, "", times, AT_EMPTY_PATH))
    return -1;
  struct stat after;
  if (fstat(in, &after))
    return -1;
  if (src.st_ctim.tv_sec != after.st_ctim.tv_sec || src.st_ctim.tv_nsec != after.st_ctim.tv_nsec) {
    errno = EBUSY;
    return -1;
  }
  return 0;
}

static gboolean copy_fifo(const char *from, const char *to, gboolean replace, const struct stat *st, GError **error)
{
  g_autofree char *temp = temp_name(to);
  if (mkfifo(temp, 0600))
    return fail(error, errno, to, "Cannot create");
  if (finish_fifo(from, temp, st)) {
    int e = errno;
    unlink(temp);
    return fail(error, e, to, "Cannot copy named pipe to");
  }
  return commit(temp, to, replace, error);
}

static GPtrArray *list_dir(const char *path, GError **error)
{
  int fd = open(path, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  DIR *d = fd < 0 ? NULL : fdopendir(fd);
  if (!d) {
    int e = errno;
    if (fd >= 0)
      close(fd);
    fail(error, e, path, "Cannot open the folder");
    return NULL;
  }
  GPtrArray *names = g_ptr_array_new_with_free_func(g_free);
  struct dirent *e;
  while ((errno = 0, e = readdir(d)))
    if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
      g_ptr_array_add(names, g_strdup(e->d_name));
  if (errno) {
    fail(error, errno, path, "Cannot read the folder");
    g_ptr_array_unref(names);
    names = NULL;
  }
  closedir(d);
  return names;
}

static void remember(GPtrArray *copied, const char *path, const struct stat *st)
{
  Copied *c = g_new0(Copied, 1);
  c->path = g_strdup(path);
  c->dev = st->st_dev;
  c->ino = st->st_ino;
  c->size = st->st_size;
  c->mtime = st->st_mtim;
  c->dir = S_ISDIR(st->st_mode);
  g_ptr_array_add(copied, c);
}

/* Is `path` the directory `dir` or somewhere below it? Compares inodes, so links cannot fool it. */
static gboolean inside(const char *path, const char *dir)
{
  struct stat want, st;
  if (stat(dir, &want))
    return FALSE;
  g_autofree char *p = realpath(path, NULL);
  if (!p)
    return FALSE;
  for (;;) {
    if (!stat(p, &st) && st.st_ino == want.st_ino && st.st_dev == want.st_dev)
      return TRUE;
    if (!strcmp(p, "/"))
      return FALSE;
    char *up = g_path_get_dirname(p);
    g_free(p);
    p = up;
  }
}

/* A move cannot remove its source until the destination names are on disk.
 * Pass the result of open() directly so a failed open is reported too. */
static gboolean sync_folder(int fd, const char *path, GError **error)
{
  if (fd < 0)
    return fail(error, errno, path, "Original kept. Cannot open");
  while (fsync(fd))
    if (errno != EINTR)
      return fail(error, errno, path, "Original kept. Cannot save changes to");
  return TRUE;
}

/* Copy one item of any type. `to` receives the final path. FALSE without error: skipped.
 * `copied` lists everything whose copy is complete, contents before their directory. */
static gboolean copy_item(FileOp *op, const char *from, char **to, GPtrArray *copied, gboolean *clean, GError **error)
{
  struct stat st, there;
  gboolean replace = FALSE, merge = FALSE;

  if (g_cancellable_set_error_if_cancelled(op->cancellable, error))
    return FALSE;
retry_stat:
  if (lstat(from, &st)) {
    fail(error, errno, from, "Cannot read");
    if (ask_retry(op, from, error))
      goto retry_stat;
    *clean = FALSE;
    return FALSE;
  }
  progress_name(op, from);

  if (lstat(*to, &there) == 0) {
    gboolean same = st.st_ino == there.st_ino && st.st_dev == there.st_dev;
    gboolean both_dirs = S_ISDIR(st.st_mode) && S_ISDIR(there.st_mode);
    /* A file never replaces a folder, nor the other way round, and never itself. */
    gboolean can_replace = !same && (both_dirs || (!S_ISDIR(st.st_mode) && !S_ISDIR(there.st_mode)));
    switch (ask_conflict(op, from, *to, both_dirs, can_replace)) {
    case CONFLICT_CANCEL:
      g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
      return FALSE;
    case CONFLICT_SKIP:
      op->skipped++;
      *clean = FALSE;
      return FALSE;
    case CONFLICT_REPLACE:
      replace = !both_dirs;
      merge = both_dirs;
      break;
    case CONFLICT_KEEP_BOTH: {
      g_autofree char *dir = g_path_get_dirname(*to), *name = g_path_get_basename(*to);
      g_free(*to);
      *to = ops_free_name(dir, name);
    }
    }
  }

  for (;;) {
    gboolean ok = FALSE;
    if (S_ISREG(st.st_mode))
      ok = copy_regular(op, from, *to, replace, &st, error);
    else if (S_ISLNK(st.st_mode))
      ok = copy_link(from, *to, replace, &st, error);
    else if (S_ISDIR(st.st_mode))
      ok = merge || mkdir(*to, 0700) == 0 || fail(error, errno, *to, "Cannot create the folder");
    else if (S_ISFIFO(st.st_mode))
      ok = copy_fifo(from, *to, replace, &st, error);
    else {
      g_autofree char *name = g_filename_display_name(from);
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "“%s” is a device or socket and cannot be copied", name);
    }
    if (ok)
      break;
    if (!ask_retry(op, from, error)) {
      *clean = FALSE;
      return FALSE;
    }
  }

  if (S_ISDIR(st.st_mode)) {
    GPtrArray *names;
    gboolean dir_clean = TRUE;
    while (!(names = list_dir(from, error)))
      if (!ask_retry(op, from, error)) {
        *clean = FALSE;
        if (!merge)
          rmdir(*to);
        return FALSE;
      }
    g_autoptr(GPtrArray) hold = names;
    for (guint i = 0; i < names->len; i++) {
      g_autofree char *f = g_build_filename(from, names->pdata[i], NULL);
      g_autofree char *t = g_build_filename(*to, names->pdata[i], NULL);
      if (!copy_item(op, f, &t, copied, &dir_clean, error) && *error) {
        *clean = FALSE;
        return FALSE;
      }
    }
    if (!dir_clean)
      *clean = FALSE;
    if (!merge || op->kind != OP_COPY) {
      int in = open(from, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      int out = open(*to, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
      if (in >= 0 && out >= 0 && !merge)
        copy_metadata(in, out, &st);
      gboolean synced = TRUE;
      if (op->kind != OP_COPY) {
        if (op->batch_sync)
          synced = out >= 0 || fail(error, errno, *to, "Original kept. Cannot open");
        else
          synced = sync_folder(out, *to, error);
      }
      if (in >= 0)
        close(in);
      if (out >= 0)
        close(out);
      if (!synced || g_cancellable_set_error_if_cancelled(op->cancellable, error))
        return FALSE;
    }
  }
  progress_add(op, 0, 1);
  remember(copied, from, &st);
  return TRUE;
}

/* Delete the sources of a finished copy, unless one changed in the meantime. */
static gboolean remove_copied(GPtrArray *copied, GError **error)
{
  for (guint i = 0; i < copied->len; i++) {
    Copied *c = copied->pdata[i];
    struct stat st;
    if (lstat(c->path, &st)) {
      if (errno == ENOENT)
        continue;
      return fail(error, errno, c->path, "Copied, but cannot remove");
    }
    if (st.st_ino != c->ino || st.st_dev != c->dev ||
        (!c->dir && (st.st_size != c->size || st.st_mtim.tv_sec != c->mtime.tv_sec || st.st_mtim.tv_nsec != c->mtime.tv_nsec)))
      return fail(error, EBUSY, c->path, "Copied, but the original has changed and was kept:");
    if (c->dir ? rmdir(c->path) : unlink(c->path)) {
      if (c->dir && (errno == ENOTEMPTY || errno == EEXIST))
        continue; /* something was skipped or is new: it stays */
      return fail(error, errno, c->path, "Copied, but cannot remove");
    }
  }
  return TRUE;
}

/* Flush the destination file systems of completed copies once, then remove the
 * sources they came from and record the results for undo. */
static gboolean commit_pending(FileOp *op, GError **error)
{
  if (!op->pending || !op->pending->len)
    return TRUE;
  gboolean ok = TRUE;
  GArray *devs = g_array_new(FALSE, FALSE, sizeof(dev_t));
  GArray *fds = g_array_new(FALSE, FALSE, sizeof(int));
  GArray *paths = g_array_new(FALSE, FALSE, sizeof(char *));
  for (guint i = 0; i < op->pending->len && ok; i++) {
    PendingCopy *p = op->pending->pdata[i];
    g_autofree char *parent = g_path_get_dirname(p->to);
    int fd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
      ok = fail(error, errno, parent, "Original kept. Cannot open");
      break;
    }
    struct stat st;
    if (fstat(fd, &st)) {
      int e = errno;
      close(fd);
      ok = fail(error, e, parent, "Original kept. Cannot open");
      break;
    }
    gboolean seen = FALSE;
    for (guint j = 0; j < devs->len; j++)
      if (g_array_index(devs, dev_t, j) == st.st_dev) {
        seen = TRUE;
        break;
      }
    if (seen) {
      close(fd);
    } else {
      g_array_append_val(devs, st.st_dev);
      g_array_append_val(fds, fd);
      g_array_append_val(paths, parent);
      g_steal_pointer(&parent);
    }
  }
  if (ok) {
    for (guint i = 0; i < fds->len; i++) {
      int fd = g_array_index(fds, int, i);
      const char *path = g_array_index(paths, char *, i);
      while (syncfs(fd))
        if (errno != EINTR) {
          ok = fail(error, errno, path, "Original kept. Cannot save changes to");
          break;
        }
      if (!ok)
        break;
    }
  }
  for (guint i = 0; i < fds->len; i++)
    close(g_array_index(fds, int, i));
  for (guint i = 0; i < paths->len; i++)
    g_free(g_array_index(paths, char *, i));
  g_array_unref(devs);
  g_array_unref(fds);
  g_array_unref(paths);
  if (!ok) {
    g_ptr_array_set_size(op->pending, 0);
    return FALSE;
  }
  g_autoptr(GError) first_error = NULL;
  for (guint i = 0; i < op->pending->len; i++) {
    PendingCopy *p = op->pending->pdata[i];
    g_autoptr(GError) local = NULL;
    if (!remove_copied(p->copied, &local)) {
      if (!first_error)
        first_error = g_steal_pointer(&local);
      continue;
    }
    if (p->clean && (!p->existed || strcmp(p->first, p->to)))
      g_ptr_array_add(op->results, op_result_new(p->from, p->to));
  }
  g_ptr_array_set_size(op->pending, 0);
  if (first_error) {
    g_propagate_error(error, g_steal_pointer(&first_error));
    return FALSE;
  }
  return TRUE;
}

/* --- Count --------------------------------------------------------------- */

static void count_tree(FileOp *op, const char *path)
{
  struct stat st;
  if (g_cancellable_is_cancelled(op->cancellable) || lstat(path, &st))
    return;
  g_mutex_lock(&op->lock);
  op->progress.items_total++;
  if (S_ISREG(st.st_mode))
    op->progress.bytes_total += st.st_size;
  g_mutex_unlock(&op->lock);
  if (!S_ISDIR(st.st_mode))
    return;
  g_autoptr(GPtrArray) names = list_dir(path, NULL);
  for (guint i = 0; names && i < names->len; i++) {
    g_autofree char *p = g_build_filename(path, names->pdata[i], NULL);
    count_tree(op, p);
  }
}

static gboolean enough_space(FileOp *op, GError **error)
{
  struct statvfs vfs;
  if (!op->dest || statvfs(op->dest, &vfs) || !vfs.f_blocks)
    return TRUE;
  guint64 room = (guint64)vfs.f_bavail * vfs.f_frsize;
  if (op->progress.bytes_total <= room)
    return TRUE;
  g_autofree char *need = g_format_size(op->progress.bytes_total), *have = g_format_size(room);
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "This needs %s, but only %s are free", need, have);
  return FALSE;
}

/* --- Copy and move, one top-level item ----------------------------------- */

static gboolean transfer(FileOp *op, const char *from, const char *wanted, GError **error)
{
  g_autofree char *to = NULL;
  gboolean own_dir = FALSE;
  struct stat st;

  if (lstat(from, &st))
    return fail(error, errno, from, "Cannot read");
  if (wanted) {
    to = g_strdup(wanted);
  } else {
    g_autofree char *name = g_path_get_basename(from), *parent = g_path_get_dirname(from);
    struct stat a, b;
    own_dir = !stat(parent, &a) && !stat(op->dest, &b) && a.st_ino == b.st_ino && a.st_dev == b.st_dev;
    if (own_dir && op->kind == OP_MOVE)
      return TRUE; /* it is there already */
    /* Copying into its own folder is how one duplicates. */
    to = own_dir ? ops_free_name(op->dest, name) : g_build_filename(op->dest, name, NULL);
  }
  if (S_ISDIR(st.st_mode)) {
    g_autofree char *parent = g_path_get_dirname(to);
    if (inside(parent, from)) {
      g_autofree char *name = g_filename_display_basename(from);
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_WOULD_RECURSE, "The folder “%s” cannot be put into itself", name);
      return FALSE;
    }
  }

  if (op->kind != OP_COPY) {
    progress_name(op, from);
    if (rename_noreplace(from, to) == 0) {
      progress_add(op, 0, 1);
      g_ptr_array_add(op->results, op_result_new(from, to));
      return TRUE;
    }
    if (errno == EEXIST || errno == ENOTEMPTY) {
      struct stat there;
      if (lstat(to, &there))
        return fail(error, errno, to, "Cannot read");
      if (!(S_ISDIR(st.st_mode) && S_ISDIR(there.st_mode)) && there.st_dev == st.st_dev) {
        gboolean can = !S_ISDIR(st.st_mode) && !S_ISDIR(there.st_mode) && there.st_ino != st.st_ino;
        switch (ask_conflict(op, from, to, FALSE, can)) {
        case CONFLICT_CANCEL:
          g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
          return FALSE;
        case CONFLICT_SKIP:
          op->skipped++;
          return TRUE;
        case CONFLICT_REPLACE:
          if (rename(from, to))
            return fail(error, errno, from, "Cannot move");
          progress_add(op, 0, 1);
          return TRUE; /* what was replaced cannot come back, so no undo */
        case CONFLICT_KEEP_BOTH: {
          g_autofree char *dir = g_path_get_dirname(to), *name = g_path_get_basename(to);
          g_free(to);
          to = ops_free_name(dir, name);
          if (rename_noreplace(from, to))
            return fail(error, errno, from, "Cannot move");
          progress_add(op, 0, 1);
          g_ptr_array_add(op->results, op_result_new(from, to));
          return TRUE;
        }
        }
      }
      /* two folders are merged below, item by item */
    } else if (errno != EXDEV) {
      return fail(error, errno, from, "Cannot move");
    }
  }

  gboolean existed = exists(to), clean = TRUE;
  g_autofree char *first = g_strdup(to);
  g_autoptr(GPtrArray) copied = g_ptr_array_new_with_free_func((GDestroyNotify)copied_free);
  gboolean ok = copy_item(op, from, &to, copied, &clean, error);
  if (!ok)
    return *error == NULL;
  if (op->kind != OP_COPY && op->batch_sync) {
    PendingCopy *p = g_new0(PendingCopy, 1);
    p->from = g_strdup(from);
    p->to = g_strdup(to);
    p->first = g_steal_pointer(&first);
    p->existed = existed;
    p->clean = clean;
    p->copied = g_ptr_array_ref(copied);
    if (!op->pending)
      op->pending = g_ptr_array_new_with_free_func((GDestroyNotify)pending_free);
    g_ptr_array_add(op->pending, p);
    if (op->pending->len >= SYNC_PENDING_FLUSH && !commit_pending(op, error))
      return FALSE;
    return TRUE;
  }
  if (op->kind != OP_COPY) {
    /* The names must be on the disk too before the sources go away. */
    g_autofree char *parent = g_path_get_dirname(to);
    int fd = open(parent, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    gboolean synced = sync_folder(fd, parent, error);
    if (fd >= 0)
      close(fd);
    if (!synced || g_cancellable_set_error_if_cancelled(op->cancellable, error) || !remove_copied(copied, error))
      return FALSE;
  }
  /* Only what is whole and new can be undone. */
  if (clean && (!existed || strcmp(first, to)))
    g_ptr_array_add(op->results, op_result_new(from, to));
  return TRUE;
}

/* --- Delete -------------------------------------------------------------- */

static gboolean delete_at(FileOp *op, int dirfd, const char *name, const char *path, GError **error)
{
  struct stat st;
  if (g_cancellable_set_error_if_cancelled(op->cancellable, error))
    return FALSE;
  if (fstatat(dirfd, name, &st, AT_SYMLINK_NOFOLLOW)) {
    if (errno == ENOENT)
      return TRUE;
    return fail(error, errno, path, "Cannot delete");
  }
  if (S_ISDIR(st.st_mode)) {
    int fd = openat(dirfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0 && errno == EACCES && st.st_uid == geteuid() && !fchmodat(dirfd, name, 0700, 0))
      fd = openat(dirfd, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
      return fail(error, errno, path, "Cannot open the folder");
    if (st.st_uid == geteuid() && (st.st_mode & 0700) != 0700)
      fchmod(fd, 0700); /* read-only folders of our own, as in the Go module cache */
    int dup_fd = dup(fd);
    if (dup_fd < 0) {
      int e = errno;
      close(fd);
      return fail(error, e, path, "Cannot read the folder");
    }
    DIR *d = fdopendir(dup_fd);
    if (!d) {
      int e = errno;
      close(dup_fd);
      close(fd);
      return fail(error, e, path, "Cannot read the folder");
    }
    g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
    struct dirent *e;
    errno = 0;
    while ((e = readdir(d)))
      if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
        g_ptr_array_add(names, g_strdup(e->d_name));
    int read_errno = errno;
    if (closedir(d) && !read_errno)
      read_errno = errno;
    if (read_errno) {
      close(fd);
      return fail(error, read_errno, path, "Cannot read the folder");
    }
    for (guint i = 0; i < names->len; i++) {
      g_autofree char *p = g_build_filename(path, names->pdata[i], NULL);
      while (!delete_at(op, fd, names->pdata[i], p, error))
        if (!ask_retry(op, p, error)) {
          if (*error) {
            close(fd);
            return FALSE;
          }
          break;
        }
    }
    close(fd);
    if (unlinkat(dirfd, name, AT_REMOVEDIR) && errno != ENOENT) {
      if (errno == ENOTEMPTY || errno == EEXIST)
        return TRUE; /* something inside was skipped */
      return fail(error, errno, path, "Cannot delete");
    }
  } else if (unlinkat(dirfd, name, 0) && errno != ENOENT) {
    return fail(error, errno, path, "Cannot delete");
  }
  progress_name(op, path);
  progress_add(op, 0, 1);
  return TRUE;
}

static gboolean delete_item(FileOp *op, const char *path, GError **error)
{
  g_autofree char *dir = g_path_get_dirname(path), *name = g_path_get_basename(path);
  if (!strcmp(path, "/") || !strcmp(dir, name))
    return fail(error, EPERM, path, "Cannot delete");
  int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (fd < 0)
    return fail(error, errno, path, "Cannot delete");
  g_autofree char *info = trash_info_path(path);
  gboolean ok = delete_at(op, fd, name, path, error);
  close(fd);
  if (ok && info && !exists(path))
    unlink(info);
  return ok;
}

/* --- Trash --------------------------------------------------------------- */

static char *home_trash(void)
{
  return g_build_filename(g_get_user_data_dir(), "Trash", NULL);
}

/* The directory where the file system holding `path` is mounted. */
static char *mount_top(const char *path, dev_t dev)
{
  char *p = g_strdup(path);
  for (;;) {
    g_autofree char *up = g_path_get_dirname(p);
    struct stat st;
    if (!strcmp(p, up) || stat(up, &st) || st.st_dev != dev)
      return p;
    g_free(p);
    p = g_steal_pointer(&up);
  }
}

static gboolean ensure_dir(const char *path)
{
  struct stat st;
  if (g_mkdir_with_parents(path, 0700))
    return FALSE;
  return !lstat(path, &st) && S_ISDIR(st.st_mode) && access(path, W_OK | X_OK) == 0;
}

/* Trash directories are discovered once per operation: scanning mounts and
 * checking every trash directory for each of a thousand files is expensive,
 * and the choices do not change while one operation runs. */
static void trash_roots_add(FileOp *op, const char *root)
{
  for (guint i = 0; i < op->trash_roots->len; i++)
    if (!strcmp(op->trash_roots->pdata[i], root))
      return;
  g_ptr_array_add(op->trash_roots, g_strdup(root));
}

static void trash_roots_load(FileOp *op)
{
  if (op->trash_roots_loaded)
    return;
  op->trash_roots_loaded = TRUE;
  g_auto(GStrv) dirs = trash_dirs();
  for (int i = 0; dirs[i]; i++)
    trash_roots_add(op, dirs[i]);
}

static gboolean trash_path_is_inside_op(FileOp *op, const char *path)
{
  trash_roots_load(op);
  for (guint i = 0; i < op->trash_roots->len; i++) {
    const char *dir = op->trash_roots->pdata[i];
    size_t n = strlen(dir);
    if (!strncmp(path, dir, n) && (!path[n] || path[n] == '/'))
      return TRUE;
  }
  return FALSE;
}

static TrashDir *trash_dir_new(FileOp *op, const char *root, gboolean require_owner)
{
  TrashDir *d = g_new0(TrashDir, 1);
  d->root = g_strdup(root);
  d->files = g_build_filename(root, "files", NULL);
  d->infos = g_build_filename(root, "info", NULL);
  d->require_owner = require_owner;
  g_ptr_array_add(op->trash_cache, d);
  trash_roots_add(op, root);
  return d;
}

static gboolean trash_dir_record(const char *path, DirStamp *stamp)
{
  struct stat st;
  if (lstat(path, &st))
    return FALSE;
  if (!S_ISDIR(st.st_mode)) {
    errno = ENOTDIR;
    return FALSE;
  }
  if (access(path, W_OK | X_OK))
    return FALSE;
  stamp->dev = st.st_dev;
  stamp->ino = st.st_ino;
  stamp->uid = st.st_uid;
  stamp->valid = TRUE;
  return TRUE;
}

static gboolean trash_dir_recheck(const char *path, const DirStamp *stamp, gboolean require_owner)
{
  struct stat st;
  if (lstat(path, &st))
    return FALSE;
  if (!S_ISDIR(st.st_mode)) {
    errno = ENOTDIR;
    return FALSE;
  }
  if (access(path, W_OK | X_OK))
    return FALSE;
  if (!stamp->valid || st.st_dev != stamp->dev || st.st_ino != stamp->ino ||
      st.st_uid != stamp->uid || (require_owner && st.st_uid != getuid())) {
    errno = EACCES;
    return FALSE;
  }
  return TRUE;
}

static gboolean trash_dir_ready(TrashDir *d)
{
  if (!d->ready) {
    if (!ensure_dir(d->root) || !ensure_dir(d->files) || !ensure_dir(d->infos))
      return FALSE;
    if (!trash_dir_record(d->root, &d->root_stamp) ||
        !trash_dir_record(d->files, &d->files_stamp) ||
        !trash_dir_record(d->infos, &d->infos_stamp))
      return FALSE;
    if (d->require_owner && (d->root_stamp.uid != getuid() ||
                             access(d->root, W_OK | X_OK))) {
      errno = EACCES;
      return FALSE;
    }
    d->ready = TRUE;
    return TRUE;
  }
  if (!trash_dir_recheck(d->root, &d->root_stamp, d->require_owner) ||
      !trash_dir_recheck(d->files, &d->files_stamp, FALSE) ||
      !trash_dir_recheck(d->infos, &d->infos_stamp, FALSE))
    return FALSE;
  return TRUE;
}

/* A usable trash directory on the device of the item, or NULL. */
static TrashDir *trash_for(FileOp *op, dev_t dev, const char *parent)
{
  struct stat st;
  if (!op->home_trash_checked) {
    op->home_trash_checked = TRUE;
    op->home_trash_path = home_trash();
    if (ensure_dir(op->home_trash_path) && !stat(op->home_trash_path, &st)) {
      op->home_trash_ok = TRUE;
      op->home_trash_dev = st.st_dev;
      op->home_trash_dir = trash_dir_new(op, op->home_trash_path, FALSE);
    }
  }
  if (op->home_trash_ok && dev == op->home_trash_dev)
    return op->home_trash_dir;
  g_autofree char *top = mount_top(parent, dev);
  if (!op->trash_by_top)
    op->trash_by_top = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  TrashDir *cached = g_hash_table_lookup(op->trash_by_top, top);
  if (cached)
    return cached;
  g_autofree char *uid = g_strdup_printf("%u", (unsigned)getuid());
  g_autofree char *shared = g_build_filename(top, ".Trash", NULL);
  /* An administrator's shared trash counts only when it is a sticky directory, not a link. */
  if (!lstat(shared, &st) && S_ISDIR(st.st_mode) && (st.st_mode & S_ISVTX)) {
    g_autofree char *mine = g_build_filename(shared, uid, NULL);
    if (ensure_dir(mine) && !lstat(mine, &st) && st.st_uid == getuid()) {
      TrashDir *d = trash_dir_new(op, mine, TRUE);
      g_hash_table_insert(op->trash_by_top, g_strdup(top), d);
      return d;
    }
  }
  g_autofree char *own_name = g_strconcat(".Trash-", uid, NULL);
  g_autofree char *own = g_build_filename(top, own_name, NULL);
  if ((mkdir(own, 0700) == 0 || errno == EEXIST) && !lstat(own, &st) && S_ISDIR(st.st_mode) &&
      st.st_uid == getuid() && st.st_dev == dev) {
    TrashDir *d = trash_dir_new(op, own, TRUE);
    g_hash_table_insert(op->trash_by_top, g_strdup(top), d);
    return d;
  }
  return NULL;
}

/* Create one .trashinfo for name with suffix n. Returns 0 when that name is
 * already reserved, 1 when the file was written, -1 on error. */
static int trash_write_info(TrashDir *dir, const char *path, const char *name, guint n,
                            const char *text, gboolean sync, char **info_out, char **file_out,
                            GError **error)
{
  g_autofree char *base = NULL;
  const char *ext = extension(name);
  if (n == 1)
    base = g_strdup(name);
  else
    base = g_strdup_printf("%.*s.%u%s", (int)MIN(ext - name, 200), name, n, ext);
  if (strlen(base) > 240) { /* room for .trashinfo */
    g_autofree char *hash = g_compute_checksum_for_string(G_CHECKSUM_SHA1, name, -1);
    g_free(base);
    base = g_strdup_printf("%s.%u%s", hash, n, ext);
  }
  g_autofree char *info_name = g_strconcat(base, ".trashinfo", NULL);
  g_autofree char *info = g_build_filename(dir->infos, info_name, NULL), *file = g_build_filename(dir->files, base, NULL);
  int fd = open(info, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
  if (fd < 0) {
    if (errno == EEXIST)
      return 0;
    fail(error, errno, dir->root, "Cannot use the trash");
    return -1;
  }
  size_t len = strlen(text);
  ssize_t written = write(fd, text, len);
  int e = written == (ssize_t)len ? 0 : (errno ? errno : EIO);
  if (!e && sync) {
    while (fsync(fd))
      if (errno != EINTR) {
        e = errno;
        break;
      }
  }
  if (close(fd) && !e)
    e = errno ? errno : EIO;
  if (e) {
    unlink(info);
    fail(error, e, path, "Cannot move to the trash:");
    return -1;
  }
  *info_out = g_steal_pointer(&info);
  *file_out = g_steal_pointer(&file);
  return 1;
}

/* Write and sync one info file, then move the source. Used for small
 * operations and as the retry path after a destination name collision. */
static gboolean trash_rename_item(FileOp *op, const char *path, const char *full, TrashDir *dir,
                                  const char *name, const char *text, guint start_n, GError **error)
{
  for (guint n = start_n;; n++) {
    g_autofree char *info = NULL, *file = NULL;
    int rc = trash_write_info(dir, path, name, n, text, TRUE, &info, &file, error);
    if (rc < 0)
      return FALSE;
    if (rc == 0)
      continue;
    if (rename_noreplace(path, file) == 0) {
      progress_add(op, 0, 1);
      g_ptr_array_add(op->results, op_result_new(full, file));
      return TRUE;
    }
    int e = errno;
    unlink(info);
    if (e == EEXIST)
      continue; /* a file without info is in the way */
    return fail(error, e ? e : EIO, path, "Cannot move to the trash:");
  }
}

static void rollback_trash_pending(FileOp *op)
{
  if (!op->pending_trash)
    return;
  for (guint i = 0; i < op->pending_trash->len; i++) {
    PendingTrash *p = op->pending_trash->pdata[i];
    unlink(p->info);
  }
  g_ptr_array_set_size(op->pending_trash, 0);
}

/* Flush the info files of completed trash preparations once per file system,
 * then move their sources. */
static gboolean commit_trash_pending(FileOp *op, GError **error)
{
  if (!op->pending_trash || !op->pending_trash->len)
    return TRUE;
  if (g_cancellable_set_error_if_cancelled(op->cancellable, error)) {
    rollback_trash_pending(op);
    return FALSE;
  }
  GPtrArray *dirs = g_ptr_array_new();
  GArray *devs = g_array_new(FALSE, FALSE, sizeof(dev_t));
  gboolean ok = TRUE;
  for (guint i = 0; i < op->pending_trash->len && ok; i++) {
    PendingTrash *p = op->pending_trash->pdata[i];
    gboolean seen_dir = FALSE;
    for (guint j = 0; j < dirs->len; j++)
      if (dirs->pdata[j] == p->dir) {
        seen_dir = TRUE;
        break;
      }
    if (seen_dir)
      continue;
    if (!trash_dir_ready(p->dir)) {
      ok = fail(error, errno ? errno : EACCES, p->from, "Cannot move to the trash:");
      break;
    }
    g_ptr_array_add(dirs, p->dir);
    int fd = open(p->dir->infos, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
      ok = fail(error, errno, p->from, "Cannot move to the trash:");
      break;
    }
    struct stat st;
    if (fstat(fd, &st)) {
      int e = errno;
      close(fd);
      ok = fail(error, e, p->from, "Cannot move to the trash:");
      break;
    }
    gboolean seen_dev = FALSE;
    for (guint j = 0; j < devs->len; j++)
      if (g_array_index(devs, dev_t, j) == st.st_dev) {
        seen_dev = TRUE;
        break;
      }
    if (seen_dev) {
      close(fd);
      continue;
    }
    g_array_append_val(devs, st.st_dev);
    while (syncfs(fd)) {
      if (errno == EINTR)
        continue;
      ok = fail(error, errno, p->from, "Cannot move to the trash:");
      break;
    }
    close(fd);
  }
  g_ptr_array_unref(dirs);
  g_array_unref(devs);
  if (!ok) {
    rollback_trash_pending(op);
    return FALSE;
  }
  for (guint i = 0; i < op->pending_trash->len; i++) {
    PendingTrash *p = op->pending_trash->pdata[i];
    if (g_cancellable_set_error_if_cancelled(op->cancellable, error)) {
      for (guint j = i; j < op->pending_trash->len; j++)
        unlink(((PendingTrash *)op->pending_trash->pdata[j])->info);
      g_ptr_array_set_size(op->pending_trash, 0);
      return FALSE;
    }
    if (!trash_dir_ready(p->dir)) {
      fail(error, errno ? errno : EACCES, p->from, "Cannot move to the trash:");
      for (guint j = i; j < op->pending_trash->len; j++)
        unlink(((PendingTrash *)op->pending_trash->pdata[j])->info);
      g_ptr_array_set_size(op->pending_trash, 0);
      return FALSE;
    }
    if (rename_noreplace(p->from, p->to) == 0) {
      progress_add(op, 0, 1);
      g_ptr_array_add(op->results, op_result_new(p->full, p->to));
      continue;
    }
    int e = errno;
    unlink(p->info);
    if (e == EEXIST) {
      g_autofree char *name = g_path_get_basename(p->full);
      if (!trash_rename_item(op, p->from, p->full, p->dir, name, p->text, p->n + 1, error)) {
        for (guint j = i + 1; j < op->pending_trash->len; j++)
          unlink(((PendingTrash *)op->pending_trash->pdata[j])->info);
        g_ptr_array_set_size(op->pending_trash, 0);
        return FALSE;
      }
      continue;
    }
    for (guint j = i + 1; j < op->pending_trash->len; j++)
      unlink(((PendingTrash *)op->pending_trash->pdata[j])->info);
    fail(error, e ? e : EIO, p->from, "Cannot move to the trash:");
    g_ptr_array_set_size(op->pending_trash, 0);
    return FALSE;
  }
  g_ptr_array_set_size(op->pending_trash, 0);
  return TRUE;
}

static gboolean trash_queue(FileOp *op, const char *path, const char *full, TrashDir *dir,
                            const char *name, const char *text, GError **error)
{
  for (guint n = 1;; n++) {
    g_autofree char *info = NULL, *file = NULL;
    int rc = trash_write_info(dir, path, name, n, text, FALSE, &info, &file, error);
    if (rc < 0)
      return FALSE;
    if (rc == 0)
      continue;
    PendingTrash *p = g_new0(PendingTrash, 1);
    p->from = g_strdup(path);
    p->full = g_strdup(full);
    p->to = g_steal_pointer(&file);
    p->info = g_steal_pointer(&info);
    p->text = g_strdup(text);
    p->dir = dir;
    p->n = n;
    if (!op->pending_trash)
      op->pending_trash = g_ptr_array_new_with_free_func((GDestroyNotify)pending_trash_free);
    g_ptr_array_add(op->pending_trash, p);
    if (op->pending_trash->len >= SYNC_PENDING_FLUSH && !commit_trash_pending(op, error))
      return FALSE;
    return TRUE;
  }
}

static gboolean trash_item(FileOp *op, const char *path, GError **error)
{
  struct stat st;
  g_autofree char *raw_parent = g_path_get_dirname(path), *name = g_path_get_basename(path);
  if (lstat(path, &st))
    return fail(error, errno, path, "Cannot read");
  /* The place to restore to is the real folder, whatever links led there. */
  g_autofree char *parent = realpath(raw_parent, NULL);
  if (!parent)
    return fail(error, errno, path, "Cannot read");
  if (trash_path_is_inside_op(op, path)) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "This is in the trash already");
    return FALSE;
  }
  TrashDir *dir = trash_for(op, st.st_dev, parent);
  g_autofree char *display = g_filename_display_name(name);
  if (!dir || (S_ISDIR(st.st_mode) && inside(dir->root, path))) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "“%s” cannot be moved to the trash, because its drive has none", display);
    return FALSE;
  }
  if (!trash_dir_ready(dir))
    return fail(error, errno ? errno : EACCES, dir->root, "Cannot use the trash");
  progress_name(op, path);

  g_autofree char *full = g_build_filename(parent, name, NULL);
  const char *recorded = full;
  if (strcmp(dir->root, op->home_trash_path)) {
    /* On other drives the path is relative to their top, wherever they are mounted. */
    g_autofree char *top = mount_top(parent, st.st_dev);
    size_t n = strcmp(top, "/") ? strlen(top) : 0;
    if (g_str_has_prefix(full, top) && full[n] == '/')
      recorded = full + n + 1;
  }
  g_autofree char *escaped = g_uri_escape_string(recorded, "/", FALSE);
  g_autoptr(GDateTime) now = g_date_time_new_now_local();
  g_autofree char *date = g_date_time_format(now, "%Y-%m-%dT%H:%M:%S");
  g_autofree char *text = g_strdup_printf("[Trash Info]\nPath=%s\nDeletionDate=%s\n", escaped, date);
  if (op->batch_sync)
    return trash_queue(op, path, full, dir, name, text, error);
  return trash_rename_item(op, path, full, dir, name, text, 1, error);
}

void trash_item_free(TrashItem *item)
{
  g_free(item->path);
  g_free(item->original);
  g_free(item);
}

/* An ordinary project can also have files/ and info/ directories. Only
 * top-level items in an actual trash directory have associated metadata. */
static char *item_trash(const char *trashed)
{
  g_autofree char *files = g_path_get_dirname(trashed);
  if (!g_str_has_suffix(files, "/files"))
    return NULL;
  g_autofree char *trash = g_path_get_dirname(files), *home = home_trash();
  if (!strcmp(trash, home))
    return g_steal_pointer(&trash);
  g_auto(GStrv) dirs = trash_dirs();
  return g_strv_contains((const char *const *)dirs, trash) ? g_steal_pointer(&trash) : NULL;
}

char *trash_info_path(const char *trashed)
{
  g_autofree char *trash = item_trash(trashed);
  if (!trash)
    return NULL;
  g_autofree char *name = g_path_get_basename(trashed), *info = g_strconcat(name, ".trashinfo", NULL);
  char *path = g_build_filename(trash, "info", info, NULL);
  if (g_file_test(path, G_FILE_TEST_IS_REGULAR))
    return path;
  g_free(path);
  return NULL;
}

/* The top directory that relative paths in this trash refer to. */
static char *trash_top(const char *trash)
{
  g_autofree char *home = home_trash();
  if (!strcmp(trash, home))
    return g_strdup("/");
  char *up = g_path_get_dirname(trash);
  if (g_str_has_suffix(up, "/.Trash")) {
    char *top = g_path_get_dirname(up);
    g_free(up);
    return top;
  }
  return up;
}

#define TRASH_INFO_MAX (64 << 10)

/* Read the metadata without following a link, blocking on a pipe or reading an
 * endless device that happens to be named .trashinfo. */
static char *read_trash_info(const char *path)
{
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0)
    return NULL;
  struct stat st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > TRASH_INFO_MAX) {
    close(fd);
    return NULL;
  }
  size_t size = (size_t)st.st_size, got = 0;
  char *text = g_malloc(size + 1);
  while (got < size) {
    ssize_t n = read(fd, text + got, size - got);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0) {
      close(fd);
      g_free(text);
      return NULL;
    }
    if (n == 0)
      break;
    got += (size_t)n;
  }
  close(fd);
  text[got] = 0;
  return text;
}

static TrashItem *read_info(const char *trash, const char *name)
{
  g_autofree char *base = g_strconcat(name, ".trashinfo", NULL);
  g_autofree char *info = g_build_filename(trash, "info", base, NULL);
  g_autofree char *home = home_trash();
  gboolean at_home = !strcmp(trash, home);
  g_autofree char *text = read_trash_info(info);
  TrashItem *item = g_new0(TrashItem, 1);
  item->path = g_build_filename(trash, "files", name, NULL);
  if (!text)
    return item;
  /* Not GKeyFile: it would unescape backslashes in Path. */
  g_auto(GStrv) lines = g_strsplit(text, "\n", 0);
  for (int i = 0; lines[i]; i++) {
    g_strchomp(lines[i]);
    if (!item->original && g_str_has_prefix(lines[i], "Path=")) {
      g_autofree char *p = g_uri_unescape_string(lines[i] + 5, NULL);
      if (!p || !*p)
        continue;
      if (at_home) {
        /* The home trash stores absolute paths only. */
        if (*p == '/')
          item->original = clean_path(p);
      } else if (*p != '/') {
        /* Other trash folders store paths relative to the top of their drive. */
        g_autofree char *top = trash_top(trash), *full = g_canonicalize_filename(p, top);
        size_t n = strcmp(top, "/") ? strlen(top) : 0;
        if (g_str_has_prefix(full, top) && full[n] == '/')
          item->original = g_steal_pointer(&full);
      }
    } else if (!item->deleted && g_str_has_prefix(lines[i], "DeletionDate=")) {
      g_autoptr(GTimeZone) tz = g_time_zone_new_local();
      g_autoptr(GDateTime) t = g_date_time_new_from_iso8601(lines[i] + 13, tz);
      item->deleted = t ? g_date_time_to_unix(t) : 0;
    }
  }
  return item;
}

char *trash_original_path(const char *trashed)
{
  g_autofree char *trash = item_trash(trashed);
  if (!trash)
    return NULL;
  g_autofree char *name = g_path_get_basename(trashed);
  TrashItem *item = read_info(trash, name);
  char *original = g_steal_pointer(&item->original);
  trash_item_free(item);
  return original;
}

char **trash_dirs(void)
{
  g_autoptr(GStrvBuilder) b = g_strv_builder_new();
  g_autofree char *home = home_trash();
  g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  if (g_file_test(home, G_FILE_TEST_IS_DIR))
    g_strv_builder_add(b, home);
  g_hash_table_add(seen, g_strdup(home));
  FILE *f = setmntent("/proc/self/mounts", "re");
  struct mntent *m;
  while (f && (m = getmntent(f))) {
    /* Only real drives: looking into network or automount directories can hang. */
    if (m->mnt_fsname[0] != '/' && strcmp(m->mnt_type, "tmpfs") && strcmp(m->mnt_type, "zfs"))
      continue;
    g_autofree char *uid = g_strdup_printf("%u", (unsigned)getuid());
    g_autofree char *own_name = g_strconcat(".Trash-", uid, NULL);
    char *candidates[] = { g_build_filename(m->mnt_dir, ".Trash", uid, NULL), g_build_filename(m->mnt_dir, own_name, NULL) };
    for (int i = 0; i < 2; i++) {
      struct stat st;
      if (!g_hash_table_contains(seen, candidates[i]) && !lstat(candidates[i], &st) && S_ISDIR(st.st_mode) &&
          st.st_uid == getuid())
        g_strv_builder_add(b, candidates[i]);
      g_hash_table_add(seen, candidates[i]);
    }
  }
  if (f)
    endmntent(f);
  return g_strv_builder_end(b);
}

GPtrArray *trash_list(void)
{
  GPtrArray *items = g_ptr_array_new_with_free_func((GDestroyNotify)trash_item_free);
  g_auto(GStrv) dirs = trash_dirs();
  for (int i = 0; dirs[i]; i++) {
    g_autofree char *files = g_build_filename(dirs[i], "files", NULL);
    g_autoptr(GPtrArray) names = list_dir(files, NULL);
    for (guint j = 0; names && j < names->len; j++)
      g_ptr_array_add(items, read_info(dirs[i], names->pdata[j]));
  }
  return items;
}

gboolean trash_path_is_inside(const char *path)
{
  /* Compare against real trash folders: an ordinary project can contain a
   * folder that happens to be named like a trash folder. */
  g_auto(GStrv) dirs = trash_dirs();
  for (int i = 0; dirs[i]; i++) {
    size_t n = strlen(dirs[i]);
    if (!strncmp(path, dirs[i], n) && (!path[n] || path[n] == '/'))
      return TRUE;
  }
  return FALSE;
}

static char *fold_name(const char *text)
{
  g_autofree char *n = g_utf8_normalize(text, -1, G_NORMALIZE_ALL);
  return n ? g_utf8_casefold(n, -1) : g_ascii_strdown(text, -1);
}

gboolean trash_item_matches(const TrashItem *item, const char *query)
{
  if (!query || !*query)
    return TRUE;
  g_autofree char *name = g_filename_display_basename(item->original ? item->original : item->path);
  g_autofree char *folded_name = fold_name(name), *folded_query = fold_name(query);
  return folded_name && folded_query && strstr(folded_name, folded_query);
}

static gboolean restore_item(FileOp *op, const char *path, const char *wanted, GError **error)
{
  g_autofree char *original = wanted ? g_strdup(wanted) : trash_original_path(path);
  g_autofree char *info = trash_info_path(path);
  if (!original) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "It is not known where this item came from; move it out of the trash instead");
    return FALSE;
  }
  g_autofree char *parent = g_path_get_dirname(original);
  if (g_mkdir_with_parents(parent, 0777))
    return fail(error, errno, parent, "Cannot create the folder");
  if (!transfer(op, path, original, error))
    return FALSE;
  if (info && !exists(path))
    unlink(info);
  return TRUE;
}

/* --- Run ----------------------------------------------------------------- */

static gboolean run_one(FileOp *op, OpResult *r, GError **error)
{
  switch (op->kind) {
  case OP_COPY:
  case OP_MOVE:
    if (r->to) {
      g_autofree char *parent = g_path_get_dirname(r->to);
      if (g_mkdir_with_parents(parent, 0777))
        return fail(error, errno, parent, "Cannot create the folder");
    }
    return transfer(op, r->from, r->to, error);
  case OP_TRASH:
    return trash_item(op, r->from, error);
  case OP_DELETE:
    return delete_item(op, r->from, error);
  case OP_RESTORE:
    return restore_item(op, r->from, r->to, error);
  }
  g_return_val_if_reached(FALSE);
}

/* Moves within a file system are renames and need no counting. */
static gboolean only_renames(FileOp *op)
{
  struct stat a, b;
  if (op->kind == OP_COPY || op->kind == OP_DELETE)
    return FALSE;
  if (op->kind != OP_MOVE || !op->dest)
    return TRUE;
  if (stat(op->dest, &b))
    return TRUE;
  for (guint i = 0; i < op->todo->len; i++)
    if (!lstat(((OpResult *)op->todo->pdata[i])->from, &a) && a.st_dev != b.st_dev)
      return FALSE;
  return TRUE;
}

gboolean file_op_run(FileOp *op, GCancellable *cancellable, GError **error)
{
  g_autoptr(GError) local = NULL;
  op->cancellable = cancellable;

  if (op->dest) {
    struct stat st;
    if (stat(op->dest, &st))
      return fail(error, errno, op->dest, "Cannot open the folder");
    if (!S_ISDIR(st.st_mode))
      return fail(error, ENOTDIR, op->dest, "Cannot open the folder");
  }
  if (only_renames(op)) {
    op->progress.items_total = op->todo->len;
  } else {
    struct stat a, b;
    gboolean have_dest = op->kind == OP_MOVE && !stat(op->dest, &b);
    for (guint i = 0; i < op->todo->len; i++) {
      const char *from = ((OpResult *)op->todo->pdata[i])->from;
      if (have_dest && !lstat(from, &a) && a.st_dev == b.st_dev)
        op->progress.items_total++; /* only renamed: needs no space */
      else
        count_tree(op, from);
    }
    if (op->kind != OP_DELETE && !enough_space(op, error))
      return FALSE;
  }
  op->batch_sync = op->kind != OP_COPY && op->kind != OP_DELETE &&
                   op->progress.items_total > SYNC_BATCH_ITEMS;

  for (guint i = 0; i < op->todo->len; i++) {
    OpResult *r = op->todo->pdata[i];
    for (;;) {
      if (g_cancellable_set_error_if_cancelled(cancellable, error)) {
        g_autoptr(GError) flush = NULL;
        commit_pending(op, &flush);
        rollback_trash_pending(op);
        return FALSE;
      }
      if (run_one(op, r, &local))
        break;
      /* A drive without trash is for the caller to handle, not something to retry. */
      if (op->kind == OP_TRASH && g_error_matches(local, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)) {
        g_autoptr(GError) flush = NULL;
        commit_trash_pending(op, &flush);
        g_propagate_error(error, g_steal_pointer(&local));
        return FALSE;
      }
      if (ask_retry(op, r->from, &local))
        continue;
      if (!local)
        break; /* skipped */
      g_autoptr(GError) flush = NULL;
      commit_pending(op, &flush);
      commit_trash_pending(op, &flush);
      g_propagate_error(error, g_steal_pointer(&local));
      return FALSE;
    }
  }
  if (!commit_pending(op, error))
    return FALSE;
  return commit_trash_pending(op, error);
}
