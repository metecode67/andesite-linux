/* Exercise the real tab and its asynchronous GtkSourceView callbacks without
 * exporting private editor functions or creating a second application. */
#define main editor_main
#include "editor.c"
#undef main
#include <glib/gstdio.h>

static void wait_for_io(Doc *d)
{
  while (d->saving || d->loading)
    g_main_context_iteration(NULL, TRUE);
}

static void check_text(Doc *d, const char *want)
{
  GtkTextIter a, b;
  gtk_text_buffer_get_bounds(GTK_TEXT_BUFFER(d->buffer), &a, &b);
  g_autofree char *text = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(d->buffer), &a, &b, TRUE);
  g_assert_cmpstr(text, ==, want);
}

static void check_file_error(AdwDialog *dialog, const char *heading, const char *name)
{
  g_assert_true(ADW_IS_ALERT_DIALOG(dialog));
  g_assert_cmpstr(adw_alert_dialog_get_heading(ADW_ALERT_DIALOG(dialog)), ==, heading);
  const char *body = adw_alert_dialog_get_body(ADW_ALERT_DIALOG(dialog));
  const char *match = strstr(body, name);
  g_assert_nonnull(match);
  g_assert_null(strstr(match + strlen(name), name));
}

static void test_reload(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditor", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = g_build_filename(dir, "editor.txt", NULL);
  g_assert_true(g_file_set_contents(path, "first\n", -1, NULL));
  g_autoptr(GFile) file = g_file_new_for_path(path);
  load(d, file);
  wait_for_io(d);
  check_text(d, "first");
  g_assert_false(modified(d));

  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "unsaved", -1);
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), TRUE);
  on_reload(ADW_BANNER(d->banner), d);
  AdwDialog *question = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  g_assert_true(ADW_IS_ALERT_DIALOG(question));
  g_assert_cmpstr(adw_alert_dialog_get_default_response(ADW_ALERT_DIALOG(question)), ==, "cancel");
  adw_dialog_force_close(question);
  g_assert_false(d->loading);
  check_text(d, "unsaved");

  /* The file goes away between pressing Reload and reading it. */
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_autoptr(GtkSourceBuffer) old = g_object_ref(d->buffer);
  on_reload_answer(NULL, "reload", d->root);
  g_autoptr(GCancellable) modified_read = g_object_ref(d->read_cancel);
  /* A modified reload keeps its old buffer. Neither close request accepts
   * losing those edits while the read is in progress. */
  gtk_window_close(GTK_WINDOW(e->window));
  adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), d->page);
  g_assert_nonnull(d->page);
  g_assert_false(g_cancellable_is_cancelled(modified_read));
  check_text(d, "unsaved");
  wait_for_io(d);
  g_assert_null(d->read_cancel);
  g_assert_true(old == d->buffer);
  g_assert_true(modified(d));
  check_text(d, "unsaved");
  g_assert_true(gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)));
  AdwDialog *error = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  g_assert_true(ADW_IS_ALERT_DIALOG(error));
  adw_dialog_force_close(error);

  g_assert_true(g_file_set_contents(path, "updated\n", -1, NULL));
  on_reload_answer(NULL, "reload", d->root);
  wait_for_io(d);
  check_text(d, "updated");
  g_assert_false(modified(d));
  g_assert_null(d->search); /* no query, so no idle scan after reload */
  g_assert_true(gtk_text_view_get_buffer(GTK_TEXT_VIEW(d->view)) == GTK_TEXT_BUFFER(d->buffer));
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "saved", -1);
  save(d);
  g_assert_false(gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)));
  wait_for_io(d);
  g_assert_true(gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)));
  g_assert_false(modified(d));
  g_autofree char *saved = NULL;
  g_assert_true(g_file_get_contents(path, &saved, NULL, NULL));
  g_assert_cmpstr(saved, ==, "saved\n");

  /* Closing the tab during a load must not update the next one. */
  Doc *other = doc_new(e);
  g_autoptr(GtkWidget) hold = g_object_ref(other->root);
  load(other, file);
  g_autoptr(GCancellable) abandoned = g_object_ref(other->read_cancel);
  adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), other->page);
  g_assert_true(g_cancellable_is_cancelled(abandoned));
  wait_for_io(other);
  g_assert_null(other->read_cancel);
  g_assert_null(other->incoming);
  g_assert_null(other->page);
  g_assert_true(current(e) == d);

  /* A close requested during an in-progress save waits for that save. */
  Doc *copy = doc_new(e);
  g_autoptr(GtkWidget) saved_root = g_object_ref(copy->root);
  g_autofree char *dest = g_build_filename(dir, "copy.txt", NULL);
  g_autoptr(GFile) target = g_file_new_for_path(dest);
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(copy->buffer), "copy", -1);
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(copy->buffer), TRUE);
  g_autofree char *long_name = g_strnfill(120, 'a');
  g_autoptr(GFile) invalid = g_file_get_child(file, long_name);
  write_file(copy, invalid, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), copy->page);
  wait_for_io(copy);
  g_assert_nonnull(copy->page);
  g_assert_false(copy->close_after);
  g_assert_true(modified(copy));
  check_text(copy, "copy");
  g_assert_true(gtk_text_view_get_editable(GTK_TEXT_VIEW(copy->view)));
  error = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  /* A failed Save As must name the attempted target, even on an untitled tab. */
  check_file_error(error, "Cannot save the file", long_name);
  adw_dialog_force_close(error);

  write_file(copy, target, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), copy->page);
  g_assert_nonnull(copy->page);
  wait_for_io(copy);
  g_assert_null(copy->page);
  g_autofree char *contents = NULL;
  g_assert_true(g_file_get_contents(dest, &contents, NULL, NULL));
  g_assert_cmpstr(contents, ==, "copy\n");
  g_assert_cmpint(g_unlink(dest), ==, 0);
  gtk_window_close(GTK_WINDOW(e->window));
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_save_as(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorSaveAs", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-saveas-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *long_name = g_strnfill(120, 'b');
  g_autofree char *path = g_build_filename(dir, long_name, NULL);
  g_autoptr(GFile) target = g_file_new_for_path(path);
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "saved elsewhere", -1);
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), TRUE);
  write_file(d, target, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  wait_for_io(d);
  g_assert_false(modified(d));
  GFile *location = gtk_source_file_get_location(d->file);
  g_assert_nonnull(location);
  g_assert_true(g_file_equal(location, target));
  g_autofree char *name = doc_name(d);
  g_assert_cmpstr(name, ==, long_name);
  g_autofree char *contents = NULL;
  g_assert_true(g_file_get_contents(path, &contents, NULL, NULL));
  g_assert_cmpstr(contents, ==, "saved elsewhere\n");

  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), TRUE);
  adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), d->page);
  AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  g_assert_true(ADW_IS_ALERT_DIALOG(dialog));
  g_assert_nonnull(strstr(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(dialog)), long_name));
  g_assert_cmpstr(adw_alert_dialog_get_close_response(ADW_ALERT_DIALOG(dialog)), ==, "cancel");
  adw_dialog_force_close(dialog);
  g_assert_true(current(e) == d);
  g_assert_true(modified(d));
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), FALSE);
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
  gtk_window_close(GTK_WINDOW(e->window));
}

static void set_query(Editor *e, const char *text)
{
  gtk_editable_set_text(GTK_EDITABLE(e->search), text);
  const char *want = *text ? text : NULL;
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (g_strcmp0(gtk_source_search_settings_get_search_text(e->search_settings), want)) {
    g_assert_cmpint(g_get_monotonic_time(), <, deadline);
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
}

static void wait_search(Doc *d)
{
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (d->search && (gtk_source_search_context_get_occurrences_count(d->search) < 0 ||
         !g_queue_is_empty(&d->search_actions) || d->search_idle)) {
    g_assert_cmpint(g_get_monotonic_time(), <, deadline);
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
}

static void wait_focus(Editor *e, GtkWidget *wanted)
{
  GtkWidget *focus;
  gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
  do {
    focus = gtk_root_get_focus(GTK_ROOT(e->window));
    if (focus && (focus == wanted || gtk_widget_is_ancestor(focus, wanted)))
      return;
    while (g_main_context_iteration(NULL, FALSE))
      ;
    g_usleep(1000);
  } while (g_get_monotonic_time() < deadline);
  g_assert_nonnull(focus);
  g_assert_true(focus == wanted || gtk_widget_is_ancestor(focus, wanted));
}

static void test_replace(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorReplace", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "one two one two", -1);
  set_query(e, "one");
  gtk_editable_set_text(GTK_EDITABLE(e->replace), "1");
  act_replace_one(NULL, NULL, e);
  check_text(d, "1 two one two"); /* mutation is complete before a save */
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-replace-save-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = g_build_filename(dir, "replace.txt", NULL);
  g_autoptr(GFile) file = g_file_new_for_path(path);
  write_file(d, file, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  g_assert_true(g_queue_is_empty(&d->search_actions));
  wait_for_io(d);
  g_autofree char *saved = NULL;
  g_assert_true(g_file_get_contents(path, &saved, NULL, NULL));
  g_assert_cmpstr(saved, ==, "1 two one two\n");
  act_replace_all(NULL, NULL, e);
  check_text(d, "1 two 1 two");
  wait_search(d);
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), FALSE);
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
  AdwDialog *toast = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  (void)toast;
  gtk_window_close(GTK_WINDOW(e->window));
}

static void wait_matches(Doc *d, int expected)
{
  wait_search(d);
  g_assert_nonnull(d->search);
  g_assert_cmpint(gtk_source_search_context_get_occurrences_count(d->search), ==, expected);
}

static void assert_match(Doc *d, int offset, const char *wanted)
{
  GtkTextIter a, b;
  g_assert_true(gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(d->buffer), &a, &b));
  g_autofree char *actual = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(d->buffer), &a, &b, FALSE);
  g_assert_cmpstr(actual, ==, wanted);
  g_assert_cmpint(gtk_text_iter_get_offset(&a), ==, offset);
}

static void test_search_tabs(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorSearchTabs", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *first = doc_new(e);
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(first->buffer), "one two one", -1);
  Doc *second = doc_new(e);
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(second->buffer), "one three one one", -1);
  gtk_window_present(GTK_WINDOW(e->window));
  AdwTabView *tabs = ADW_TAB_VIEW(e->tabs);
  g_assert_true(current(e) == second);
  g_assert_null(first->search);
  g_assert_null(second->search); /* neither tab has a query yet */
  adw_tab_view_set_selected_page(tabs, first->page);
  g_assert_null(second->search);

  open_search(e, FALSE);
  g_assert_true(gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(e->search_bar)));
  set_query(e, "one");
  wait_matches(first, 2);
  g_assert_null(second->search);
  wait_focus(e, e->search);
  g_assert_true(gtk_source_search_context_get_highlight(first->search));

  /* Switch before idle work for the new query has been delivered; the old
   * context must be disposed, not merely have its highlights disabled. */
  set_query(e, "three");
  GWeakRef old;
  g_weak_ref_init(&old, G_OBJECT(first->search));
  adw_tab_view_set_selected_page(tabs, second->page);
  g_assert_null(first->search);
  g_assert_null(g_weak_ref_get(&old));
  g_weak_ref_clear(&old);
  wait_matches(second, 1);
  g_assert_cmpstr(gtk_source_search_settings_get_search_text(e->search_settings), ==, "three");

  GtkTextIter it;
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(second->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(second->buffer), &it);
  set_query(e, "one");
  if (gtk_source_search_context_get_occurrences_count(second->search) < 0)
    g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(e->count)), ==, "…");
  /* First match, next twice, previous: preserve the same final selection
   * whether GTK has finished its scan yet or these actions are queued. */
  act_find_next(NULL, NULL, e);
  act_find_next(NULL, NULL, e);
  act_find_previous(NULL, NULL, e);
  wait_matches(second, 3);
  assert_match(second, 10, "one");
  gtk_text_buffer_get_end_iter(GTK_TEXT_BUFFER(second->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(second->buffer), &it);
  act_find_next(NULL, NULL, e);
  assert_match(second, 0, "one"); /* wrap forward */
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(second->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(second->buffer), &it);
  act_find_previous(NULL, NULL, e);
  assert_match(second, 14, "one"); /* wrap backward */
  /* GTK closes its search bar by clearing the connected entry, exactly as
   * before the optimization. No hidden empty-query context, no F3 jump. */
  gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(e->search_bar), FALSE);
  g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(e->search)), ==, "");
  g_assert_null(gtk_source_search_settings_get_search_text(e->search_settings));
  g_assert_null(second->search);
  g_assert_true(g_queue_is_empty(&second->search_actions));
  wait_focus(e, second->view);
  act_find_next(NULL, NULL, e);
  g_assert_null(second->search);
  assert_match(second, 14, "one");
  /* Reopening Find uses the selected text, and focuses the entry again. */
  open_search(e, TRUE);
  g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(e->search)), ==, "one");
  set_query(e, "one");
  wait_matches(second, 3);
  wait_focus(e, e->search);
  g_assert_true(gtk_source_search_context_get_highlight(second->search));
  gtk_text_buffer_get_end_iter(GTK_TEXT_BUFFER(second->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(second->buffer), &it);
  act_find_next(NULL, NULL, e);
  assert_match(second, 0, "one");
  gtk_editable_set_text(GTK_EDITABLE(e->replace), "X");
  act_replace_one(NULL, NULL, e);
  wait_matches(second, 2);
  act_replace_all(NULL, NULL, e);
  wait_matches(second, 0);
  check_text(second, "X three X X");
  check_text(first, "one two one");

  /* A background load must not reattach a search; returning to that
   * document uses the current query and its new buffer. */
  set_query(e, "two");
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-search-tabs-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = g_build_filename(dir, "search.txt", NULL);
  g_assert_true(g_file_set_contents(path, "two two\n", -1, NULL));
  g_autoptr(GFile) file = g_file_new_for_path(path);
  load(first, file);
  wait_for_io(first);
  g_assert_null(first->search);
  adw_tab_view_set_selected_page(tabs, first->page);
  g_assert_null(second->search);
  wait_matches(first, 2);
  g_assert_true(gtk_source_search_context_get_buffer(first->search) == first->buffer);

  g_assert_true(g_file_set_contents(path, "two one two two\n", -1, NULL));
  g_weak_ref_init(&old, G_OBJECT(first->search));
  on_reload_answer(NULL, "reload", first->root);
  wait_for_io(first);
  g_assert_null(g_weak_ref_get(&old));
  g_weak_ref_clear(&old);
  wait_matches(first, 3);
  g_assert_true(gtk_source_search_context_get_buffer(first->search) == first->buffer);
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(first->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(first->buffer), &it);
  act_find_next(NULL, NULL, e);
  assert_match(first, 0, "two");
  g_assert_cmpint(g_unlink(path), ==, 0);
  on_reload_answer(NULL, "reload", first->root);
  g_assert_true(g_queue_is_empty(&first->search_actions));
  wait_for_io(first);
  wait_matches(first, 3);
  assert_match(first, 0, "two");
  g_assert_true(gtk_source_search_context_get_highlight(first->search));
  AdwDialog *error = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  g_assert_true(ADW_IS_ALERT_DIALOG(error));
  adw_dialog_force_close(error);
  g_assert_true(g_file_set_contents(path, "two one two two\n", -1, NULL));
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(first->buffer), FALSE);
  g_weak_ref_init(&old, G_OBJECT(first->search));
  adw_tab_view_close_page(tabs, first->page);
  g_assert_null(g_weak_ref_get(&old));
  g_weak_ref_clear(&old);
  g_assert_true(current(e) == second);
  wait_matches(second, 0);
  set_query(e, "");
  g_assert_null(second->search);
  act_find_next(NULL, NULL, e); /* empty query is still a no-op */
  g_assert_null(second->search);
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(second->buffer), FALSE);
  gtk_window_close(GTK_WINDOW(e->window));
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* gtk_editable_set_text() may emit an intermediate empty change.
 * Keep both edits nonempty to exercise GtkSearchEntry's real debounce. */
static void nonempty_query_edit(Editor *e, const char *text)
{
  GtkEditable *entry = GTK_EDITABLE(e->search);
  int old = g_utf8_strlen(gtk_editable_get_text(entry), -1);
  g_assert_cmpint(old, >, 0);
  g_assert_true(*text != '\0');
  int position = old;
  gtk_editable_insert_text(entry, text, -1, &position);
  gtk_editable_delete_text(entry, 0, old);
  g_assert_cmpstr(gtk_editable_get_text(entry), ==, text);
}

static void count_search_notification(GtkSearchEntry *entry, gpointer data)
{
  (void)entry;
  (*(guint *)data)++;
}

static void observe_debounce_notification(Editor *e, guint *notifications)
{
  if (*notifications) {
    /* A slow scan may have dispatched GTK's delayed notification before the
     * cursor moved. Exercise the duplicate notification after the move too. */
    g_assert_cmpuint(*notifications, ==, 1);
    g_test_message("debounce: delayed notification arrived during scan; replay after cursor move");
    g_signal_emit_by_name(e->search, "search-changed");
    g_assert_cmpuint(*notifications, ==, 2);
    return;
  }
  /* Wait for the real GtkSearchEntry signal, not an assumed elapsed time. */
  g_test_message("debounce: waiting for delayed search-changed after cursor move");
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (!*notifications) {
    g_assert_cmpint(g_get_monotonic_time(), <, deadline);
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
  g_assert_cmpuint(*notifications, ==, 1);
}

static void test_search_debounce(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorDebounce", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  open_search(e, TRUE);
  gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(e->search), 400);

  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "one two one two", -1);
  GtkTextIter it;
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(d->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->buffer), &it);
  set_query(e, "one");
  wait_matches(d, 2);

  /* The entry changes immediately; the old query is still committed until
   * its GtkSearchEntry delay expires. Replace must use what the user sees. */
  nonempty_query_edit(e, "two");
  g_assert_true(e->query_pending);
  g_assert_cmpstr(gtk_source_search_settings_get_search_text(e->search_settings), ==, "one");
  g_assert_null(d->search);
  g_assert_true(g_queue_is_empty(&d->search_actions));
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(e->count)), ==, "…");
  gtk_editable_set_text(GTK_EDITABLE(e->replace), "X");
  act_replace_all(NULL, NULL, e);
  check_text(d, "one X one X");
  g_assert_cmpstr(gtk_source_search_settings_get_search_text(e->search_settings), ==, "two");
  g_assert_false(e->query_pending);
  wait_matches(d, 0);

  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "one two one two", -1);
  /* Whole-entry replacement/clear can run the synchronous empty-query
   * notification first. That path must also leave no stale work. */
  gtk_editable_set_text(GTK_EDITABLE(e->search), "");
  g_assert_false(e->query_pending);
  g_assert_null(gtk_source_search_settings_get_search_text(e->search_settings));
  g_assert_null(d->search);
  g_assert_true(g_queue_is_empty(&d->search_actions));
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(d->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->buffer), &it);
  act_find_next(NULL, NULL, e);
  act_replace_all(NULL, NULL, e);
  g_assert_false(gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(d->buffer)));
  check_text(d, "one two one two");

  set_query(e, "two");
  wait_matches(d, 2);
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(d->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->buffer), &it);
  guint notifications = 0;
  gulong notification = g_signal_connect_after(e->search, "search-changed",
                                                G_CALLBACK(count_search_notification), &notifications);
  nonempty_query_edit(e, "one");
  g_assert_true(e->query_pending);
  g_assert_cmpstr(gtk_source_search_settings_get_search_text(e->search_settings), ==, "two");
  g_assert_cmpuint(notifications, ==, 0);
  g_signal_emit_by_name(e->search, "activate"); /* Enter before debounce */
  g_assert_false(e->query_pending);
  g_assert_cmpstr(gtk_source_search_settings_get_search_text(e->search_settings), ==, "one");
  wait_matches(d, 2);
  g_test_message("debounce: Enter before the delay selects second match");
  assert_match(d, 8, "one"); /* automatic first result, then explicit Next */
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(d->buffer), &it);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->buffer), &it);
  /* The delayed search-changed must not reselect a match after the user
   * moved the cursor. Its already committed query is not a new search. */
  observe_debounce_notification(e, &notifications);
  g_signal_handler_disconnect(e->search, notification);
  g_test_message("debounce: repeated notification preserves cursor and empty queue");
  g_assert_false(gtk_text_buffer_get_has_selection(GTK_TEXT_BUFFER(d->buffer)));
  g_assert_true(g_queue_is_empty(&d->search_actions));
  g_assert_cmpuint(d->search_steps, ==, 0);
  g_assert_cmpuint(d->search_idle, ==, 0);
  g_assert_cmpstr(gtk_source_search_settings_get_search_text(e->search_settings), ==, "one");
  act_find_next(NULL, NULL, e);
  g_test_message("debounce: later warm F3 selects first match immediately");
  assert_match(d, 0, "one"); /* later warm F3 still works */
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), FALSE);
  gtk_window_close(GTK_WINDOW(e->window));
}

static gboolean menu_has_language(GMenuModel *model, const char *id)
{
  for (int i = 0; i < g_menu_model_get_n_items(model); i++) {
    g_autoptr(GMenuModel) sub = g_menu_model_get_item_link(model, i, G_MENU_LINK_SUBMENU);
    if (sub && menu_has_language(sub, id))
      return TRUE;
    g_autoptr(GVariant) action = g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_ACTION, G_VARIANT_TYPE_STRING);
    g_autoptr(GVariant) target = g_menu_model_get_item_attribute_value(model, i, G_MENU_ATTRIBUTE_TARGET, G_VARIANT_TYPE_STRING);
    if (action && target && g_str_equal(g_variant_get_string(action, NULL), "win.language") &&
        g_str_equal(g_variant_get_string(target, NULL), id))
      return TRUE;
  }
  return FALSE;
}

static void test_lazy_language_menu(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorLazyLanguage", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));

  Editor *e = editor_new(GTK_APPLICATION(app));
  doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  g_assert_null(gtk_menu_button_get_menu_model(GTK_MENU_BUTTON(e->language)));
  g_assert_null(gtk_menu_button_get_popover(GTK_MENU_BUTTON(e->language)));
  /* Closing a window which never opens the selector needs no menu. */
  gtk_window_close(GTK_WINDOW(e->window));

  e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  GtkMenuButton *button = GTK_MENU_BUTTON(e->language);
  g_assert_cmpstr(gtk_menu_button_get_label(button), ==, "Plain Text");
  g_assert_null(gtk_menu_button_get_menu_model(button));
  g_assert_null(gtk_menu_button_get_popover(button));

  /* Activate the real button, as keyboard/accessibility activation does.
   * Wait for the anchor's layout, then for GTK's activation animation. */
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while ((!gtk_widget_get_mapped(e->language) || gtk_widget_get_width(e->language) <= 0) &&
         g_get_monotonic_time() < deadline) {
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
  g_assert_true(gtk_widget_get_mapped(e->language));
  g_assert_cmpint(gtk_widget_get_width(e->language), >, 0);
  g_assert_true(gtk_widget_activate(e->language));
  deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (!gtk_menu_button_get_menu_model(button) && g_get_monotonic_time() < deadline) {
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
  GMenuModel *model = gtk_menu_button_get_menu_model(button);
  g_assert_nonnull(model);
  g_autoptr(GMenuModel) hold = g_object_ref(model);
  GtkPopover *popover = gtk_menu_button_get_popover(button);
  g_assert_nonnull(popover);
  g_autoptr(GtkPopover) hold_popover = g_object_ref(popover);
  g_assert_true(gtk_menu_button_get_active(button));
  g_assert_true(gtk_widget_get_visible(GTK_WIDGET(popover)));
  g_assert_true(menu_has_language(model, ""));
  g_assert_true(menu_has_language(model, "c"));

  gtk_menu_button_popdown(button);
  gtk_menu_button_popup(button);
  g_assert_true(gtk_menu_button_get_active(button));
  g_assert_true(gtk_menu_button_get_menu_model(button) == model);
  g_assert_true(gtk_menu_button_get_popover(button) == popover);
  gtk_menu_button_popdown(button);
  g_clear_object(&hold_popover);
  g_clear_object(&hold);

  g_assert_true(gtk_widget_activate_action(e->language, "win.language", "s", "c"));
  GtkSourceLanguage *language = gtk_source_buffer_get_language(d->buffer);
  g_assert_nonnull(language);
  g_assert_cmpstr(gtk_source_language_get_id(language), ==, "c");
  g_assert_cmpstr(gtk_menu_button_get_label(button), ==, gtk_source_language_get_name(language));
  g_assert_true(gtk_widget_activate_action(e->language, "win.language", "s", ""));
  g_assert_null(gtk_source_buffer_get_language(d->buffer));
  g_assert_cmpstr(gtk_menu_button_get_label(button), ==, "Plain Text");
  gtk_window_close(GTK_WINDOW(e->window));
}

static void test_language(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorLanguage", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-language-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *cpath = g_build_filename(dir, "sample.c", NULL);
  g_assert_true(g_file_set_contents(cpath, "int main(void) { return 0; }\n", -1, NULL));
  g_autoptr(GFile) cfile = g_file_new_for_path(cpath);
  load(d, cfile);
  wait_for_io(d);
  GtkSourceLanguage *language = gtk_source_buffer_get_language(d->buffer);
  g_assert_nonnull(language);
  g_assert_cmpstr(gtk_source_language_get_id(language), ==, "c");
  g_assert_null(gtk_menu_button_get_menu_model(GTK_MENU_BUTTON(e->language)));

  /* Saving under a new name chooses the language of the new name. */
  g_autofree char *pypath = g_build_filename(dir, "sample.py", NULL);
  g_autoptr(GFile) pyfile = g_file_new_for_path(pypath);
  write_file(d, pyfile, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  wait_for_io(d);
  language = gtk_source_buffer_get_language(d->buffer);
  g_assert_nonnull(language);
  g_assert_true(g_str_has_prefix(gtk_source_language_get_id(language), "python"));
  g_assert_null(gtk_menu_button_get_menu_model(GTK_MENU_BUTTON(e->language)));

  /* An explicit language choice, including Plain Text, survives saving and reloading. */
  g_autoptr(GVariant) plain = g_variant_ref_sink(g_variant_new_string(""));
  act_language(NULL, plain, e);
  g_assert_null(gtk_source_buffer_get_language(d->buffer));
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "# plain\n", -1);
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), TRUE);
  write_file(d, pyfile, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  wait_for_io(d);
  g_assert_null(gtk_source_buffer_get_language(d->buffer));

  g_autoptr(GVariant) c = g_variant_ref_sink(g_variant_new_string("c"));
  act_language(NULL, c, e);
  g_assert_cmpstr(gtk_source_language_get_id(gtk_source_buffer_get_language(d->buffer)), ==, "c");
  g_assert_true(g_file_set_contents(pypath, "/* updated */\n", -1, NULL));
  on_reload_answer(NULL, "reload", d->root);
  wait_for_io(d);
  g_assert_cmpstr(gtk_source_language_get_id(gtk_source_buffer_get_language(d->buffer)), ==, "c");
  check_text(d, "/* updated */");

  gtk_window_close(GTK_WINDOW(e->window));
  g_assert_cmpint(g_unlink(cpath), ==, 0);
  g_assert_cmpint(g_unlink(pypath), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_open_failure(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorOpenFail", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-openfail-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *long_name = g_strnfill(120, 'c');
  g_autoptr(GFile) parent = g_file_new_for_path(dir);
  g_autoptr(GFile) file = g_file_get_child(parent, long_name);
  g_assert_true(g_file_make_directory(file, NULL, NULL));
  load(d, file);
  /* A failed load closes the old tab; do not touch its Doc after that. */
  gint64 deadline = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (!adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window)) &&
         g_get_monotonic_time() < deadline) {
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_cmpint(adw_tab_view_get_n_pages(ADW_TAB_VIEW(e->tabs)), ==, 1);
  Doc *fresh = current(e);
  g_assert_nonnull(fresh);
  g_assert_false(modified(fresh));
  g_autofree char *fresh_name = doc_name(fresh);
  g_assert_true(g_str_has_prefix(fresh_name, "Untitled"));
  AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  check_file_error(dialog, "Cannot open the file", long_name);
  adw_dialog_force_close(dialog);
  while (g_main_context_iteration(NULL, FALSE))
    ;

  /* Some backends return a reason without a path. Keep both pieces. */
  show_file_error(fresh, "Cannot open the file", file, "Permission denied");
  dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  check_file_error(dialog, "Cannot open the file", long_name);
  g_assert_nonnull(strstr(adw_alert_dialog_get_body(ADW_ALERT_DIALOG(dialog)), "Permission denied"));
  adw_dialog_force_close(dialog);
  g_assert_true(g_file_delete(file, NULL, NULL));
  gtk_window_close(GTK_WINDOW(e->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_long_line(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorLongLine", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-long-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = g_build_filename(dir, "long.txt", NULL);
  g_autofree char *long_text = g_strconcat(g_strnfill(WRAP_LIMIT + 100, 'x'), "\n", NULL);
  g_assert_true(g_file_set_contents(path, long_text, -1, NULL));
  g_autoptr(GFile) file = g_file_new_for_path(path);
  load(d, file);
  wait_for_io(d);
  g_assert_true(gtk_text_buffer_get_char_count(GTK_TEXT_BUFFER(d->buffer)) > WRAP_LIMIT);
  g_assert_cmpint(gtk_text_view_get_wrap_mode(GTK_TEXT_VIEW(d->view)), ==, GTK_WRAP_NONE);

  /* A normal file keeps the configured word wrapping. */
  g_assert_true(g_file_set_contents(path, "short line\n", -1, NULL));
  on_reload_answer(NULL, "reload", d->root);
  wait_for_io(d);
  check_text(d, "short line");
  g_assert_cmpint(gtk_text_view_get_wrap_mode(GTK_TEXT_VIEW(d->view)), ==, GTK_WRAP_WORD_CHAR);

  gtk_window_close(GTK_WINDOW(e->window));
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_close_loading(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorCloseLoading", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-editor-close-load-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = g_build_filename(dir, "reading.txt", NULL);
  g_autofree char *contents = g_strnfill(65536, 'x');
  for (guint i = 63; i < 65536; i += 64)
    contents[i] = '\n';
  g_assert_true(g_file_set_contents(path, contents, -1, NULL));
  g_autoptr(GFile) file = g_file_new_for_path(path);

  for (guint mode = 0; mode < 3; mode++) {
    Editor *e = editor_new(GTK_APPLICATION(app));
    Doc *d = doc_new(e);
    g_autoptr(GtkWidget) hold = g_object_ref(d->root);
    gtk_window_present(GTK_WINDOW(e->window));
    load(d, file);
    g_autoptr(GCancellable) read = g_object_ref(d->read_cancel);
    if (mode == 1) {
      /* The loader has finished but its worker scan result has not yet
       * been dispatched; closing must invalidate this result too. */
      while (d->incoming && d->loading)
        g_main_context_iteration(NULL, TRUE);
      g_assert_true(d->loading);
      g_assert_null(d->incoming);
    }
    if (mode == 0) {
      /* Hiding an ordinary window must not cancel its active read. */
      gtk_widget_set_visible(e->window, FALSE);
      g_assert_false(g_cancellable_is_cancelled(read));
      gtk_window_present(GTK_WINDOW(e->window));
    }
    /* Keep a reference in the forced-destroy case, proving cancellation
     * does not depend on the window's final dispose. */
    g_autoptr(GtkWindow) keep_window = mode == 2 ? g_object_ref(GTK_WINDOW(e->window)) : NULL;
    if (mode == 2) {
      g_assert_true(gtk_widget_get_realized(e->window));
      gtk_window_destroy(GTK_WINDOW(e->window));
    } else {
      gtk_window_close(GTK_WINDOW(e->window));
    }
    g_assert_null(d->page);
    g_assert_true(g_cancellable_is_cancelled(read));
    wait_for_io(d);
    g_assert_null(d->incoming);
    g_assert_null(d->read_cancel);
    g_assert_null(d->page);
  }
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_home_directory(void)
{
  const char *home = g_get_home_dir();
  g_assert_nonnull(home);
  g_assert_cmpstr(short_directory(home), ==, "~");
  g_autofree char *inside = g_build_filename(home, "Documents", NULL);
  g_autofree char *shown = short_directory(inside);
  g_autofree char *want = g_strconcat("~", inside + strlen(home), NULL);
  g_assert_cmpstr(shown, ==, want);
  g_autofree char *sibling = g_strconcat(home, "2", NULL);
  g_autofree char *sibling_shown = short_directory(sibling);
  g_assert_cmpstr(sibling_shown, ==, sibling);
  g_autofree char *under = g_build_filename(sibling, "notes", NULL);
  g_autofree char *under_shown = short_directory(under);
  g_assert_cmpstr(under_shown, ==, under);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  adw_init();
  gtk_source_init();
  g_test_add_func("/editor/reload", test_reload);
  g_test_add_func("/editor/close-loading", test_close_loading);
  g_test_add_func("/editor/home-directory", test_home_directory);
  g_test_add_func("/editor/open-failure", test_open_failure);
  g_test_add_func("/editor/lazy-language-menu", test_lazy_language_menu);
  g_test_add_func("/editor/language", test_language);
  g_test_add_func("/editor/long-line", test_long_line);
  g_test_add_func("/editor/replace", test_replace);
  g_test_add_func("/editor/search-tabs", test_search_tabs);
  g_test_add_func("/editor/search-debounce", test_search_debounce);
  g_test_add_func("/editor/save-as", test_save_as);
  return g_test_run();
}
