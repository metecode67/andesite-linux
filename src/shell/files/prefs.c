#include "prefs.h"

static GKeyFile *file;
static char *path;

static void load(void)
{
  if (file)
    return;
  file = g_key_file_new();
  path = g_build_filename(g_get_user_config_dir(), "andesite", "files.ini", NULL);
  g_key_file_load_from_file(file, path, G_KEY_FILE_KEEP_COMMENTS, NULL);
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
  load();
  g_key_file_set_integer(file, "Files", key, value);
  g_autofree char *dir = g_path_get_dirname(path);
  g_mkdir_with_parents(dir, 0700);
  g_key_file_save_to_file(file, path, NULL);
}
