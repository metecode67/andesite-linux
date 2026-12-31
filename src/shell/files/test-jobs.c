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
