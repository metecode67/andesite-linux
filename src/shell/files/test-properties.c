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
/* Delay the target query and app enumeration independently. Neither should
 * delay opening the dialog or keep enumeration running after close. */
static GThread *ui_thread;
static gint delay_query, delay_apps, main_queries, query_started, query_returned;
static gint suggested_started, suggested_returned, all_started;
static gint release_query, release_apps;
static guint workers_submitted;
static char *missing;
static char *selected_type, *launched_path;

GFileInfo *__real_g_file_query_info(GFile *file, const char *attrs, GFileQueryInfoFlags flags,
                                    GCancellable *cancel, GError **error);
GList *__real_g_app_info_get_all_for_type(const char *type);
GList *__real_g_app_info_get_all(void);
gboolean __real_g_app_info_launch(GAppInfo *app, GList *files, GAppLaunchContext *ctx, GError **error);

void __real_g_task_run_in_thread(GTask *task, GTaskThreadFunc func);
void __wrap_g_task_run_in_thread(GTask *task, GTaskThreadFunc func)
{
  workers_submitted++;
  __real_g_task_run_in_thread(task, func);
}

/* Never write MIME defaults on the host, even when this binary is run directly. */
gboolean __wrap_g_app_info_set_as_default_for_type(GAppInfo *app, const char *type, GError **error)
{
  g_assert_true(g_str_has_prefix(g_app_info_get_id(app), "other-"));
  g_free(selected_type);
  selected_type = g_strdup(type);
  return TRUE;
}

gboolean __wrap_g_app_info_launch(GAppInfo *app, GList *files, GAppLaunchContext *ctx, GError **error)
{
  g_assert_true(g_str_has_prefix(g_app_info_get_id(app), "other-"));
  g_assert_cmpuint(g_list_length(files), ==, 1);
  g_free(launched_path);
  launched_path = g_file_get_path(files->data);
  /* The actual fixture desktop entries launch /bin/true with the selected file. */
  return __real_g_app_info_launch(app, files, ctx, error);
}

GFileInfo *__wrap_g_file_query_info(GFile *file, const char *attrs, GFileQueryInfoFlags flags,
                                    GCancellable *cancel, GError **error)
{
  g_autofree char *path = g_file_get_path(file);
  gboolean delayed = g_atomic_int_get(&delay_query) &&
    (!g_strcmp0(path, note) || !g_strcmp0(path, missing)) &&
    strstr(attrs, "standard::content-type");
  if (delayed) {
    if (g_thread_self() == ui_thread)
      g_atomic_int_inc(&main_queries);
    g_atomic_int_set(&query_started, 1);
    if (g_atomic_int_get(&delay_query) == 2 && g_thread_self() != ui_thread) {
      while (!g_atomic_int_get(&release_query))
        g_usleep(1000);
    } else {
      g_usleep(200000);
    }
  }
  GFileInfo *info = __real_g_file_query_info(file, attrs, flags, cancel, error);
  if (delayed)
    g_atomic_int_set(&query_returned, 1);
  return info;
}

GList *__wrap_g_app_info_get_all_for_type(const char *type)
{
  g_atomic_int_inc(&suggested_started);
  if (g_atomic_int_get(&delay_apps))
    while (!g_atomic_int_get(&release_apps))
      g_usleep(1000);
  GList *apps = __real_g_app_info_get_all_for_type(type);
  g_atomic_int_inc(&suggested_returned);
  return apps;
}

GList *__wrap_g_app_info_get_all(void)
{
  g_atomic_int_inc(&all_started);
  return __real_g_app_info_get_all();
}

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

static void pause_for(gint64 us)
{
  gint64 end = g_get_monotonic_time() + us;
  do {
    g_main_context_iteration(NULL, FALSE);
    g_usleep(1000);
  } while (g_get_monotonic_time() < end);
}

#define WAIT(cond) do { gint64 until_ = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND; \
  while (!(cond) && g_get_monotonic_time() < until_) { pause_for(1000); } g_assert_true(cond); } while (0)

static void reset_delays(void)
{
  g_atomic_int_set(&delay_query, 0);
  g_atomic_int_set(&delay_apps, 0);
  g_atomic_int_set(&main_queries, 0);
  g_atomic_int_set(&query_started, 0);
  g_atomic_int_set(&query_returned, 0);
  g_atomic_int_set(&suggested_started, 0);
  g_atomic_int_set(&suggested_returned, 0);
  g_atomic_int_set(&all_started, 0);
  g_atomic_int_set(&release_query, 0);
  g_atomic_int_set(&release_apps, 0);
}

static gboolean heartbeat(gpointer data)
{
  gboolean *responsive = data;
  if (g_atomic_int_get(&query_started) && !g_atomic_int_get(&query_returned))
    *responsive = TRUE;
  return G_SOURCE_CONTINUE;
}

static GtkWidget *find_widget_type(GtkWidget *widget, GType type)
{
  if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type))
    return widget;
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
    GtkWidget *found = find_widget_type(child, type);
    if (found)
      return found;
  }
  return NULL;
}

static void test_slow_target(AdwApplication *app)
{
  AdwApplicationWindow *win = new_window(app);
  reset_delays();
  g_atomic_int_set(&delay_query, 1);
  gboolean responsive = FALSE;
  guint timer = g_timeout_add(10, heartbeat, &responsive);
  gint64 start = g_get_monotonic_time();
  files_open_with(GTK_WIDGET(win), note);
  gint64 elapsed = g_get_monotonic_time() - start;
  AdwDialog *dialog = adw_application_window_get_visible_dialog(win);
  g_assert_nonnull(dialog);
  guint immediate_rows = count_open_with_rows(dialog);

  WAIT(g_atomic_int_get(&query_returned));
  WAIT(count_open_with_rows(dialog) > 0);
  g_source_remove(timer);
  g_print("open-with target: returned %.2f ms; immediate rows=%u; metadata on UI=%d; heartbeat during query=%d\n",
          elapsed / 1000., immediate_rows, main_queries, responsive);
  g_assert_cmpuint(immediate_rows, ==, 0);
  g_assert_cmpint(main_queries, ==, 0);
  g_assert_true(responsive);

  GtkWidget *remember = find_widget_type(GTK_WIDGET(dialog), ADW_TYPE_SWITCH_ROW);
  GtkWidget *other = find_group(GTK_WIDGET(dialog), "Other Programs");
  GtkWidget *suggested = find_group(GTK_WIDGET(dialog), "Suggested");
  GtkWidget *row = find_widget_type(suggested, ADW_TYPE_ACTION_ROW);
  if (!row)
    row = find_widget_type(other, ADW_TYPE_ACTION_ROW);
  g_assert_nonnull(remember);
  g_assert_true(gtk_widget_get_sensitive(remember));
  g_assert_true(*adw_action_row_get_subtitle(ADW_ACTION_ROW(remember)) != 0);
  g_assert_nonnull(row);
  adw_switch_row_set_active(ADW_SWITCH_ROW(remember), TRUE);
  g_signal_emit_by_name(row, "activated");
  g_assert_cmpstr(selected_type, ==, "text/plain");
  g_assert_cmpstr(launched_path, ==, note);
  WAIT(!adw_application_window_get_visible_dialog(win));
  gtk_window_destroy(GTK_WINDOW(win));
  pause_for(300000);
  g_atomic_int_set(&delay_query, 0);
}

static void test_close_during_target(AdwApplication *app)
{
  AdwApplicationWindow *win = new_window(app);
  reset_delays();
  g_atomic_int_set(&delay_query, 2);
  files_open_with(GTK_WIDGET(win), note);
  AdwDialog *dialog = adw_application_window_get_visible_dialog(win);
  g_assert_nonnull(dialog);
  WAIT(g_atomic_int_get(&query_started));
  adw_dialog_force_close(dialog);
  gtk_window_destroy(GTK_WINDOW(win));
  g_atomic_int_set(&release_query, 1);
  WAIT(g_atomic_int_get(&query_returned));
  pause_for(300000);
  g_print("closed while target loading: main queries=%d, suggested calls=%d, other calls=%d\n",
          main_queries, suggested_started, all_started);
  g_assert_cmpint(main_queries, ==, 0);
  g_assert_cmpint(suggested_started, ==, 0);
  g_assert_cmpint(all_started, ==, 0);
  g_atomic_int_set(&delay_query, 0);
}

static void test_close_during_list(AdwApplication *app, gboolean retain_window)
{
  AdwApplicationWindow *win = new_window(app);
  reset_delays();
  g_atomic_int_set(&delay_apps, 1);
  files_open_with(GTK_WIDGET(win), note);
  WAIT(g_atomic_int_get(&suggested_started));
  GtkWidget *window_ref = GTK_WIDGET(win);
  g_object_add_weak_pointer(G_OBJECT(win), (gpointer *)&window_ref);
  AdwDialog *dialog = adw_application_window_get_visible_dialog(win);
  g_assert_nonnull(dialog);
  /* A real close must stop enumeration even if another operation holds the window. */
  if (retain_window) g_object_ref(win);
  gtk_window_destroy(GTK_WINDOW(win));
  if (retain_window) g_assert_false(gtk_widget_get_realized(GTK_WIDGET(win)));
  g_atomic_int_set(&release_apps, 1);
  WAIT(g_atomic_int_get(&suggested_returned));
  pause_for(400000);
  if (retain_window) g_object_unref(win);
  g_print("destroyed window during list: suggested calls=%d other calls=%d window retained=%d\n",
          suggested_started, all_started, window_ref != NULL);
  if (window_ref)
    g_object_remove_weak_pointer(G_OBJECT(window_ref), (gpointer *)&window_ref);
  g_assert_cmpint(all_started, ==, 0);
  g_assert_null(window_ref);
  g_atomic_int_set(&delay_apps, 0);
}

static void test_parent_detached(AdwApplication *app)
{
  AdwApplicationWindow *win = new_window(app);
  reset_delays();
  GtkWidget *parent = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  adw_application_window_set_content(win, parent);
  g_object_ref(parent); /* A different operation can keep a detached tab alive. */
  g_atomic_int_set(&delay_apps, 1);
  files_open_with(parent, note);
  WAIT(g_atomic_int_get(&suggested_started));
  g_assert_nonnull(adw_application_window_get_visible_dialog(win));
  adw_application_window_set_content(win, gtk_label_new("Different tab"));
  g_assert_null(gtk_widget_get_root(parent));
  g_atomic_int_set(&release_apps, 1);
  WAIT(g_atomic_int_get(&suggested_returned));
  pause_for(300000);
  g_print("detached parent during list: other calls=%d dialog visible=%d\n",
          all_started, adw_application_window_get_visible_dialog(win) != NULL);
  g_assert_cmpint(all_started, ==, 0);
  g_assert_null(adw_application_window_get_visible_dialog(win));
  g_object_unref(parent);
  gtk_window_destroy(GTK_WINDOW(win));
  pause_for(100000);
  g_atomic_int_set(&delay_apps, 0);
}

static void check_inert_parent(GtkWidget *parent)
{
  GListModel *windows = gtk_window_get_toplevels();
  guint before = g_list_model_get_n_items(windows), requests = workers_submitted;
  files_open_with(parent, note);
  guint after = g_list_model_get_n_items(windows);
  g_print("inactive parent: windows %u -> %u, new workers %u\n",
          before, after, workers_submitted - requests);
  g_assert_cmpuint(after, ==, before);
  g_assert_cmpuint(workers_submitted, ==, requests);
}

static void test_inactive_parent(AdwApplication *app, gboolean closed_window)
{
  AdwApplicationWindow *win = new_window(app);
  if (closed_window) {
    g_object_ref(win);
    gtk_window_destroy(GTK_WINDOW(win));
    g_assert_false(gtk_widget_get_realized(GTK_WIDGET(win)));
    check_inert_parent(GTK_WIDGET(win));
    g_object_unref(win);
  } else {
    GtkWidget *parent = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    adw_application_window_set_content(win, parent);
    g_object_ref(parent);
    adw_application_window_set_content(win, gtk_label_new("Different tab"));
    g_assert_null(gtk_widget_get_root(parent));
    check_inert_parent(parent);
    g_object_unref(parent);
    gtk_window_destroy(GTK_WINDOW(win));
  }
}

static void test_missing_target(AdwApplication *app)
{
  AdwApplicationWindow *win = new_window(app);
  reset_delays();
  g_atomic_int_set(&delay_query, 1);
  files_open_with(GTK_WIDGET(win), missing);
  WAIT(g_atomic_int_get(&query_returned));
  WAIT(!adw_application_window_get_visible_dialog(win));
  g_assert_cmpint(main_queries, ==, 0);
  g_assert_cmpint(suggested_started, ==, 0);
  gtk_window_destroy(GTK_WINDOW(win));
  pause_for(300000);
  g_atomic_int_set(&delay_query, 0);
}

static void activate(AdwApplication *app, gpointer data)
{
  const char *selection = g_getenv("ANDESITE_OPEN_WITH_TEST");
  if (selection) {
    if (!strcmp(selection, "slow")) test_slow_target(app);
    if (!strcmp(selection, "target-close")) test_close_during_target(app);
    if (!strcmp(selection, "list-close")) test_close_during_list(app, FALSE);
    if (!strcmp(selection, "retained-close")) test_close_during_list(app, TRUE);
    if (!strcmp(selection, "initially-detached")) test_inactive_parent(app, FALSE);
    if (!strcmp(selection, "initially-closed")) test_inactive_parent(app, TRUE);
    if (!strcmp(selection, "missing")) test_missing_target(app);
    if (!strcmp(selection, "detached")) test_parent_detached(app);
    g_timeout_add(20, finish, app);
    return;
  }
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
  test_slow_target(app);
  test_close_during_target(app);
  test_close_during_list(app, FALSE);
  test_close_during_list(app, TRUE);
  test_inactive_parent(app, FALSE);
  test_inactive_parent(app, TRUE);
  test_parent_detached(app);
  test_missing_target(app);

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
  missing = g_build_filename(fixture, "absent.txt", NULL);
  ui_thread = g_thread_self();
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
  g_free(missing);
  g_free(selected_type);
  g_free(launched_path);
  g_free(fixture);
  g_free(app_home);
  g_free(dir);
  return 0;
}
