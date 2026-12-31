#include "name-sort.h"
#include <string.h>

#define NAME_FOLDED_KEY "andesite::name-folded"
#define NAME_CASE_KEY "andesite::name-case"

static const char *sort_key(GFileInfo *info, const char *attr, gboolean fold)
{
  const char *key = g_file_info_get_attribute_string(info, attr);
  if (key)
    return key;
  const char *name = g_file_info_get_display_name(info);
  g_autofree char *folded = fold ? g_utf8_casefold(name, -1) : NULL;
  g_autofree char *collated = g_utf8_collate_key_for_filename(folded ? folded : name, -1);
  g_file_info_set_attribute_string(info, attr, collated);
  key = g_file_info_get_attribute_string(info, attr);
  return key ? key : ""; /* an info with an attribute mask refuses to keep it */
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
