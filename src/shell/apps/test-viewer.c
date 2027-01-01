/* Exercise the real Image Viewer loading, folder navigation and canvas state
 * under the private display used by the desktop tests. */
#define main viewer_main
#include "viewer.c"
#undef main
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib/gstdio.h>

static void wait_load(Viewer *v)
{
  gint64 deadline = g_get_monotonic_time() + 10 * G_USEC_PER_SEC;
  while (v->loading || v->listing) {
    if (!g_main_context_iteration(NULL, FALSE)) {
      g_assert_cmpint(g_get_monotonic_time(), <, deadline);
      g_usleep(1000);
    }
  }
  while (g_main_context_iteration(NULL, FALSE))
    ;
}

static gboolean make_png(const char *path, int width, int height)
{
  GdkPixbuf *pix = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, width, height);
  if (!pix)
    return FALSE;
  gdk_pixbuf_fill(pix, 0x336699ff);
  GError *error = NULL;
  gboolean ok = gdk_pixbuf_save(pix, path, "png", &error, NULL);
  if (!ok)
    g_warning("%s: %s", path, error->message);
  g_clear_error(&error);
  g_object_unref(pix);
  return ok;
}

static void test_navigation(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewer", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *a = g_build_filename(dir, "a.png", NULL);
  g_autofree char *b = g_build_filename(dir, "b.png", NULL);
  g_autofree char *c = g_build_filename(dir, "c.png", NULL);
  g_assert_true(make_png(a, 2, 3));
  g_assert_true(make_png(b, 4, 5));
  g_assert_true(make_png(c, 6, 7));

  Viewer *v = viewer_new(GTK_APPLICATION(app));
  gtk_window_present(GTK_WINDOW(v->window));
  g_autoptr(GFile) fb = g_file_new_for_path(b);
  GActionGroup *actions = G_ACTION_GROUP(v->window);
  open_file(v, fb);
  wait_load(v);
  g_assert_true(g_action_group_get_action_enabled(actions, "trash"));
  g_assert_cmpuint(v->files->len, ==, 3);
  g_assert_cmpint(v->index, ==, 1);
  g_assert_nonnull(v->canvas->texture);
  g_assert_cmpint(gdk_texture_get_width(v->canvas->texture), ==, 4);
  g_assert_cmpint(gdk_texture_get_height(v->canvas->texture), ==, 5);
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "b.png");

  go(v, 1);
  /* The worker cannot present c.png until this main-loop turn ends. A redraw
   * or Delete in this interval must not label or trash the unseen file. */
  g_assert_nonnull(v->loading);
  g_action_group_activate_action(actions, "trash", NULL);
  g_assert_true(g_file_test(c, G_FILE_TEST_EXISTS));
  g_assert_true(g_file_test(b, G_FILE_TEST_EXISTS));
  g_assert_false(g_action_group_get_action_enabled(actions, "trash"));
  update(v);
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "b.png");
  g_assert_cmpstr(gtk_window_get_title(GTK_WINDOW(v->window)), ==, "b.png");
  wait_load(v);
  g_assert_true(g_action_group_get_action_enabled(actions, "trash"));
  g_assert_cmpint(v->index, ==, 2);
  g_assert_cmpint(gdk_texture_get_width(v->canvas->texture), ==, 6);
  g_assert_cmpint(gdk_texture_get_height(v->canvas->texture), ==, 7);
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "c.png");

  go(v, 1);
  wait_load(v);
  g_assert_cmpint(v->index, ==, 0);
  g_assert_cmpint(gdk_texture_get_width(v->canvas->texture), ==, 2);

  go(v, -1);
  wait_load(v);
  g_assert_cmpint(v->index, ==, 2);

  /* If the current picture is no longer in the folder listing, Previous and
   * Next start from an end of the list rather than skipping an entry. */
  v->index = -1;
  go(v, -1);
  wait_load(v);
  g_assert_cmpint(v->index, ==, 2);
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "c.png");
  v->index = -1;
  go(v, 1);
  wait_load(v);
  g_assert_cmpint(v->index, ==, 0);
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "a.png");

  act_in(NULL, NULL, v);
  g_assert_cmpfloat(v->canvas->zoom, >, 1);
  g_assert_cmpfloat(canvas_zoom(v->canvas), >, 1);
  act_fit(NULL, NULL, v);
  g_assert_cmpfloat(v->canvas->zoom, ==, 0);
  act_full_size(NULL, NULL, v);
  g_assert_cmpfloat(v->canvas->zoom, ==, 1);
  g_assert_nonnull(strstr(adw_window_title_get_subtitle(ADW_WINDOW_TITLE(v->title)), "2 × 3"));
  act_right(NULL, NULL, v);
  g_assert_cmpint(v->canvas->turns, ==, 1);
  g_assert_cmpfloat(v->canvas->zoom, ==, 0);
  g_assert_nonnull(strstr(adw_window_title_get_subtitle(ADW_WINDOW_TITLE(v->title)), "3 × 2"));
  act_left(NULL, NULL, v);
  g_assert_cmpint(v->canvas->turns, ==, 0);
  g_assert_nonnull(strstr(adw_window_title_get_subtitle(ADW_WINDOW_TITLE(v->title)), "2 × 3"));

  gtk_window_close(GTK_WINDOW(v->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_cmpint(g_unlink(a), ==, 0);
  g_assert_cmpint(g_unlink(b), ==, 0);
  g_assert_cmpint(g_unlink(c), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_folder_scan(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewerFolder", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-folder-XXXXXX", NULL);
  g_autofree char *other = g_dir_make_tmp("andesite-viewer-other-XXXXXX", NULL);
  g_autofree char *a = g_build_filename(dir, "photo-2.png", NULL);
  g_autofree char *b = g_build_filename(dir, "photo-10.png", NULL);
  g_autofree char *hidden = g_build_filename(dir, ".hidden.png", NULL);
  g_autofree char *text = g_build_filename(dir, "notes.txt", NULL);
  g_autofree char *c = g_build_filename(other, "alone.png", NULL);
  g_assert_true(make_png(a, 2, 3));
  g_assert_true(make_png(b, 4, 5));
  g_assert_true(make_png(hidden, 6, 7));
  g_assert_true(g_file_set_contents(text, "notes", -1, NULL));
  g_assert_true(make_png(c, 8, 9));
  g_autoptr(GFile) first = g_file_new_for_path(a);
  g_autoptr(GFile) second = g_file_new_for_path(b);
  g_autoptr(GFile) alone = g_file_new_for_path(c);

  Viewer *v = viewer_new(GTK_APPLICATION(app));
  open_file(v, first);
  /* No main context dispatch yet. Opening a picture must return before the
   * folder list is installed, even in a tiny directory. */
  g_assert_true(!v->files || !v->files->len);
  go(v, 1);
  wait_load(v);
  g_assert_true(g_file_equal(v->file, second));
  g_assert_cmpuint(v->files->len, ==, 2);
  g_assert_cmpint(v->index, ==, 1);
  g_assert_nonnull(strstr(adw_window_title_get_subtitle(ADW_WINDOW_TITLE(v->title)), "2 of 2"));

  open_file(v, first);
  go(v, 1);
  go(v, 1);
  wait_load(v);
  g_assert_true(g_file_equal(v->file, first));

  open_file(v, first);
  g_autoptr(GCancellable) stale = g_object_ref(v->listing);
  go(v, 1);
  open_file(v, alone);
  g_assert_true(g_cancellable_is_cancelled(stale));
  wait_load(v);
  g_assert_true(g_file_equal(v->file, alone));
  g_assert_cmpint(v->index, ==, 0);
  g_assert_cmpuint(v->files->len, ==, 1);
  g_assert_false(gtk_widget_get_visible(v->next));
  g_assert_cmpint(gdk_texture_get_width(v->canvas->texture), ==, 8);

  /* A picture may be shown and trashed before its neighbours are known. */
  open_file(v, first);
  wait_load(v);
  list_folder(v);
  act_trash(NULL, NULL, v);
  wait_load(v);
  g_assert_false(g_file_test(a, G_FILE_TEST_EXISTS));
  g_assert_true(g_file_equal(v->file, second));
  g_assert_cmpuint(v->files->len, ==, 1);

  open_file(v, alone);
  g_autoptr(GCancellable) closing = g_object_ref(v->listing);
  gtk_window_destroy(GTK_WINDOW(v->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_true(g_cancellable_is_cancelled(closing));
  g_assert_cmpint(g_unlink(b), ==, 0);
  g_assert_cmpint(g_unlink(c), ==, 0);
  g_assert_cmpint(g_unlink(hidden), ==, 0);
  g_assert_cmpint(g_unlink(text), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
  g_assert_cmpint(g_rmdir(other), ==, 0);
}

static void ignore_change(gpointer data) { (void)data; }

static void test_wheel_before_pointer_moves(void)
{
  g_autoptr(GBytes) pixels = g_bytes_new_take(g_malloc0(800 * 600 * 4), 800 * 600 * 4);
  g_autoptr(GdkTexture) texture = gdk_memory_texture_new(800, 600, GDK_MEMORY_R8G8B8A8, pixels, 800 * 4);
  Canvas *c = g_object_ref_sink(g_object_new(TYPE_CANVAS, NULL));
  c->changed = ignore_change;
  canvas_set_texture(c, texture, TRUE);
  gtk_widget_allocate(GTK_WIDGET(c), 400, 300, -1, NULL);
  g_assert_cmpint(gtk_widget_get_width(GTK_WIDGET(c)), ==, 400);
  g_assert_cmpint(gtk_widget_get_height(GTK_WIDGET(c)), ==, 300);
  g_assert_cmpfloat(canvas_zoom(c), ==, 0.5);

  /* Wheel zoom before any motion event must anchor at the middle, not (0, 0). */
  g_autoptr(GtkEventController) scroll = g_object_ref_sink(gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES));
  g_assert_true(on_scroll(GTK_EVENT_CONTROLLER_SCROLL(scroll), 0, -1, c));
  g_assert_cmpfloat_with_epsilon(c->zoom, 0.6, 1e-9);
  g_assert_cmpfloat_with_epsilon(c->x, 0, 1e-9);
  g_assert_cmpfloat_with_epsilon(c->y, 0, 1e-9);

  /* After motion, zoom keeps the point under the pointer fixed. */
  on_motion(NULL, 50, 60, c);
  g_assert_true(on_scroll(GTK_EVENT_CONTROLLER_SCROLL(scroll), 0, -1, c));
  g_assert_cmpfloat(c->x, >, 0);
  g_assert_cmpfloat(c->y, >, 0);

  g_object_unref(c);
}

static void test_broken_image(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewerBroken", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-bad-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = g_build_filename(dir, "broken.png", NULL);
  g_assert_true(g_file_set_contents(path, "not a picture", -1, NULL));
  Viewer *v = viewer_new(GTK_APPLICATION(app));
  gtk_window_present(GTK_WINDOW(v->window));
  g_autoptr(GFile) f = g_file_new_for_path(path);
  GActionGroup *actions = G_ACTION_GROUP(v->window);
  g_assert_false(g_action_group_get_action_enabled(actions, "trash"));
  open_file(v, f);
  wait_load(v);
  g_assert_null(v->canvas->texture);
  g_assert_cmpstr(gtk_stack_get_visible_child_name(GTK_STACK(v->stack)), ==, "status");
  g_assert_cmpstr(adw_status_page_get_title(ADW_STATUS_PAGE(v->status)), ==, "This picture cannot be shown");
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "broken.png");

  g_assert_cmpstr(gtk_window_get_title(GTK_WINDOW(v->window)), ==, "broken.png");

  /* Trashing the last (broken) picture returns to the empty state, not the old error text. */
  g_assert_true(g_action_group_get_action_enabled(actions, "trash"));
  g_action_group_activate_action(actions, "trash", NULL);
  g_assert_false(g_action_group_get_action_enabled(actions, "trash"));
  g_assert_null(v->file);
  g_assert_false(g_file_test(path, G_FILE_TEST_EXISTS));
  g_assert_cmpstr(adw_status_page_get_title(ADW_STATUS_PAGE(v->status)), ==, "No picture open");
  g_assert_cmpstr(adw_status_page_get_description(ADW_STATUS_PAGE(v->status)), ==, "Drop one here, or choose one");
  g_assert_cmpstr(adw_status_page_get_icon_name(ADW_STATUS_PAGE(v->status)), ==, "image-x-generic-symbolic");
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "Image Viewer");
  g_assert_cmpstr(gtk_window_get_title(GTK_WINDOW(v->window)), ==, "Image Viewer");
  g_assert_cmpstr(gtk_stack_get_visible_child_name(GTK_STACK(v->stack)), ==, "status");

  gtk_window_close(GTK_WINDOW(v->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_cmpint(g_unlink(path), !=, 0); /* already in the trash */
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  adw_init();
  g_test_add_func("/viewer/folder-scan", test_folder_scan);
  g_test_add_func("/viewer/navigation", test_navigation);
  g_test_add_func("/viewer/broken-image", test_broken_image);
  g_test_add_func("/viewer/wheel-before-motion", test_wheel_before_pointer_moves);
  return g_test_run();
}
