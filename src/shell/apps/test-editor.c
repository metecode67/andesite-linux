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
  wait_for_io(d);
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
  g_assert_true(gtk_source_search_context_get_buffer(d->search) == d->buffer);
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
  adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), other->page);
  wait_for_io(other);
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

static void test_replace(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestEditorReplace", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  Editor *e = editor_new(GTK_APPLICATION(app));
  Doc *d = doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
  gtk_text_buffer_set_text(GTK_TEXT_BUFFER(d->buffer), "one two one two", -1);
  gtk_editable_set_text(GTK_EDITABLE(e->search), "one");
  on_search_text(GTK_SEARCH_ENTRY(e->search), e);
  gtk_editable_set_text(GTK_EDITABLE(e->replace), "1");
  act_replace_one(NULL, NULL, e);
  check_text(d, "1 two one two");
  act_replace_all(NULL, NULL, e);
  check_text(d, "1 two 1 two");
  AdwDialog *toast = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(e->window));
  (void)toast;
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

  /* Saving under a new name chooses the language of the new name. */
  g_autofree char *pypath = g_build_filename(dir, "sample.py", NULL);
  g_autoptr(GFile) pyfile = g_file_new_for_path(pypath);
  write_file(d, pyfile, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  wait_for_io(d);
  language = gtk_source_buffer_get_language(d->buffer);
  g_assert_nonnull(language);
  g_assert_true(g_str_has_prefix(gtk_source_language_get_id(language), "python"));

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
  g_test_add_func("/editor/home-directory", test_home_directory);
  g_test_add_func("/editor/open-failure", test_open_failure);
  g_test_add_func("/editor/language", test_language);
  g_test_add_func("/editor/long-line", test_long_line);
  g_test_add_func("/editor/replace", test_replace);
  g_test_add_func("/editor/save-as", test_save_as);
  return g_test_run();
}
