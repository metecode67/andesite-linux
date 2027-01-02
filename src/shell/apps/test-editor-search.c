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

static void wait_actions(Doc *d)
{
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (d->search && (gtk_source_search_context_get_occurrences_count(d->search) < 0 ||
         !g_queue_is_empty(&d->search_actions) || d->search_idle)) {
    g_assert_cmpint(g_get_monotonic_time(), <, deadline);
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
}

static void cursor_at(Doc *d, int offset)
{
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_offset(GTK_TEXT_BUFFER(d->buffer), &it, offset);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->buffer), &it);
}

static void expect_selection(Doc *d, int offset, const char *text)
{
  GtkTextIter a, b;
  g_assert_true(gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(d->buffer), &a, &b));
  g_assert_cmpint(gtk_text_iter_get_offset(&a), ==, offset);
  g_autofree char *selected = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(d->buffer), &a, &b, FALSE);
  g_assert_cmpstr(selected, ==, text);
}

static void expect_text(Doc *d, const char *expected)
{
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(d->buffer), &start, &end);
  g_autofree char *text = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(d->buffer), &start, &end, FALSE);
  g_assert_cmpstr(text, ==, expected);
}

static gboolean heartbeat(gpointer data)
{
  *(gboolean *)data = TRUE;
  return G_SOURCE_REMOVE;
}

/* The previous synchronous sequence, used as a reference for replacement. */
static char *synchronous_replace_sequence(void)
{
  g_autoptr(GtkSourceBuffer) buffer = gtk_source_buffer_new(NULL);
  g_autoptr(GtkSourceSearchSettings) settings = gtk_source_search_settings_new();
  gtk_source_search_settings_set_wrap_around(settings, TRUE);
  gtk_source_search_settings_set_search_text(settings, "one");
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer), "one one one", -1);
  g_autoptr(GtkSourceSearchContext) search = gtk_source_search_context_new(buffer, settings);
  GtkTextIter from, a, b;
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(buffer), &from);
  g_assert_true(gtk_source_search_context_forward(search, &from, &a, &b, NULL));
  gtk_text_buffer_select_range(GTK_TEXT_BUFFER(buffer), &a, &b);
  g_assert_true(gtk_source_search_context_replace(search, &a, &b, "X", -1, NULL));
  gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(buffer), &a, &b);
  if (gtk_source_search_context_forward(search, &b, &a, &from, NULL))
    gtk_text_buffer_select_range(GTK_TEXT_BUFFER(buffer), &a, &from);
  g_assert_cmpuint(gtk_source_search_context_replace_all(search, "Y", -1, NULL), ==, 2);
  gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(buffer), &a, &b);
  return gtk_text_buffer_get_text(GTK_TEXT_BUFFER(buffer), &a, &b, FALSE);
}

static void test_deferred_actions(void)
{
  g_autoptr(GtkSourceSearchSettings) settings = gtk_source_search_settings_new();
  gtk_source_search_settings_set_wrap_around(settings, TRUE);
  Editor e = { .search_settings = settings };
  g_autoptr(GtkSourceBuffer) first = gtk_source_buffer_new(NULL), second = gtk_source_buffer_new(NULL);
  Doc a = { .editor = &e, .buffer = first }, b = { .editor = &e, .buffer = second };
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(first), "one two one two one", -1);
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(second), "one one one", -1);
  g_signal_connect(first, "notify::cursor-position", G_CALLBACK(on_cursor), &a);
  g_signal_connect(first, "notify::has-selection", G_CALLBACK(on_cursor), &a);
  g_signal_connect(first, "changed", G_CALLBACK(on_buffer_changed), &a);
  g_signal_connect(second, "notify::cursor-position", G_CALLBACK(on_cursor), &b);
  g_signal_connect(second, "changed", G_CALLBACK(on_buffer_changed), &b);
  cursor_at(&a, 0);
  gtk_source_search_settings_set_search_text(settings, "one");
  g_assert_true(start_doc_search(&a, FALSE));
  g_assert_cmpint(gtk_source_search_context_get_occurrences_count(a.search), ==, -1);
  gboolean responsive = FALSE;
  g_idle_add_full(G_PRIORITY_HIGH, heartbeat, &responsive, NULL);
  request_search_action(&a, FIND_FROM_START);
  request_search_action(&a, FIND_NEXT);
  request_search_action(&a, FIND_NEXT);
  request_search_action(&a, FIND_PREVIOUS);
  g_assert_cmpuint(g_queue_get_length(&a.search_actions), ==, 3); /* repeated next compacted */
  g_assert_cmpuint(a.search_steps, ==, 4);
  g_assert_false(gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(first)));
  g_assert_cmpint(gtk_source_search_context_get_occurrences_count(a.search), ==, -1);
  g_assert_false(responsive);
  g_main_context_iteration(NULL, FALSE);
  g_assert_true(responsive); /* input-priority work runs before searching */
  g_assert_false(g_queue_is_empty(&a.search_actions));
  wait_actions(&a);
  expect_selection(&a, 8, "one");
  request_search_action(&a, FIND_NEXT); /* a warm search is immediate */
  expect_selection(&a, 16, "one");
  g_assert_true(g_queue_is_empty(&a.search_actions));

  /* A cursor move or edit cancels obsolete navigation rather than jumping
   * back after a slow query has finished. */
  set_search_query(&e, &a, "two");
  g_assert_true(start_doc_search(&a, FALSE));
  for (guint i = 0; i <= MAX_SEARCH_ACTIONS; i++)
    request_search_action(&a, FIND_NEXT);
  g_assert_cmpuint(g_queue_get_length(&a.search_actions), ==, 1);
  g_assert_cmpuint(((SearchAction *)g_queue_peek_head(&a.search_actions))->repeats, ==, MAX_SEARCH_ACTIONS);
  g_assert_cmpuint(a.search_steps, ==, MAX_SEARCH_ACTIONS);
  g_assert_true(a.search_queue_full);
  set_search_query(&e, &a, "one");
  g_assert_true(start_doc_search(&a, FALSE));
  g_assert_true(g_queue_is_empty(&a.search_actions)); /* a new query supersedes old navigation */
  request_search_action(&a, FIND_NEXT);
  g_assert_false(g_queue_is_empty(&a.search_actions));
  cursor_at(&a, 2);
  g_assert_true(g_queue_is_empty(&a.search_actions));
  wait_actions(&a);
  g_assert_false(gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(first)));
  set_search_query(&e, &a, "two");
  g_assert_true(start_doc_search(&a, FALSE));
  request_search_action(&a, FIND_NEXT);
  g_assert_false(g_queue_is_empty(&a.search_actions));
  gtk_text_buffer_insert_at_cursor(GTK_TEXT_BUFFER(first), "!", -1);
  g_assert_true(g_queue_is_empty(&a.search_actions));
  wait_actions(&a);
  g_assert_false(gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(first)));

  /* Closing/switching while queued leaves no task or context alive. */
  set_search_query(&e, &a, "one");
  g_assert_true(start_doc_search(&a, FALSE));
  for (guint i = 0; i < MAX_SEARCH_ACTIONS + 4; i++)
    request_search_action(&a, i % 2 ? FIND_NEXT : FIND_PREVIOUS);
  g_assert_cmpuint(g_queue_get_length(&a.search_actions), ==, MAX_SEARCH_ACTIONS);
  g_assert_true(a.search_queue_full);
  GWeakRef old;
  g_weak_ref_init(&old, G_OBJECT(a.search));
  clear_doc_search(&a);
  g_assert_null(g_weak_ref_get(&old));
  g_weak_ref_clear(&old);
  g_assert_true(g_queue_is_empty(&a.search_actions));
  g_assert_false(a.search_queue_full);
  g_assert_cmpuint(a.search_steps, ==, 0);
  g_assert_cmpuint(a.search_idle, ==, 0);

  cursor_at(&b, 0);
  gtk_source_search_settings_set_search_text(settings, "one");
  g_assert_true(start_doc_search(&b, FALSE));
  request_search_action(&b, FIND_FROM_START);
  g_assert_false(g_queue_is_empty(&b.search_actions));
  g_assert_cmpuint(replace_matches(&b, "X", FALSE), ==, 1);
  /* The accepted edit is complete immediately (a following find may wait).
   * A save now cannot capture the original bytes or lose a queued mutation. */
  GtkTextIter before, after;
  gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(second), &before, &after);
  g_autofree char *after_one = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(second), &before, &after, FALSE);
  g_assert_cmpstr(after_one, ==, "X one one");
  g_assert_cmpuint(replace_matches(&b, "Y", TRUE), ==, 2);
  wait_actions(&b);
  GtkTextIter start, end;
  gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(second), &start, &end);
  g_autofree char *result = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(second), &start, &end, FALSE);
  g_autofree char *baseline = synchronous_replace_sequence();
  g_assert_cmpstr(result, ==, baseline);
  g_assert_cmpstr(result, ==, "X Y Y");
  g_assert_cmpint(gtk_source_search_context_get_occurrences_count(b.search), ==, 0);
  request_search_action(&b, FIND_NEXT); /* no matches, no pending work */
  g_assert_true(g_queue_is_empty(&b.search_actions));
  clear_doc_search(&b);

  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(second), "prefix target", -1);
  gtk_source_search_settings_set_search_text(settings, "target");
  cursor_at(&b, -1);
  g_assert_true(start_doc_search(&b, FALSE));
  request_search_action(&b, FIND_NEXT);
  request_search_action(&b, FIND_PREVIOUS);
  wait_actions(&b);
  expect_selection(&b, 7, "target"); /* one match, wrap in either direction */
  clear_doc_search(&b);
  g_signal_handlers_disconnect_by_data(first, &a);
  g_signal_handlers_disconnect_by_data(second, &b);
}

static void test_stale_generation(void)
{
  g_autoptr(GtkSourceSearchSettings) settings = gtk_source_search_settings_new();
  gtk_source_search_settings_set_wrap_around(settings, TRUE);
  Editor e = { .search_settings = settings };
  g_autoptr(GtkSourceBuffer) buffer = gtk_source_buffer_new(NULL);
  Doc d = { .editor = &e, .buffer = buffer };
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer), "one two one two", -1);
  cursor_at(&d, 0);
  set_search_query(&e, &d, "one");
  g_assert_true(start_doc_search(&d, FALSE));
  request_search_action(&d, FIND_FROM_START);
  g_assert_false(g_queue_is_empty(&d.search_actions));
  GWeakRef old;
  g_weak_ref_init(&old, G_OBJECT(d.search));
  /* Nonempty GtkSearchEntry edits don't emit search-changed immediately.
   * The old context and work must disappear before the delayed commit. */
  note_search_entry(&e, &d, "two");
  g_assert_true(e.query_pending);
  g_assert_cmpstr(gtk_source_search_settings_get_search_text(settings), ==, "one");
  g_assert_null(d.search);
  g_assert_null(g_weak_ref_get(&old));
  g_weak_ref_clear(&old);
  g_assert_true(g_queue_is_empty(&d.search_actions));
  request_search_action(&d, FIND_NEXT);
  g_assert_true(g_queue_is_empty(&d.search_actions));
  g_assert_false(gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(buffer)));

  set_search_query(&e, &d, "two");
  g_assert_false(e.query_pending);
  g_assert_true(start_doc_search(&d, FALSE));
  request_search_action(&d, FIND_FROM_START);
  request_search_action(&d, FIND_NEXT);
  wait_actions(&d);
  expect_selection(&d, 12, "two");

  /* A queued old-buffer find is forbidden once a load starts, even if a
   * source was already ready to dispatch. New requests are also gated. */
  set_search_query(&e, &d, "one");
  g_assert_true(start_doc_search(&d, FALSE));
  cursor_at(&d, 0);
  request_search_action(&d, FIND_NEXT);
  g_assert_false(g_queue_is_empty(&d.search_actions));
  d.loading = TRUE;
  process_search_action(&d);
  g_assert_true(g_queue_is_empty(&d.search_actions));
  request_search_action(&d, FIND_NEXT);
  g_assert_true(g_queue_is_empty(&d.search_actions));
  g_assert_false(gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(buffer)));
  d.loading = FALSE;
  clear_doc_search(&d);
}

static void test_replace_guards(void)
{
  g_autoptr(GtkSourceSearchSettings) settings = gtk_source_search_settings_new();
  gtk_source_search_settings_set_wrap_around(settings, TRUE);
  Editor e = { .search_settings = settings };
  g_autoptr(GtkSourceBuffer) buffer = gtk_source_buffer_new(NULL);
  Doc d = { .editor = &e, .buffer = buffer };
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(buffer), "one two one", -1);
  set_search_query(&e, &d, "one");
  g_assert_true(start_doc_search(&d, FALSE));
  request_search_action(&d, FIND_FROM_START);
  wait_actions(&d);
  expect_selection(&d, 0, "one");

  /* An in-progress load must not replace the old buffer. */
  d.loading = TRUE;
  g_assert_cmpuint(replace_matches(&d, "X", FALSE), ==, 0);
  g_assert_cmpuint(replace_matches(&d, "X", TRUE), ==, 0);
  expect_text(&d, "one two one");
  expect_selection(&d, 0, "one");
  d.loading = FALSE;
  g_assert_cmpuint(replace_matches(&d, "X", FALSE), ==, 1);
  wait_actions(&d);
  expect_text(&d, "X two one");
  clear_doc_search(&d);

  /* A pending search-entry edit must block stale replacements too. Pass no
   * doc to keep the selected context so this checks query_pending itself. */
  Editor pending = { .search_settings = settings };
  g_autoptr(GtkSourceBuffer) second = gtk_source_buffer_new(NULL);
  Doc b = { .editor = &pending, .buffer = second };
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(second), "one two one", -1);
  set_search_query(&pending, &b, "one");
  g_assert_true(start_doc_search(&b, FALSE));
  request_search_action(&b, FIND_FROM_START);
  wait_actions(&b);
  expect_selection(&b, 0, "one");
  note_search_entry(&pending, NULL, "two");
  g_assert_true(pending.query_pending);
  g_assert_nonnull(b.search);
  g_assert_cmpuint(replace_matches(&b, "X", FALSE), ==, 0);
  g_assert_cmpuint(replace_matches(&b, "X", TRUE), ==, 0);
  expect_text(&b, "one two one");
  expect_selection(&b, 0, "one");
  pending.query_pending = FALSE;
  g_assert_cmpuint(replace_matches(&b, "X", FALSE), ==, 1);
  wait_actions(&b);
  expect_text(&b, "X two one");
  clear_doc_search(&b);
  gtk_source_search_settings_set_search_text(settings, "");
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  gtk_source_init();
  g_test_add_func("/editor/search-scope", test_selected_search);
  g_test_add_func("/editor/deferred-actions", test_deferred_actions);
  g_test_add_func("/editor/stale-generation", test_stale_generation);
  g_test_add_func("/editor/replace-guards", test_replace_guards);
  return g_test_run();
}
