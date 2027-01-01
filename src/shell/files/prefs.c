#include "prefs.h"
#include <stdlib.h>

static GKeyFile *file;
static char *path;
static gboolean dirty;
static guint save_id;
static gboolean atexit_registered;

static void save_now(void)
{
  if (!file || !path || !dirty)
    return;
  dirty = FALSE;
  g_autofree char *dir = g_path_get_dirname(path);
  g_mkdir_with_parents(dir, 0700);
  g_key_file_save_to_file(file, path, NULL);
}

static gboolean on_save(gpointer data)
{
  (void)data;
  save_id = 0;
  save_now();
  return G_SOURCE_REMOVE;
}

static void flush(void)
{
  if (save_id) {
    g_source_remove(save_id);
    save_id = 0;
  }
  save_now();
}

static void load(void)
{
  if (file)
    return;
  file = g_key_file_new();
  path = g_build_filename(g_get_user_config_dir(), "andesite", "files.ini", NULL);
  g_key_file_load_from_file(file, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
  if (!atexit_registered) {
    atexit(flush);
    atexit_registered = TRUE;
  }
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
  if (!e && old == value)
    return;
  g_key_file_set_integer(file, "Files", key, value);
  dirty = TRUE;
  if (save_id)
    g_source_remove(save_id);
  save_id = g_timeout_add(50, on_save, NULL);
}
