/* A folder count that has finished may not touch the Properties row after the
 * dialog is closed.  Keep the GTask callback in a private main context while
 * the dialog and its row are destroyed, then deliver the result.
 *
 * The Open With dialog must appear before its application list is loaded, and
 * a large applications directory must not block the main loop while the rows
 * are prepared and added. */
#include "properties.h"
#include <adwaita.h>
#include <errno.h>
#include <glib/gstdio.h>
#include <string.h>
#include <unistd.h>

#define OPEN_WITH_APPS 1200
#define OPEN_WITH_ROW_MAX_MS 250.0

static char *dir, *fixture, *app_home, *note;
static gboolean finish(gpointer app) { g_application_quit(G_APPLICATION(app)); return G_SOURCE_REMOVE; }

static void drain(void)
{
  while (g_main_context_iteration(NULL, FALSE))
    ;
}

static void make_apps(const char *data)
{
  g_autofree char *dir = g_build_filename(data, "applications", NULL);
  g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
  for (guint i = 0; i < OPEN_WITH_APPS; i++) {
    g_autofree char *name = g_strdup_printf("other-%04u.desktop", i);
    g_autofree char *path = g_build_filename(dir, name, NULL);
    g_autofree char *text = g_strdup_printf(
      "[Desktop Entry]\nType=Application\nName=Other Program %04u\nExec=/bin/true %%f\nIcon=application-x-executable\n", i);
    g_assert_true(g_file_set_contents(path, text, -1, NULL));
  }
}

static void make_filtered_data(const char *root)
{
  /* Keep the host's schemas, icons and fonts, but none of its applications.
   * Do not call g_get_system_data_dirs(): it caches XDG_DATA_DIRS before our
   * replacement is installed. */
  const char *env = g_getenv("XDG_DATA_DIRS");
  g_auto(GStrv) system_dirs = g_strsplit(env && *env ? env : "/usr/local/share:/usr/share", ":", -1);
  for (int i = 0; system_dirs[i]; i++) {
    if (!*system_dirs[i])
      continue;
    GDir *d = g_dir_open(system_dirs[i], 0, NULL);
    for (const char *name; d && (name = g_dir_read_name(d));) {
      if (g_str_equal(name, "applications"))
        continue;
      g_autofree char *source = g_build_filename(system_dirs[i], name, NULL);
      g_autofree char *dest = g_build_filename(root, name, NULL);
      if (symlink(source, dest) != 0)
        g_assert_cmpint(errno, ==, EEXIST);
    }
    if (d)
      g_dir_close(d);
  }
  make_apps(root);
}

static void remove_tree(const char *path)
{
  GDir *d = g_dir_open(path, 0, NULL);
  if (d) {
    for (const char *name; (name = g_dir_read_name(d));) {
      g_autofree char *child = g_build_filename(path, name, NULL);
      if (g_file_test(child, G_FILE_TEST_IS_SYMLINK))
        g_unlink(child);
      else if (g_file_test(child, G_FILE_TEST_IS_DIR))
        remove_tree(child);
      else
        g_unlink(child);
    }
    g_dir_close(d);
  }
  g_rmdir(path);
}

static GtkWidget *find_group(GtkWidget *widget, const char *title)
{
  if (ADW_IS_PREFERENCES_GROUP(widget) &&
      g_strcmp0(adw_preferences_group_get_title(ADW_PREFERENCES_GROUP(widget)), title) == 0)
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
    GtkWidget *found = find_group(child, title);
    if (found)
      return found;
  }
  return NULL;
}

static guint count_action_rows(GtkWidget *widget)
{
  guint n = ADW_IS_ACTION_ROW(widget) ? 1 : 0;
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
    n += count_action_rows(child);
  return n;
}

static guint count_open_with_rows(AdwDialog *dialog)
{
  GtkWidget *good = find_group(GTK_WIDGET(dialog), "Suggested");
  GtkWidget *other = find_group(GTK_WIDGET(dialog), "Other Programs");
  return (good ? count_action_rows(good) : 0) + (other ? count_action_rows(other) : 0);
}

static AdwApplicationWindow *new_window(AdwApplication *app)
{
  AdwApplicationWindow *win = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
  gtk_window_set_default_size(GTK_WINDOW(win), 400, 300);
  gtk_window_present(GTK_WINDOW(win));
  drain();
  return win;
}

static void test_open_with_large_directory(AdwApplication *app)
{
  AdwApplicationWindow *win = new_window(app);
  gint64 start = g_get_monotonic_time();
  files_open_with(GTK_WIDGET(win), note);
  gint64 call_us = g_get_monotonic_time() - start;
  double call_ms = call_us / 1000.0;

  AdwDialog *dialog = adw_application_window_get_visible_dialog(win);
  g_assert_nonnull(dialog);
  guint immediate_rows = count_open_with_rows(dialog);
  g_print("open-with: returned in %.1f ms with %u/%u rows already present\n",
          call_ms, immediate_rows, OPEN_WITH_APPS);
  g_assert_cmpfloat(call_ms, <, OPEN_WITH_ROW_MAX_MS);
  /* The old synchronous path built every row before returning and showing the dialog. */
  g_assert_cmpuint(immediate_rows, <, OPEN_WITH_APPS);

  guint rows = immediate_rows, last = immediate_rows, batches = 0;
  double slowest_ms = 0;
  gint64 fill_start = g_get_monotonic_time();
  gint64 deadline = fill_start + 15 * G_TIME_SPAN_SECOND;
  while (rows < OPEN_WITH_APPS && g_get_monotonic_time() < deadline) {
    gint64 a = g_get_monotonic_time();
    gboolean ran = g_main_context_iteration(NULL, FALSE);
    double elapsed_ms = (g_get_monotonic_time() - a) / 1000.0;
    if (ran) {
      slowest_ms = MAX(slowest_ms, elapsed_ms);
      rows = count_open_with_rows(dialog);
      if (rows > last) {
        batches++;
        last = rows;
      }
    } else {
      g_usleep(1000);
    }
  }
  double fill_ms = (g_get_monotonic_time() - fill_start) / 1000.0;
  g_print("open-with: %u rows filled in %.1f ms in %u batches, slowest main-loop turn %.1f ms\n",
          rows, fill_ms, batches, slowest_ms);
  g_assert_cmpuint(rows, ==, OPEN_WITH_APPS);
  g_assert_cmpuint(batches, >, 1);
  g_assert_cmpfloat(slowest_ms, <, OPEN_WITH_ROW_MAX_MS);

  adw_dialog_force_close(dialog);
  gtk_window_destroy(GTK_WINDOW(win));
  drain();
}

static void test_open_with_close_while_loading(AdwApplication *app)
{
  AdwApplicationWindow *win = new_window(app);
  files_open_with(GTK_WIDGET(win), note);
  AdwDialog *dialog = adw_application_window_get_visible_dialog(win);
  g_assert_nonnull(dialog);
  adw_dialog_force_close(dialog);
  gtk_window_destroy(GTK_WINDOW(win));

  /* Deliver a queued worker result after the dialog and its groups are gone. */
  gint64 end = g_get_monotonic_time() + 500 * G_TIME_SPAN_MILLISECOND;
  while (g_get_monotonic_time() < end) {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(1000);
  }
}

static void activate(AdwApplication *app, gpointer data)
{
  AdwApplicationWindow *win = new_window(app);

  GMainContext *ctx = g_main_context_new();
  g_main_context_push_thread_default(ctx);
  const char *paths[] = { dir, NULL };
  files_properties(GTK_WIDGET(win), paths);
  g_main_context_pop_thread_default(ctx);

  gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
  while (!g_main_context_pending(ctx) && g_get_monotonic_time() < end)
    g_usleep(1000);
  g_assert_true(g_main_context_pending(ctx));

  AdwDialog *dialog = adw_application_window_get_visible_dialog(win);
  if (dialog)
    adw_dialog_force_close(dialog);
  gtk_window_destroy(GTK_WINDOW(win));
  while (g_main_context_iteration(NULL, FALSE))
    ;

  /* The queued result must see that its row is gone, not write into it. */
  while (g_main_context_iteration(ctx, FALSE))
    ;
  g_main_context_unref(ctx);

  test_open_with_large_directory(app);
  test_open_with_close_while_loading(app);

  g_print("ok\n");
  g_timeout_add(20, finish, app);
}

int main(void)
{
  dir = g_dir_make_tmp("andesite-properties-XXXXXX", NULL);
  fixture = g_dir_make_tmp("andesite-properties-data-XXXXXX", NULL);
  app_home = g_dir_make_tmp("andesite-properties-home-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_assert_nonnull(fixture);
  g_assert_nonnull(app_home);
  make_filtered_data(fixture);
  note = g_build_filename(fixture, "note.txt", NULL);
  g_assert_true(g_file_set_contents(note, "a note\n", -1, NULL));
  g_setenv("XDG_DATA_DIRS", fixture, TRUE);
  g_setenv("XDG_DATA_HOME", app_home, TRUE);

  adw_init();
  AdwApplication *app = adw_application_new("org.andesite.TestFilesProperties", G_APPLICATION_NON_UNIQUE);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  g_application_run(G_APPLICATION(app), 0, NULL);
  g_object_unref(app);
  remove_tree(fixture);
  g_rmdir(app_home);
  g_rmdir(dir);
  g_free(note);
  g_free(fixture);
  g_free(app_home);
  g_free(dir);
  return 0;
}
