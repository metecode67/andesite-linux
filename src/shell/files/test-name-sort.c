#include "name-sort.h"
#include <string.h>

#define NAME_FOLDED_KEY "andesite::name-folded"
#define NAME_CASE_KEY "andesite::name-case"

/* Let a GFileInfo without the standard::display-name attribute behave like a
 * missing name instead of GIO's own critical in g_file_info_get_display_name().
 * The code under test must still fall back to "" without a critical. */
const char *g_file_info_get_display_name(GFileInfo *info)
{
  return g_file_info_get_attribute_string(info, "standard::display-name");
}

/* The order this replaced, kept to check that caching changed only the speed. */
static int old_compare(GFileInfo *a, GFileInfo *b)
{
  const char *x = g_file_info_get_display_name(a), *y = g_file_info_get_display_name(b);
  g_autofree char *kx = g_utf8_collate_key_for_filename(x, -1), *ky = g_utf8_collate_key_for_filename(y, -1);
  g_autofree char *fx = g_utf8_casefold(x, -1), *fy = g_utf8_casefold(y, -1);
  g_autofree char *cx = g_utf8_collate_key_for_filename(fx, -1), *cy = g_utf8_collate_key_for_filename(fy, -1);
  int c = strcmp(cx, cy);
  return c ? c : strcmp(kx, ky);
}

static int compare_new(gconstpointer pa, gconstpointer pb)
{
  return files_name_compare(*(GFileInfo *const *)pa, *(GFileInfo *const *)pb, NULL);
}

static int compare_old(gconstpointer pa, gconstpointer pb)
{
  return old_compare(*(GFileInfo *const *)pa, *(GFileInfo *const *)pb);
}

static GPtrArray *make_infos(void)
{
  static const char *const names[] = {
    "README", "readme", "ReadMe", "a10", "a2", "a02", "A2",
    "Café.txt", "cafe\xcc\x81.txt", "CAFÉ.TXT", "café.txt",
    "file.tar.gz", "File.tar.gz", "file-1.txt", "file_1.txt", "file 1.txt",
    "Äpfel", "Zebra", "ängel", "Angst", "10", "2", ".hidden", "~note",
  };
  GPtrArray *a = g_ptr_array_new_with_free_func(g_object_unref);
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
    GFileInfo *info = g_file_info_new();
    g_file_info_set_display_name(info, names[i]);
    g_ptr_array_add(a, info);
  }
  return a;
}

static void test_matches_old_order(void)
{
  GPtrArray *new_list = make_infos(), *old_list = make_infos();
  g_ptr_array_sort(new_list, compare_new);
  g_ptr_array_sort(old_list, compare_old);
  g_assert_cmpuint(new_list->len, ==, old_list->len);
  for (guint i = 0; i < new_list->len; i++) {
    const char *a = g_file_info_get_display_name(new_list->pdata[i]);
    const char *b = g_file_info_get_display_name(old_list->pdata[i]);
    g_assert_cmpstr(a, ==, b);
  }
  /* Repeated comparisons use the cached keys and stay consistent. */
  g_assert_cmpint(files_name_compare(new_list->pdata[0], new_list->pdata[1], NULL), ==,
                  files_name_compare(new_list->pdata[0], new_list->pdata[1], NULL));
  g_ptr_array_unref(new_list);
  g_ptr_array_unref(old_list);
}

static void test_tie_break(void)
{
  GFileInfo *a = g_file_info_new(), *b = g_file_info_new();
  g_file_info_set_display_name(a, "readme");
  g_file_info_set_display_name(b, "README");
  int c = files_name_compare(a, b, NULL);
  g_assert_cmpint(c, ==, old_compare(a, b));
  g_assert_cmpint(files_name_compare(b, a, NULL), ==, -c);
  g_object_unref(a);
  g_object_unref(b);
}

static void test_attribute_mask(void)
{
  GFileInfo *a = g_file_info_new(), *b = g_file_info_new();
  g_file_info_set_display_name(a, "zebra");
  g_file_info_set_display_name(b, "alpha");
  GFileAttributeMatcher *mask = g_file_attribute_matcher_new("standard::display-name");
  g_file_info_set_attribute_mask(a, mask);
  g_file_info_set_attribute_mask(b, mask);
  g_assert_cmpint(files_name_compare(a, b, NULL), >, 0);
  g_assert_cmpint(files_name_compare(b, a, NULL), <, 0);
  g_file_attribute_matcher_unref(mask);
  g_object_unref(a);
  g_object_unref(b);
}

static void test_missing_display_name(void)
{
  GFileInfo *missing = g_file_info_new(), *blank = g_file_info_new(), *named = g_file_info_new();
  g_assert_null(g_file_info_get_display_name(missing));
  g_file_info_set_display_name(blank, "");
  g_file_info_set_display_name(named, "alpha");
  g_assert_cmpint(files_name_compare(missing, named, NULL), <, 0);
  g_assert_cmpint(files_name_compare(named, missing, NULL), >, 0);
  g_assert_cmpint(files_name_compare(blank, named, NULL), <, 0);
  g_assert_cmpint(files_name_compare(missing, blank, NULL), ==, 0);
  g_object_unref(missing);
  g_object_unref(blank);
  g_object_unref(named);
}

static void test_key_cache_and_lazy_exact_keys(void)
{
  GFileInfo *a = g_file_info_new(), *b = g_file_info_new();
  g_file_info_set_display_name(a, "alpha");
  g_file_info_set_display_name(b, "beta");
  g_assert_cmpint(files_name_compare(a, b, NULL), <, 0);
  gpointer af = g_object_get_data(G_OBJECT(a), NAME_FOLDED_KEY);
  gpointer bf = g_object_get_data(G_OBJECT(b), NAME_FOLDED_KEY);
  g_assert_nonnull(af);
  g_assert_nonnull(bf);
  g_assert_null(g_object_get_data(G_OBJECT(a), NAME_CASE_KEY));
  g_assert_null(g_object_get_data(G_OBJECT(b), NAME_CASE_KEY));
  g_assert_cmpint(files_name_compare(a, b, NULL), <, 0);
  g_assert_true(g_object_get_data(G_OBJECT(a), NAME_FOLDED_KEY) == af);
  g_assert_true(g_object_get_data(G_OBJECT(b), NAME_FOLDED_KEY) == bf);

  /* Equal folded keys fall through to the exact case-sensitive keys. */
  GFileInfo *c = g_file_info_new(), *d = g_file_info_new();
  g_file_info_set_display_name(c, "readme");
  g_file_info_set_display_name(d, "README");
  g_assert_cmpint(files_name_compare(c, d, NULL), ==, old_compare(c, d));
  gpointer cf = g_object_get_data(G_OBJECT(c), NAME_FOLDED_KEY);
  gpointer cc = g_object_get_data(G_OBJECT(c), NAME_CASE_KEY);
  g_assert_nonnull(cf);
  g_assert_nonnull(cc);
  g_assert_nonnull(g_object_get_data(G_OBJECT(d), NAME_FOLDED_KEY));
  g_assert_nonnull(g_object_get_data(G_OBJECT(d), NAME_CASE_KEY));
  g_assert_cmpint(files_name_compare(c, d, NULL), ==, old_compare(c, d));
  g_assert_true(g_object_get_data(G_OBJECT(c), NAME_FOLDED_KEY) == cf);
  g_assert_true(g_object_get_data(G_OBJECT(c), NAME_CASE_KEY) == cc);
  g_object_unref(a);
  g_object_unref(b);
  g_object_unref(c);
  g_object_unref(d);
}

int main(int argc, char **argv)
{
  /* A missing display name must sort as "", never reach a GLib critical
   * through g_utf8_casefold/collate_key. */
  g_log_set_always_fatal((GLogLevelFlags)(G_LOG_LEVEL_ERROR | G_LOG_LEVEL_CRITICAL));
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/name-sort/order", test_matches_old_order);
  g_test_add_func("/name-sort/tie-break", test_tie_break);
  g_test_add_func("/name-sort/attribute-mask", test_attribute_mask);
  g_test_add_func("/name-sort/missing-display-name", test_missing_display_name);
  g_test_add_func("/name-sort/key-cache", test_key_cache_and_lazy_exact_keys);
  return g_test_run();
}
