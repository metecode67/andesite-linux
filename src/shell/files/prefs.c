#include "prefs.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static GKeyFile *file;
static char *path;
typedef struct { int value; gboolean present; } Pref;
static GHashTable *values;   /* parsed keys, including known-missing ones */
static gboolean dirty;
static guint save_id;

/* Only the UI thread touches the keyfile and timeout. The worker gets an
 * immutable snapshot, and at most one newer snapshot can wait behind it. */
static GMutex writer_lock;
static GCond writer_done;
static gboolean writing, failed;
static char *queued;

static gboolean write_snapshot(const char *text)
{
  g_autofree char *dir = g_path_get_dirname(path);
  return g_mkdir_with_parents(dir, 0700) == 0 && g_file_set_contents(path, text, -1, NULL);
}

static gpointer save_worker(gpointer data)
{
  char *text = data;
  for (;;) {
    gboolean ok = write_snapshot(text);
    g_free(text);
    g_mutex_lock(&writer_lock);
    failed = !ok;
    text = g_steal_pointer(&queued);
    if (!text) {
      writing = FALSE;
      g_cond_signal(&writer_done);
    }
    g_mutex_unlock(&writer_lock);
    if (!text)
      return NULL;
  }
}

static gboolean on_save(gpointer data)
{
  (void)data;
  save_id = 0;
  dirty = FALSE;
  char *text = g_key_file_to_data(file, NULL, NULL);
  g_mutex_lock(&writer_lock);
  if (writing) {
    g_free(queued);
    queued = text;
    g_mutex_unlock(&writer_lock);
  } else {
    writing = TRUE;
    g_mutex_unlock(&writer_lock);
    GThread *worker = g_thread_try_new("files-prefs", save_worker, text, NULL);
    if (worker) {
      g_thread_unref(worker);
    } else {
      g_free(text);
      g_mutex_lock(&writer_lock);
      writing = FALSE;
      failed = TRUE;
      g_mutex_unlock(&writer_lock);
    }
  }
  return G_SOURCE_REMOVE;
}

static void flush(void)
{
  g_clear_handle_id(&save_id, g_source_remove);
  g_mutex_lock(&writer_lock);
  if (writing && dirty) {
    g_free(queued);
    queued = g_key_file_to_data(file, NULL, NULL);
    dirty = FALSE;
  }
  while (writing)
    g_cond_wait(&writer_done, &writer_lock);
  gboolean retry = failed;
  g_mutex_unlock(&writer_lock);

  /* Only orderly shutdown waits for I/O. Retry a failed background write
   * once here, without waking the process repeatedly while it is idle. */
  if (dirty || retry) {
    g_autofree char *text = g_key_file_to_data(file, NULL, NULL);
    write_snapshot(text);
  }
}

static void cache_value(const char *key, int value, gboolean present)
{
  Pref *p = g_new(Pref, 1);
  *p = (Pref){ .value = value, .present = present };
  g_hash_table_replace(values, g_strdup(key), p);
}

#define PREFS_MAX_BYTES (64 << 10)

/* Read the preference file through one bounded regular file, so a FIFO,
 * device, symlink or huge file cannot block or exhaust the UI thread. */
static gboolean read_prefs_file(const char *file_path, char **contents, gsize *length)
{
  int fd = g_open(file_path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0);
  if (fd < 0)
    return FALSE;
  GStatBuf st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size > PREFS_MAX_BYTES) {
    close(fd);
    return FALSE;
  }
  gsize size = (gsize)st.st_size, got = 0;
  g_autofree char *bytes = g_malloc(size + 1);
  while (got <= size) {
    ssize_t n = read(fd, bytes + got, size + 1 - got);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      close(fd);
      return FALSE;
    }
    if (n == 0)
      break;
    got += (gsize)n;
  }
  close(fd);
  if (got != size)
    return FALSE;   /* shrank or grew while it was read */
  bytes[got] = '\0';
  *contents = g_steal_pointer(&bytes);
  *length = got;
  return TRUE;
}

static void load(void)
{
  if (file)
    return;
  file = g_key_file_new();
  values = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
  path = g_build_filename(g_get_user_config_dir(), "andesite", "files.ini", NULL);
  g_autofree char *data = NULL;
  gsize length = 0;
  if (read_prefs_file(path, &data, &length))
    g_key_file_load_from_data(file, data, length, G_KEY_FILE_KEEP_COMMENTS, NULL);
  atexit(flush);
}

int prefs_int(const char *key, int fallback)
{
  load();
  Pref *cached = g_hash_table_lookup(values, key);
  if (cached)
    return cached->present ? cached->value : fallback;
  g_autoptr(GError) e = NULL;
  int v = g_key_file_get_integer(file, "Files", key, &e);
  if (e) {
    cache_value(key, 0, FALSE);
    return fallback;
  }
  cache_value(key, v, TRUE);
  return v;
}

void prefs_set_int(const char *key, int value)
{
  load();
  Pref *cached = g_hash_table_lookup(values, key);
  int old = 0;
  gboolean present = FALSE;
  if (cached) {
    old = cached->value;
    present = cached->present;
  } else {
    g_autoptr(GError) e = NULL;
    old = g_key_file_get_integer(file, "Files", key, &e);
    present = !e;
    cache_value(key, old, present);
  }
  if (present && old == value) {
    g_mutex_lock(&writer_lock);
    gboolean retry = failed && !writing;
    g_mutex_unlock(&writer_lock);
    if (!retry || save_id)
      return;
  } else {
    g_key_file_set_integer(file, "Files", key, value);
    cache_value(key, value, TRUE);
  }
  dirty = TRUE;
  if (save_id)
    g_source_remove(save_id);
  save_id = g_timeout_add(50, on_save, NULL);
}
