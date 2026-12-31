/* A folder count that has finished may not touch the Properties row after the
 * dialog is closed.  Keep the GTask callback in a private main context while
 * the dialog and its row are destroyed, then deliver the result. */
#include "properties.h"
#include <adwaita.h>
#include <glib/gstdio.h>

static char *dir;
static gboolean finish(gpointer app) { g_application_quit(G_APPLICATION(app)); return G_SOURCE_REMOVE; }

static void activate(AdwApplication *app, gpointer data)
{
  AdwApplicationWindow *win = ADW_APPLICATION_WINDOW(adw_application_window_new(GTK_APPLICATION(app)));
  gtk_window_set_default_size(GTK_WINDOW(win), 400, 300);
  gtk_window_present(GTK_WINDOW(win));
  while (g_main_context_iteration(NULL, FALSE))
    ;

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
  g_print("ok\n");
  g_timeout_add(20, finish, app);
}

int main(void)
{
  adw_init();
  dir = g_dir_make_tmp("andesite-properties-XXXXXX", NULL);
  g_assert_nonnull(dir);
  AdwApplication *app = adw_application_new("org.andesite.TestFilesProperties", G_APPLICATION_NON_UNIQUE);
  g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
  g_application_run(G_APPLICATION(app), 0, NULL);
  g_object_unref(app);
  g_rmdir(dir);
  g_free(dir);
  return 0;
}
