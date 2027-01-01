/* Empty Trash lists the trash off the main loop, then asks for confirmation. */
#include "jobs.h"
#include <adwaita.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <string.h>

#define TRASH_ITEMS 5000

static char *data_dir;
static AdwApplication *app;
static AdwApplicationWindow *window;
static gboolean finished;

static void pump_until(gboolean (*ready)(void), gint64 timeout_us)
{
  gint64 end = g_get_monotonic_time() + timeout_us;
  while (!ready() && g_get_monotonic_time() < end) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(1000);
  }
}

static gboolean dialog_visible(void)
{
  return adw_application_window_get_visible_dialog(window) != NULL;
}

static void make_trash(void)
{
  g_autofree char *dir = g_build_filename(data_dir, "Trash", NULL);
  g_autofree char *files = g_build_filename(dir, "files", NULL);
  g_autofree char *info = g_build_filename(dir, "info", NULL);
  g_assert_cmpint(g_mkdir_with_parents(files, 0700), ==, 0);
  g_assert_cmpint(g_mkdir_with_parents(info, 0700), ==, 0);
  for (guint i = 0; i < TRASH_ITEMS; i++) {
    g_autofree char *name = g_strdup_printf("item-%05u", i);
    g_autofree char *file = g_build_filename(files, name, NULL);
    g_autofree char *meta_name = g_strconcat(name, ".trashinfo", NULL);
    g_autofree char *meta = g_build_filename(info, meta_name, NULL);
    g_autofree char *text = g_strdup_printf("[Trash Info]\nPath=/tmp/%s\nDeletionDate=2026-12-31T00:00:00\n", name);
    g_assert_true(g_file_set_contents(file, "", 0, NULL));
    g_assert_true(g_file_set_contents(meta, text, -1, NULL));
  }
}

static void remove_trash(void)
{
  const char *paths[] = { data_dir, NULL };
  FileOp *op = file_op_new(OP_DELETE, paths, NULL);
  GError *e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  file_op_free(op);
}

static gboolean finish(gpointer data)
{
  g_application_quit(G_APPLICATION(app));
  return G_SOURCE_REMOVE;
}

typedef struct { gboolean called, ok; } Done;

static void job_done(gboolean ok, GPtrArray *results, gpointer data)
{
  Done *done = data;
  done->called = TRUE;
  done->ok = ok;
}

static gboolean jobs_shown(void) { return g_list_model_get_n_items(files_jobs()) > 0; }

static AdwApplicationWindow *question_window;
static gboolean question_dialog_visible(void) { return question_window && adw_application_window_get_visible_dialog(question_window) != NULL; }

static Done *wait_done;
static gboolean done_called(void) { return wait_done && wait_done->called; }
static gboolean no_question_dialog(void) { return question_window && adw_application_window_get_visible_dialog(question_window) == NULL; }

static void remove_tree(const char *path)
{
  const char *paths[] = { path, NULL };
  FileOp *op = file_op_new(OP_DELETE, paths, NULL);
  GError *e = NULL;
  g_assert_true(file_op_run(op, NULL, &e));
  g_assert_no_error(e);
  file_op_free(op);
}

static char *make_conflict(const char *prefix, char **source, char **target)
{
  char *dir = g_dir_make_tmp(prefix, NULL);
  g_assert_nonnull(dir);
  g_autofree char *from = g_build_filename(dir, "source", NULL), *to = g_build_filename(dir, "target", NULL);
  g_assert_cmpint(g_mkdir_with_parents(from, 0700), ==, 0);
  g_assert_cmpint(g_mkdir_with_parents(to, 0700), ==, 0);
  *source = g_build_filename(from, "file.txt", NULL);
  *target = g_build_filename(to, "file.txt", NULL);
  g_assert_true(g_file_set_contents(*source, "new", -1, NULL));
  g_assert_true(g_file_set_contents(*target, "old", -1, NULL));
  return dir;
}

static void assert_target_unchanged(const char *target)
{
  g_autofree char *text = NULL;
  g_assert_true(g_file_get_contents(target, &text, NULL, NULL));
  g_assert_cmpstr(text, ==, "old");
}

static void test_cancel_conflict(void)
{
  g_autofree char *source = NULL, *target = NULL;
  g_autofree char *dir = make_conflict("andesite-job-cancel-XXXXXX", &source, &target);
  Done done = { 0 };
  wait_done = &done;
  question_window = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
  gtk_window_present(GTK_WINDOW(question_window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  const char *paths[] = { source, NULL };
  g_autofree char *dest = g_path_get_dirname(target);
  files_job_start(GTK_WIDGET(question_window), file_op_new(OP_COPY, paths, dest), FALSE, job_done, &done);
  pump_until(question_dialog_visible, 5 * G_TIME_SPAN_SECOND);
  g_assert_nonnull(adw_application_window_get_visible_dialog(question_window));
  pump_until(jobs_shown, 3 * G_TIME_SPAN_SECOND);
  g_assert_cmpuint(g_list_model_get_n_items(files_jobs()), ==, 1);
  FilesJob *job = g_list_model_get_item(files_jobs(), 0);
  g_assert_nonnull(job);
  files_job_cancel(job);
  g_object_unref(job);
  pump_until(done_called, 3 * G_TIME_SPAN_SECOND);
  g_assert_true(done.called);
  g_assert_false(done.ok);
  pump_until(no_question_dialog, 2 * G_TIME_SPAN_SECOND);
  g_assert_null(adw_application_window_get_visible_dialog(question_window));
  g_assert_cmpuint(g_list_model_get_n_items(files_jobs()), ==, 0);
  assert_target_unchanged(target);
  gtk_window_destroy(GTK_WINDOW(question_window));
  question_window = NULL;
  while (g_main_context_iteration(NULL, FALSE))
    ;
  wait_done = NULL;
  remove_tree(dir);
}

static void test_close_parent_conflict(void)
{
  g_autofree char *source = NULL, *target = NULL;
  g_autofree char *dir = make_conflict("andesite-job-parent-XXXXXX", &source, &target);
  Done done = { 0 };
  wait_done = &done;
  question_window = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
  gtk_window_present(GTK_WINDOW(question_window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  const char *paths[] = { source, NULL };
  g_autofree char *dest = g_path_get_dirname(target);
  files_job_start(GTK_WIDGET(question_window), file_op_new(OP_COPY, paths, dest), FALSE, job_done, &done);
  pump_until(question_dialog_visible, 5 * G_TIME_SPAN_SECOND);
  g_assert_nonnull(adw_application_window_get_visible_dialog(question_window));
  pump_until(jobs_shown, 3 * G_TIME_SPAN_SECOND);
  g_assert_cmpuint(g_list_model_get_n_items(files_jobs()), ==, 1);
  gtk_window_destroy(GTK_WINDOW(question_window));
  question_window = NULL;
  pump_until(done_called, 3 * G_TIME_SPAN_SECOND);
  g_assert_true(done.called);
  g_assert_false(done.ok);
  g_assert_cmpuint(g_list_model_get_n_items(files_jobs()), ==, 0);
  assert_target_unchanged(target);
  wait_done = NULL;
  remove_tree(dir);
}

/* Exercise the real button path: emitting "response" directly bypasses the
 * close that libadwaita sends before a button's response. */
static GtkButton *response_button(GtkWidget *w, const char *label)
{
  if (GTK_IS_BUTTON(w) && !g_strcmp0(gtk_button_get_label(GTK_BUTTON(w)), label))
    return GTK_BUTTON(w);
  for (GtkWidget *child = gtk_widget_get_first_child(w); child; child = gtk_widget_get_next_sibling(child)) {
    GtkButton *found = response_button(child, label);
    if (found)
      return found;
  }
  return NULL;
}

static void test_choice(const char *response, gboolean trouble)
{
  g_autofree char *source = NULL, *target = NULL;
  g_autofree char *dir = make_conflict("andesite-job-choice-XXXXXX", &source, &target);
  g_autofree char *from = g_path_get_dirname(source), *to = g_path_get_dirname(target);
  g_autofree char *missing = g_build_filename(from, "late.txt", NULL);
  g_autofree char *retried = g_build_filename(to, "late.txt", NULL);
  g_autofree char *copy = g_build_filename(to, "file (2).txt", NULL);
  const char *paths[] = { trouble ? missing : source, NULL };
  Done done = { 0 };
  wait_done = &done;
  question_window = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
  gtk_window_present(GTK_WINDOW(question_window));
  files_job_start(GTK_WIDGET(question_window), file_op_new(OP_COPY, paths, to), FALSE, job_done, &done);
  pump_until(question_dialog_visible, 3 * G_TIME_SPAN_SECOND);
  AdwAlertDialog *dialog = ADW_ALERT_DIALOG(adw_application_window_get_visible_dialog(question_window));
  g_assert_nonnull(dialog);
  gboolean progress_cancel = !strcmp(response, "progress");
  if (progress_cancel) {
    pump_until(jobs_shown, 3 * G_TIME_SPAN_SECOND);
    g_autoptr(FilesJob) job = g_list_model_get_item(files_jobs(), 0);
    g_assert_nonnull(job);
    files_job_cancel(job);
  } else {
    GtkButton *button = response_button(GTK_WIDGET(dialog), adw_alert_dialog_get_response_label(dialog, response));
    g_assert_nonnull(button);
    if (!strcmp(response, "retry"))
      g_assert_true(g_file_set_contents(missing, "arrived", -1, NULL));
    g_signal_emit_by_name(button, "clicked");
  }
  pump_until(done_called, 3 * G_TIME_SPAN_SECOND);
  g_assert_true(done.called);
  g_assert_cmpint(done.ok, ==, !progress_cancel && strcmp(response, "cancel") != 0);
  g_assert_cmpuint(g_list_model_get_n_items(files_jobs()), ==, 0);
  pump_until(no_question_dialog, 2 * G_TIME_SPAN_SECOND);
  g_assert_null(adw_application_window_get_visible_dialog(question_window));
  g_autofree char *text = NULL, *second = NULL;
  g_assert_true(g_file_get_contents(target, &text, NULL, NULL));
  g_assert_cmpstr(text, ==, !strcmp(response, "replace") ? "new" : "old");
  if (!strcmp(response, "both")) {
    g_assert_true(g_file_get_contents(copy, &second, NULL, NULL));
    g_assert_cmpstr(second, ==, "new");
  } else
    g_assert_false(g_file_test(copy, G_FILE_TEST_EXISTS));
  if (!strcmp(response, "retry")) {
    g_assert_true(g_file_get_contents(retried, &second, NULL, NULL));
    g_assert_cmpstr(second, ==, "arrived");
  } else
    g_assert_false(g_file_test(retried, G_FILE_TEST_EXISTS));
  gtk_window_destroy(GTK_WINDOW(question_window));
  question_window = NULL;
  wait_done = NULL;
  remove_tree(dir);
}

static void test_retained_parent(gboolean before_pose, gboolean trouble)
{
  g_autofree char *source = NULL, *target = NULL;
  g_autofree char *dir = make_conflict("andesite-job-retained-XXXXXX", &source, &target);
  g_autofree char *from = g_path_get_dirname(source), *to = g_path_get_dirname(target);
  g_autofree char *missing = g_build_filename(from, "missing.txt", NULL);
  const char *paths[] = { trouble ? missing : source, NULL };
  Done done = { 0 };
  wait_done = &done;
  question_window = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
  /* Active file views and other async callbacks may outlive their window. */
  g_autoptr(AdwApplicationWindow) held = g_object_ref(question_window);
  GtkWidget *child = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  adw_application_window_set_content(question_window, child);
  gtk_window_present(GTK_WINDOW(question_window));
  files_job_start(child, file_op_new(OP_COPY, paths, to), FALSE, job_done, &done);
  if (!before_pose) {
    pump_until(question_dialog_visible, 3 * G_TIME_SPAN_SECOND);
    g_assert_nonnull(adw_application_window_get_visible_dialog(question_window));
  }
  gtk_window_destroy(GTK_WINDOW(held));
  pump_until(done_called, 3 * G_TIME_SPAN_SECOND);
  g_assert_true(done.called);
  g_assert_false(done.ok);
  g_assert_cmpuint(g_list_model_get_n_items(files_jobs()), ==, 0);
  g_assert_null(adw_application_window_get_visible_dialog(held));
  g_assert_null(adw_application_window_get_visible_dialog(window)); /* unrelated live window */
  assert_target_unchanged(target);
  question_window = NULL;
  wait_done = NULL;
  remove_tree(dir);
}

static void activate(AdwApplication *application, gpointer data)
{
  window = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(application)));
  gtk_window_set_default_size(GTK_WINDOW(window), 400, 300);
  gtk_window_present(GTK_WINDOW(window));
  while (g_main_context_iteration(NULL, FALSE))
    ;

  /* The direct list is what the old synchronous button did. */
  gint64 sync_start = g_get_monotonic_time();
  g_autoptr(GPtrArray) items = trash_list();
  gint64 sync_us = g_get_monotonic_time() - sync_start;
  g_assert_cmpuint(items->len, >=, TRASH_ITEMS);

  gint64 start = g_get_monotonic_time();
  files_jobs_empty_trash(GTK_WIDGET(window));
  gint64 call_us = g_get_monotonic_time() - start;
  g_assert_cmpint(call_us, <, 100000); /* no listing on the main loop */
  g_assert_cmpint(call_us * 4, <, sync_us); /* the old path blocked for the list */
  g_assert_null(adw_application_window_get_visible_dialog(window));

  pump_until(dialog_visible, 10 * G_TIME_SPAN_SECOND);
  AdwDialog *dialog = adw_application_window_get_visible_dialog(window);
  g_assert_nonnull(dialog);
  g_assert_true(ADW_IS_ALERT_DIALOG(dialog));
  const char *heading = adw_alert_dialog_get_heading(ADW_ALERT_DIALOG(dialog));
  guint count = 0;
  g_assert_true(heading && sscanf(heading, "Delete %u items for good?", &count) == 1);
  g_assert_cmpuint(count, >=, TRASH_ITEMS);
  adw_dialog_force_close(dialog);
  while (g_main_context_iteration(NULL, FALSE))
    ;

  /* Cancelling a job or closing its window must also answer a pending question. */
  test_cancel_conflict();
  test_close_parent_conflict();
  test_choice("replace", FALSE);
  test_choice("both", FALSE);
  test_choice("skip", FALSE);
  test_choice("retry", TRUE);
  test_choice("skip", TRUE);
  test_choice("cancel", TRUE);
  test_choice("progress", TRUE);
  test_retained_parent(TRUE, FALSE);
  test_retained_parent(FALSE, FALSE);
  test_retained_parent(TRUE, TRUE);
  test_retained_parent(FALSE, TRUE);

  /* Closing the window while the list is being read must not present anything
   * on the destroyed parent. */
  files_jobs_empty_trash(GTK_WIDGET(window));
  gtk_window_destroy(GTK_WINDOW(window));
  gint64 wait = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
  while (g_get_monotonic_time() < wait) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(1000);
  }
  window = NULL;

  g_print("ok\n");
  finished = TRUE;
  g_timeout_add(20, finish, NULL);
}

int main(void)
{
  g_autofree char *xdg = g_dir_make_tmp("andesite-jobs-XXXXXX", NULL);
  g_assert_nonnull(xdg);
  g_setenv("XDG_DATA_HOME", xdg, TRUE);
  data_dir = xdg;

  adw_init();
  make_trash();

  app = adw_application_new("org.andesite.TestFilesJobs", G_APPLICATION_NON_UNIQUE);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  g_application_run(G_APPLICATION(app), 0, NULL);
  g_object_unref(app);
  g_assert_true(finished);

  remove_trash();
  return 0;
}
