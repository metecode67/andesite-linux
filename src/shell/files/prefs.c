#include "prefs.h"
#include <stdlib.h>

static GKeyFile *file;
static char *path;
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

static void load(void)
{
  if (file)
    return;
  file = g_key_file_new();
  path = g_build_filename(g_get_user_config_dir(), "andesite", "files.ini", NULL);
  g_key_file_load_from_file(file, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
  atexit(flush);
}

int prefs_int(const char *key, int fallback)
{
  g_autoptr(GError) e = NULL;
  load();
  int v = g_key_file_get_integer(file, "Files", key, &e);
  return e ? fallback : v;
}

void prefs_set_int(const char *key, int value)
{
  g_autoptr(GError) e = NULL;
  load();
  int old = g_key_file_get_integer(file, "Files", key, &e);
  if (!e && old == value) {
    g_mutex_lock(&writer_lock);
    gboolean retry = failed && !writing;
    g_mutex_unlock(&writer_lock);
    if (!retry || save_id)
      return;
  } else {
    g_key_file_set_integer(file, "Files", key, value);
  }
  dirty = TRUE;
  if (save_id)
    g_source_remove(save_id);
  save_id = g_timeout_add(50, on_save, NULL);
}
