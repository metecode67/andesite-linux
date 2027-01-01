/* Exercise the real lazy search-context lifetime without a display. */
#define main editor_main
#include "editor.c"
#undef main

static void wait_count(Doc *d, int expected)
{
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  g_assert_nonnull(d->search);
  while (gtk_source_search_context_get_occurrences_count(d->search) < 0) {
    g_assert_cmpint(g_get_monotonic_time(), <, deadline);
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
  g_assert_cmpint(gtk_source_search_context_get_occurrences_count(d->search), ==, expected);
}

static void test_selected_search(void)
{
  g_autoptr(GtkSourceSearchSettings) settings = gtk_source_search_settings_new();
  gtk_source_search_settings_set_wrap_around(settings, TRUE);
  Editor e = { .search_settings = settings };
  g_autoptr(GtkSourceBuffer) first = gtk_source_buffer_new(NULL), second = gtk_source_buffer_new(NULL);
  Doc a = { .editor = &e, .buffer = first }, b = { .editor = &e, .buffer = second };
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(first), "one two one", -1);
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(second), "one three three one", -1);
  g_assert_false(start_doc_search(&a, FALSE));
  g_assert_false(start_doc_search(&b, FALSE));
  g_assert_null(a.search);
  g_assert_null(b.search);

  gtk_source_search_settings_set_search_text(settings, "one");
  g_assert_true(start_doc_search(&a, FALSE));
  wait_count(&a, 2);
  g_assert_null(b.search);

  /* A changed query schedules a new scan. Drop the context before giving
   * the idle source a chance to scan the now hidden document. */
  gtk_source_search_settings_set_search_text(settings, "three");
  g_assert_cmpint(gtk_source_search_context_get_occurrences_count(a.search), ==, -1);
  GWeakRef old;
  g_weak_ref_init(&old, G_OBJECT(a.search));
  clear_doc_search(&a);
  g_assert_null(g_weak_ref_get(&old));
  g_weak_ref_clear(&old);
  g_assert_true(start_doc_search(&b, FALSE));
  wait_count(&b, 2);
  g_assert_null(a.search);

  /* Wrap still uses the shared query in the new context. */
  GtkTextIter start, match_start, match_end;
  gboolean wrapped = FALSE;
  gtk_text_buffer_get_end_iter(GTK_TEXT_BUFFER(second), &start);
  g_assert_true(gtk_source_search_context_forward(b.search, &start, &match_start, &match_end, &wrapped));
  g_assert_true(wrapped);
  g_assert_cmpint(gtk_text_iter_get_offset(&match_start), ==, 4);
  g_assert_cmpuint(gtk_source_search_context_replace_all(b.search, "X", -1, NULL), ==, 2);
  wait_count(&b, 0);
  clear_doc_search(&b);

  gtk_source_search_settings_set_search_text(settings, "one");
  g_assert_true(start_doc_search(&a, FALSE));
  wait_count(&a, 2);
  g_assert_true(gtk_source_search_context_get_buffer(a.search) == first);
  g_assert_null(b.search);
  clear_doc_search(&a);
  gtk_source_search_settings_set_search_text(settings, "");
  g_assert_false(start_doc_search(&a, FALSE));
  g_assert_null(a.search);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  gtk_source_init();
  g_test_add_func("/editor/search-scope", test_selected_search);
  return g_test_run();
}
