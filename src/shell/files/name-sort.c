#include "name-sort.h"
#include <string.h>

#define NAME_FOLDED_KEY "andesite::name-folded"
#define NAME_CASE_KEY "andesite::name-case"
#define NAME_SOURCE_KEY "andesite::name-source"

static const char *display_name(GFileInfo *info)
{
  if (!g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME) ||
      g_file_info_get_attribute_type(info, G_FILE_ATTRIBUTE_STANDARD_DISPLAY_NAME) != G_FILE_ATTRIBUTE_TYPE_STRING)
    return "";
  const char *name = g_file_info_get_display_name(info);
  return name ? name : "";
}

static const char *sort_key(GFileInfo *info, const char *attr, gboolean fold)
{
  const char *name = display_name(info);
  const char *source = g_object_get_data(G_OBJECT(info), NAME_SOURCE_KEY);
  if (!source || strcmp(source, name) != 0) {
    g_object_set_data_full(G_OBJECT(info), NAME_SOURCE_KEY, g_strdup(name), g_free);
    g_object_set_data(G_OBJECT(info), NAME_FOLDED_KEY, NULL);
    g_object_set_data(G_OBJECT(info), NAME_CASE_KEY, NULL);
  }
  const char *key = g_object_get_data(G_OBJECT(info), attr);
  if (key)
    return key;
  g_autofree char *folded = fold ? g_utf8_casefold(name, -1) : NULL;
  char *collated = g_utf8_collate_key_for_filename(folded ? folded : name, -1);
  if (!collated)
    collated = g_strdup("");
  g_object_set_data_full(G_OBJECT(info), attr, collated, g_free);
  return collated;
}

int files_name_compare(gconstpointer a, gconstpointer b, gpointer data)
{
  (void)data;
  GFileInfo *x = (GFileInfo *)a, *y = (GFileInfo *)b;
  int c = strcmp(sort_key(x, NAME_FOLDED_KEY, TRUE), sort_key(y, NAME_FOLDED_KEY, TRUE));
  if (c)
    return c;
  return strcmp(sort_key(x, NAME_CASE_KEY, FALSE), sort_key(y, NAME_CASE_KEY, FALSE));
}
