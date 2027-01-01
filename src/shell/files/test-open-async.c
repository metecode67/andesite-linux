/* Opening a file must not block the main loop while its type is looked up. */
#include "view.c"
#include <adwaita.h>
#include <glib/gstdio.h>

static char *slow_path;
static gint slow_done, responsive;

GFileInfo *__real_g_file_query_info(GFile *file, const char *attrs, GFileQueryInfoFlags flags,
                                    GCancellable *cancellable, GError **error);
GAppInfo *__real_g_app_info_get_default_for_type(const char *content_type, gboolean must_support_uris);

GFileInfo *__wrap_g_file_query_info(GFile *file, const char *attrs, GFileQueryInfoFlags flags,
                                    GCancellable *cancellable, GError **error)
{
  g_autofree char *path = g_file_get_path(file);
  if (slow_path && path && g_str_equal(path, slow_path)) {
    g_usleep(200 * 1000);
    g_atomic_int_set(&slow_done, 1);
  }
  return __real_g_file_query_info(file, attrs, flags, cancellable, error);
}

GAppInfo *__wrap_g_app_info_get_default_for_type(const char *content_type, gboolean must_support_uris)
{
  (void)content_type;
  (void)must_support_uris;
  return g_app_info_create_from_commandline("/bin/true", "Test opener", G_APP_INFO_CREATE_SUPPORTS_URIS, NULL);
}

static gboolean note_responsive(gpointer data)
{
  (void)data;
  g_atomic_int_set(&responsive, 1);
  return G_SOURCE_REMOVE;
}

static gboolean finish(gpointer app)
{
  g_application_quit(G_APPLICATION(app));
  return G_SOURCE_REMOVE;
}

static void activate(AdwApplication *app, gpointer data)
{
  const char *dir = data;
  GtkWidget *win = adw_application_window_new(GTK_APPLICATION(app));
  FilesView *v = files_view_new(dir);
  GtkWidget *toasts = adw_toast_overlay_new();
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(toasts), GTK_WIDGET(v));
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(win), toasts);
  gtk_window_present(GTK_WINDOW(win));
  while (g_main_context_iteration(NULL, FALSE))
    ;

  g_autoptr(GFile) file = g_file_new_for_path(slow_path);
  g_autoptr(GFileInfo) info = g_file_info_new();
  g_file_info_set_attribute_object(info, "standard::file", G_OBJECT(file));

  g_atomic_int_set(&slow_done, 0);
  g_atomic_int_set(&responsive, 0);
  gint64 started = g_get_monotonic_time();
  open_info(v, info);
  gint64 elapsed = g_get_monotonic_time() - started;
  g_assert_cmpint(elapsed, <, 100 * G_TIME_SPAN_MILLISECOND);

  g_timeout_add(20, note_responsive, NULL);
  gint64 deadline = g_get_monotonic_time() + 150 * G_TIME_SPAN_MILLISECOND;
  while (!g_atomic_int_get(&responsive) && g_get_monotonic_time() < deadline) {
    while (g_main_context_iteration(NULL, FALSE))
      ;
    g_usleep(1000);
  }
  g_assert_true(g_atomic_int_get(&responsive));
  g_assert_cmpint(g_atomic_int_get(&slow_done), ==, 0);

  deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
  while (!g_atomic_int_get(&slow_done) && g_get_monotonic_time() < deadline) {
    while (g_main_context_iteration(NULL, FALSE))
      ;
    g_usleep(1000);
  }
  g_assert_cmpint(g_atomic_int_get(&slow_done), ==, 1);
  deadline = g_get_monotonic_time() + 500 * G_TIME_SPAN_MILLISECOND;
  while (g_get_monotonic_time() < deadline && g_main_context_pending(NULL))
    g_main_context_iteration(NULL, FALSE);

  gtk_window_destroy(GTK_WINDOW(win));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_timeout_add(20, finish, app);
}

int main(void)
{
  adw_init();
  char *dir = g_dir_make_tmp("andesite-files-open-XXXXXX", NULL);
  g_assert_nonnull(dir);
  slow_path = g_build_filename(dir, "slow.txt", NULL);
  g_assert_true(g_file_set_contents(slow_path, "test\n", -1, NULL));

  AdwApplication *app = adw_application_new("org.andesite.TestFilesOpenAsync", G_APPLICATION_NON_UNIQUE);
  g_signal_connect(app, "activate", G_CALLBACK(activate), dir);
  int status = g_application_run(G_APPLICATION(app), 0, NULL);
  g_object_unref(app);

  g_unlink(slow_path);
  g_rmdir(dir);
  g_free(slow_path);
  g_free(dir);
  return status;
}
