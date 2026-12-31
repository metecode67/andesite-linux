#include "archive.h"
#include "ops.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *const tar_ext[] = { ".tar", ".tar.gz", ".tgz", ".tar.bz2", ".tbz2", ".tar.xz", ".txz", ".tar.zst", ".tzst", NULL };
static const char *const zip_ext[] = { ".zip", ".jar", ".cbz", NULL };

static const char *match(const char *path, const char *const *exts)
{
  g_autofree char *lower = g_ascii_strdown(path, -1);
  const char *best = NULL;
  for (; *exts; exts++)
    if (g_str_has_suffix(lower, *exts) && (!best || strlen(*exts) > strlen(best)))
      best = *exts;
  return best;
}

gboolean archive_supported(const char *path)
{
  return match(path, tar_ext) || match(path, zip_ext);
}

typedef struct {
  char *archive, *dir, *name;
  char **names;
} Job;

static void job_free(Job *j)
{
  g_free(j->archive);
  g_free(j->dir);
  g_free(j->name);
  g_strfreev(j->names);
  g_free(j);
}

/* Run a command, wait, and turn its first error line into a GError. */
static gboolean run(const char *const *argv, const char *cwd, GCancellable *c, GError **error)
{
  g_autoptr(GSubprocessLauncher) l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_SILENCE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
  g_autoptr(GSubprocess) p = NULL;
  g_autofree char *err = NULL;
  if (cwd)
    g_subprocess_launcher_set_cwd(l, cwd);
  /* options in the environment could change what the tools do */
  g_subprocess_launcher_unsetenv(l, "TAR_OPTIONS");
  g_subprocess_launcher_unsetenv(l, "UNZIP");
  g_subprocess_launcher_unsetenv(l, "ZIPOPT");
  p = g_subprocess_launcher_spawnv(l, argv, error);
  if (!p) {
    if (error && g_error_matches(*error, G_SPAWN_ERROR, G_SPAWN_ERROR_NOENT)) {
      g_clear_error(error);
      g_set_error(error, G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "The program “%s” is not installed", argv[0]);
    }
    return FALSE;
  }
  if (!g_subprocess_communicate_utf8(p, NULL, c, NULL, &err, error)) {
    g_subprocess_force_exit(p);
    g_subprocess_wait(p, NULL, NULL);
    return FALSE;
  }
  if (g_subprocess_get_successful(p))
    return TRUE;
  /* The packaged libarchive unzip uses status 1 for fatal errors. */
  char *line = err ? g_strstrip(err) : NULL;
  if (line)
    line[strcspn(line, "\n")] = 0;
  g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", line && *line ? line : "The archive tool failed");
  return FALSE;
}

static void remove_tree(const char *path)
{
  const char *paths[] = { path, NULL };
  FileOp *op = file_op_new(OP_DELETE, paths, NULL);
  file_op_run(op, NULL, NULL);
  file_op_free(op);
}

static void extract_thread(GTask *task, gpointer src, gpointer data, GCancellable *c)
{
  Job *j = data;
  GError *e = NULL;
  /* Unpack out of sight first, so that a broken archive leaves nothing behind. */
  g_autofree char *temp = g_build_filename(j->dir, ".andesite-extract-XXXXXX", NULL);
  if (!g_mkdtemp_full(temp, 0755)) {
    g_task_return_new_error(task, G_IO_ERROR, g_io_error_from_errno(errno), "Cannot write to this folder: %s", g_strerror(errno));
    return;
  }
  gboolean ok;
  if (match(j->archive, zip_ext)) {
    const char *argv[] = { "unzip", "-qq", "-n", "-P", "", j->archive, "-d", temp, NULL };
    ok = run(argv, NULL, c, &e);
  } else {
    /* GNU tar drops leading "/" and refuses "..", and does not write through links it unpacked. */
    g_autofree char *file = g_strconcat("--file=", j->archive, NULL), *dir = g_strconcat("--directory=", temp, NULL);
    const char *argv[] = { "tar", "--extract", "--force-local", "--no-same-owner", file, dir, NULL };
    ok = run(argv, NULL, c, &e);
  }
  if (!ok) {
    remove_tree(temp);
    g_task_return_error(task, e);
    return;
  }
  if (g_cancellable_set_error_if_cancelled(c, &e)) {
    remove_tree(temp);
    g_task_return_error(task, e);
    return;
  }
  g_autofree char *only = NULL;
  guint n = 0;
  GDir *d = g_dir_open(temp, 0, NULL);
  for (const char *name; d && (name = g_dir_read_name(d)); n++)
    if (!n)
      only = g_strdup(name);
  if (d)
    g_dir_close(d);

  g_autofree char *base = g_path_get_basename(j->archive);
  const char *ext = match(j->archive, zip_ext);
  if (!ext)
    ext = match(j->archive, tar_ext);
  if (strlen(base) > strlen(ext))
    base[strlen(base) - strlen(ext)] = 0;
  for (int tries = 0;; tries++) {
    g_autofree char *to = ops_free_name(j->dir, n == 1 ? only : base);
    g_autofree char *from = n == 1 ? g_build_filename(temp, only, NULL) : g_strdup(temp);
    GPtrArray *pair = g_ptr_array_new();
    OpResult r = { from, to };
    g_ptr_array_add(pair, &r);
    FileOp *op = file_op_new_pairs(OP_MOVE, pair, FALSE);
    ok = file_op_run(op, c, &e);
    file_op_free(op);
    g_ptr_array_unref(pair);
    if (ok) {
      if (g_cancellable_set_error_if_cancelled(c, &e)) {
        /* Cancelled after the move: remove what it created as well. */
        remove_tree(to);
        if (n == 1)
          g_rmdir(temp);
        g_task_return_error(task, e);
        return;
      }
      if (n == 1)
        g_rmdir(temp);
      g_task_return_pointer(task, g_steal_pointer(&to), g_free);
      return;
    }
    if (g_cancellable_is_cancelled(c)) {
      if (!e)
        g_cancellable_set_error_if_cancelled(c, &e);
      break;
    }
    if (tries > 5 || !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      break;
    g_clear_error(&e); /* somebody took the name just now */
  }
  remove_tree(temp);
  g_task_return_error(task, e);
}

static void create_thread(GTask *task, gpointer src, gpointer data, GCancellable *c)
{
  Job *j = data;
  GError *e = NULL;
  gboolean zip = match(j->name, zip_ext) != NULL;
  g_autofree char *temp_name = g_strdup_printf(".andesite-part-%08x%s", g_random_int(), match(j->name, zip ? zip_ext : tar_ext));
  g_autofree char *temp = g_build_filename(j->dir, temp_name, NULL);
  g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
  if (zip) {
    g_ptr_array_add(argv, g_strdup("zip"));
    g_ptr_array_add(argv, g_strdup("-qry"));
    g_ptr_array_add(argv, g_strdup(temp));
  } else {
    g_ptr_array_add(argv, g_strdup("tar"));
    g_ptr_array_add(argv, g_strdup("--create"));
    g_ptr_array_add(argv, g_strdup("--force-local"));
    g_ptr_array_add(argv, g_strdup("--auto-compress"));
    g_ptr_array_add(argv, g_strconcat("--file=", temp, NULL));
  }
  /* "./" keeps names that start with "-" from being options */
  for (int i = 0; j->names[i]; i++)
    g_ptr_array_add(argv, g_strconcat("./", j->names[i], NULL));
  g_ptr_array_add(argv, NULL);
  if (!run((const char *const *)argv->pdata, j->dir, c, &e)) {
    g_unlink(temp);
    g_task_return_error(task, e);
    return;
  }
  if (g_cancellable_set_error_if_cancelled(c, &e)) {
    g_unlink(temp);
    g_task_return_error(task, e);
    return;
  }
  g_autofree char *to = ops_free_name(j->dir, j->name);
  g_autofree char *base = g_path_get_basename(to);
  char *result = ops_rename(temp, base, &e);
  if (!result) {
    g_unlink(temp);
    g_task_return_error(task, e);
    return;
  }
  if (g_cancellable_set_error_if_cancelled(c, &e)) {
    /* Cancelled after the rename: the archive must not stay behind. */
    g_unlink(result);
    g_free(result);
    g_task_return_error(task, e);
    return;
  }
  g_task_return_pointer(task, result, g_free);
}

void archive_extract_async(const char *archive, const char *dir, GCancellable *c, GAsyncReadyCallback cb, gpointer data)
{
  g_autoptr(GTask) t = g_task_new(NULL, c, cb, data);
  g_task_set_check_cancellable(t, FALSE);
  Job *j = g_new0(Job, 1);
  j->archive = g_strdup(archive);
  j->dir = dir ? g_strdup(dir) : g_path_get_dirname(archive);
  g_task_set_task_data(t, j, (GDestroyNotify)job_free);
  g_task_run_in_thread(t, extract_thread);
}

void archive_create_async(const char *dir, const char *const *names, const char *archive_name,
                          GCancellable *c, GAsyncReadyCallback cb, gpointer data)
{
  g_autoptr(GTask) t = g_task_new(NULL, c, cb, data);
  g_task_set_check_cancellable(t, FALSE);
  Job *j = g_new0(Job, 1);
  j->dir = g_strdup(dir);
  j->names = g_strdupv((char **)names);
  j->name = g_strdup(archive_name);
  g_task_set_task_data(t, j, (GDestroyNotify)job_free);
  g_task_run_in_thread(t, create_thread);
}

char *archive_finish(GAsyncResult *res, GError **error)
{
  return g_task_propagate_pointer(G_TASK(res), error);
}
