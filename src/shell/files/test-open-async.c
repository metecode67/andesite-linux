/* Exercise the actual row activation and Open action in an isolated Files view.
 * A small logger stands in for the user's default application. */
#include "view.c"
#include <adwaita.h>
#include <glib/gstdio.h>

static char *dir, *plain, *linkdir, *hold, *logger, *log_path;
static gint delay_kind; /* 1: plain file, 2: symlink to folder */
static GThread *ui;
static AdwApplication *app;
static gint main_probes, main_queries, query_started, query_done, lookups;
static gint hold_listing, held, release_hold, hold_done;
static guint launched, tabs;
static gint64 prev_tick, max_gap;
static guint beats, beats_during_query;

gboolean __real_g_file_test(const char *, GFileTest);
GFileInfo *__real_g_file_query_info(GFile *, const char *, GFileQueryInfoFlags, GCancellable *, GError **);
void __real_g_app_info_launch_uris_async(GAppInfo *, GList *, GAppLaunchContext *, GCancellable *, GAsyncReadyCallback, gpointer);

static gboolean delayed(const char *path)
{
  int kind = g_atomic_int_get(&delay_kind);
  return kind && g_strcmp0(path, kind == 1 ? plain : linkdir) == 0;
}

gboolean __wrap_g_file_test(const char *path, GFileTest flags)
{
  if (delayed(path) && (flags & G_FILE_TEST_IS_DIR) && g_thread_self() == ui) {
    g_atomic_int_inc(&main_probes);
    g_usleep(160000); /* Controlled delay on the preliminary directory stat. */
  }
  return __real_g_file_test(path, flags);
}

GFileInfo *__wrap_g_file_query_info(GFile *file, const char *attrs, GFileQueryInfoFlags flags,
                                    GCancellable *c, GError **error)
{
  g_autofree char *path = g_file_get_path(file);
  if (g_atomic_int_get(&hold_listing) && g_strcmp0(path, hold) == 0 && !strcmp(attrs, ATTRS)) {
    g_atomic_int_set(&held, 1);
    while (!g_atomic_int_get(&release_hold))
      g_usleep(1000);
    g_atomic_int_set(&hold_done, 1);
  }
  if (delayed(path) && strstr(attrs, "standard::content-type")) {
    if (g_thread_self() == ui)
      g_atomic_int_inc(&main_queries);
    g_atomic_int_set(&query_started, 1);
    g_usleep(200000); /* Slow target lookup regardless of calling thread. */
    g_atomic_int_set(&query_done, 1);
  }
  return __real_g_file_query_info(file, attrs, flags, c, error);
}

GAppInfo *__wrap_g_app_info_get_default_for_type(const char *type, gboolean supports_uris)
{
  g_atomic_int_inc(&lookups);
  g_autofree char *quoted = g_shell_quote(logger);
  return g_app_info_create_from_commandline(quoted, "Test opener", G_APP_INFO_CREATE_SUPPORTS_URIS, NULL);
}

void __wrap_g_app_info_launch_uris_async(GAppInfo *a, GList *uris, GAppLaunchContext *ctx,
                                        GCancellable *c, GAsyncReadyCallback cb, gpointer data)
{
  launched++;
  __real_g_app_info_launch_uris_async(a, uris, ctx, c, cb, data);
}

static void spin(void)
{
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_usleep(1000);
}

#define WAIT(cond) do { gint64 until_ = g_get_monotonic_time() + 4 * G_TIME_SPAN_SECOND; \
  while (!(cond) && g_get_monotonic_time() < until_) { spin(); } g_assert_true(cond); } while (0)

static gboolean tick(gpointer unused)
{
  gint64 now = g_get_monotonic_time();
  max_gap = MAX(max_gap, now - prev_tick);
  prev_tick = now;
  beats++;
  if (g_atomic_int_get(&query_started) && !g_atomic_int_get(&query_done))
    beats_during_query++;
  return G_SOURCE_CONTINUE;
}

static gboolean log_contains(const char *path)
{
  g_autofree char *line = NULL;
  if (!g_file_get_contents(log_path, &line, NULL, NULL))
    return FALSE;
  g_strchomp(line);
  g_autoptr(GFile) expected = g_file_new_for_path(path);
  g_autoptr(GFile) got = g_file_new_for_commandline_arg(line);
  return g_file_equal(expected, got);
}

static void tab_opened(FilesView *view, const char *path, gpointer data)
{
  g_assert_cmpstr(path, ==, linkdir);
  tabs++;
}

static guint position(FilesView *v, const char *path)
{
  GListModel *m = G_LIST_MODEL(v->selection);
  for (guint i = 0; i < g_list_model_get_n_items(m); i++) {
    g_autoptr(GFileInfo) info = g_list_model_get_item(m, i);
    g_autofree char *p = info_path(info);
    if (!g_strcmp0(p, path))
      return i;
  }
  g_assert_not_reached();
}

static GtkWindow *window(FilesView **v)
{
  GtkWidget *w = adw_application_window_new(GTK_APPLICATION(app));
  GtkWidget *toasts = adw_toast_overlay_new();
  *v = files_view_new(dir);
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), GTK_WIDGET(*v));
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(w), toasts);
  gtk_window_set_default_size(GTK_WINDOW(w), 640, 400);
  WAIT(!(*v)->searching);
  gtk_window_present(GTK_WINDOW(w));
  spin();
  return GTK_WINDOW(w);
}

static void activate_row(FilesView *v, const char *path)
{
  g_signal_emit_by_name(v->grid, "activate", position(v, path));
}

static void test_open(gconstpointer data)
{
  gboolean multi = GPOINTER_TO_INT(data);
  FilesView *v;
  GtkWindow *w = window(&v);
  g_unlink(log_path);
  g_atomic_int_set(&delay_kind, 1);
  tabs = launched = beats = beats_during_query = 0;
  main_probes = main_queries = query_started = query_done = lookups = 0;
  if (multi) {
    gtk_selection_model_select_item(GTK_SELECTION_MODEL(v->selection), position(v, plain), TRUE);
    gtk_selection_model_select_item(GTK_SELECTION_MODEL(v->selection), position(v, linkdir), FALSE);
    spin(); /* refresh the Open action */
    g_signal_connect(v, "open-tab", G_CALLBACK(tab_opened), NULL);
  }
  max_gap = 0;
  gint64 start = prev_tick = g_get_monotonic_time();
  guint heartbeat = g_timeout_add(10, tick, NULL);
  if (multi)
    g_assert_true(gtk_widget_activate_action(GTK_WIDGET(v), "view.open", NULL));
  else
    activate_row(v, plain);
  gint64 elapsed = g_get_monotonic_time() - start;
  WAIT(log_contains(plain));
  if (multi) {
    WAIT(tabs == 1);
    g_assert_cmpstr(files_view_get_location(v), ==, dir);
  }
  g_source_remove(heartbeat);
  g_test_message("activation=%.2fms max 10ms timer gap=%.2fms ticks=%u UI directory probes=%d UI type queries=%d launches=%u",
                 elapsed / 1000., max_gap / 1000., beats, main_probes, main_queries, launched);
  g_assert_cmpuint(launched, ==, 1);
  g_assert_cmpint(lookups, ==, 1);
  g_assert_cmpint(main_probes, ==, 0);
  g_assert_cmpint(main_queries, ==, 0);
  g_assert_cmpuint(beats_during_query, >, 0);
  g_atomic_int_set(&delay_kind, 0);
  gtk_window_destroy(w);
  spin();
}

static void test_close(void)
{
  FilesView *v;
  GtkWindow *w = window(&v);
  g_atomic_int_set(&delay_kind, 1);
  g_unlink(log_path);
  main_probes = main_queries = query_started = query_done = lookups = 0;
  launched = 0;
  /* A real directory refresh holds a strong view reference across tab closure. */
  g_atomic_int_set(&hold_listing, 1);
  g_hash_table_add(v->dirty, g_strdup("hold.txt"));
  apply_changes(v);
  WAIT(g_atomic_int_get(&held));
  activate_row(v, plain);
  WAIT(g_atomic_int_get(&query_started));
  gtk_window_destroy(w);
  g_assert_null(gtk_widget_get_root(GTK_WIDGET(v))); /* held by the refresh, but closed */
  WAIT(g_atomic_int_get(&query_done));
  gint64 until = g_get_monotonic_time() + 200000;
  while (g_get_monotonic_time() < until) spin();
  g_test_message("after close: lookups=%d launches=%u actual file opened=%d", lookups, launched, log_contains(plain));
  g_atomic_int_set(&release_hold, 1);
  WAIT(g_atomic_int_get(&hold_done));
  g_atomic_int_set(&hold_listing, 0);
  g_assert_cmpuint(launched, ==, 0);
  g_assert_cmpint(lookups, ==, 0);
  g_assert_false(log_contains(plain));
  g_atomic_int_set(&delay_kind, 0);
  spin();
}

static void test_folder(void)
{
  FilesView *v;
  GtkWindow *w = window(&v);
  g_atomic_int_set(&delay_kind, 0);
  launched = 0;
  activate_row(v, linkdir);
  WAIT(!g_strcmp0(files_view_get_location(v), linkdir));
  WAIT(!v->searching);
  g_assert_cmpuint(launched, ==, 0);
  gtk_window_destroy(w);
  spin();
}

static void test_superseded_folder(void)
{
  FilesView *v;
  GtkWindow *w = window(&v);
  g_autofree char *other = g_build_filename(dir, "folder", NULL);
  g_atomic_int_set(&delay_kind, 2);
  query_started = query_done = 0;
  activate_row(v, linkdir);
  WAIT(g_atomic_int_get(&query_started));
  files_view_go(v, other);
  WAIT(g_atomic_int_get(&query_done));
  gint64 end = g_get_monotonic_time() + 200000;
  while (g_get_monotonic_time() < end) spin();
  g_assert_cmpstr(files_view_get_location(v), ==, other);
  g_atomic_int_set(&delay_kind, 0);
  gtk_window_destroy(w);
  spin();
}

static gboolean both_opened(void)
{
  g_autofree char *lines = NULL;
  if (!g_file_get_contents(log_path, &lines, NULL, NULL))
    return FALSE;
  g_auto(GStrv) records = g_strsplit(lines, "\n", -1);
  gboolean first = FALSE, second = FALSE;
  for (guint i = 0; records[i] && records[i][0]; i++) {
    g_autoptr(GFile) f = g_file_new_for_commandline_arg(records[i]);
    g_autofree char *p = g_file_get_path(f);
    first |= !g_strcmp0(p, plain);
    second |= !g_strcmp0(p, hold);
  }
  return first && second;
}

static void test_two_opens(void)
{
  FilesView *v;
  GtkWindow *w = window(&v);
  g_atomic_int_set(&delay_kind, 1);
  g_unlink(log_path);
  launched = 0;
  activate_row(v, plain);
  activate_row(v, hold);
  WAIT(both_opened());
  g_assert_cmpuint(launched, ==, 2);
  g_atomic_int_set(&delay_kind, 0);
  gtk_window_destroy(w);
  spin();
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  adw_init();
  ui = g_thread_self();
  app = adw_application_new("org.andesite.TestFilesOpenAsync", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *tmp = g_dir_make_tmp("andesite-files-open-XXXXXX", NULL);
  g_assert_nonnull(tmp);
  dir = g_build_filename(tmp, "items", NULL);
  plain = g_build_filename(dir, "file with spaces.txt", NULL);
  linkdir = g_build_filename(dir, "folder-link", NULL);
  hold = g_build_filename(dir, "hold.txt", NULL);
  g_autofree char *target = g_build_filename(dir, "folder", NULL);
  logger = g_build_filename(tmp, "opener", NULL);
  log_path = g_build_filename(tmp, "opened", NULL);
  g_assert_cmpint(g_mkdir_with_parents(target, 0700), ==, 0);
  g_assert_true(g_file_set_contents(plain, "test\n", -1, NULL));
  g_assert_true(g_file_set_contents(hold, "hold\n", -1, NULL));
  g_assert_cmpint(symlink("folder", linkdir), ==, 0);
  g_autofree char *quoted_log = g_shell_quote(log_path);
  g_autofree char *script = g_strdup_printf("#!/bin/sh\nprintf '%%s\\n' \"$1\" >> %s\n", quoted_log);
  g_assert_true(g_file_set_contents(logger, script, -1, NULL));
  g_assert_cmpint(g_chmod(logger, 0700), ==, 0);
  g_test_add_data_func("/open/single", GINT_TO_POINTER(0), test_open);
  g_test_add_data_func("/open/multiple", GINT_TO_POINTER(1), test_open);
  g_test_add_func("/open/closed-while-listing", test_close);
  g_test_add_func("/open/directory-link", test_folder);
  g_test_add_func("/open/superseded-folder", test_superseded_folder);
  g_test_add_func("/open/two-independent-opens", test_two_opens);
  /* Match GApplication: keep GTK delivery on this thread even between spins. */
  GMainContext *context = g_main_context_default();
  g_assert_true(g_main_context_acquire(context));
  int status = g_test_run();
  g_main_context_release(context);
  g_object_unref(app);
  g_unlink(plain); g_unlink(hold); g_unlink(linkdir); g_rmdir(target); g_rmdir(dir);
  g_unlink(logger); g_unlink(log_path); g_rmdir(tmp);
  g_free(plain); g_free(hold); g_free(linkdir); g_free(dir); g_free(logger); g_free(log_path);
  return status;
}
