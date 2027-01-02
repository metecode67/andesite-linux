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

static void test_folder_formats(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewerFormats", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-formats-XXXXXX", NULL);
  g_autofree char *png = g_build_filename(dir, "photo.png", NULL);
  g_assert_true(make_png(png, 2, 3));
  g_autoptr(GHashTable) supported = pixbuf_mime_types();
  static const struct { const char *name, *data; } candidates[] = {
    { "diagram.svg", "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"2\" height=\"2\"/>" },
    { "photo.avif", "not decodable by this GdkPixbuf" },
    { "photo.heic", "not decodable by this GdkPixbuf" },
    { "photo.jxl", "not decodable by this GdkPixbuf" },
  };
  g_autofree char *unsupported = NULL;
  for (guint i = 0; i < G_N_ELEMENTS(candidates); i++) {
    g_autofree char *path = g_build_filename(dir, candidates[i].name, NULL);
    g_assert_true(g_file_set_contents(path, candidates[i].data, -1, NULL));
    g_autoptr(GFile) file = g_file_new_for_path(path);
    g_autoptr(GFileInfo) info = g_file_query_info(file, "standard::content-type", G_FILE_QUERY_INFO_NONE, NULL, NULL);
    const char *type = info ? g_file_info_get_content_type(info) : NULL;
    if (type && g_str_has_prefix(type, "image/") && !g_hash_table_contains(supported, type)) {
      unsupported = g_steal_pointer(&path);
      break;
    }
    g_assert_cmpint(g_unlink(path), ==, 0);
  }
  if (!unsupported) {
    g_assert_cmpint(g_unlink(png), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_test_skip("no candidate image MIME type is unsupported by this host's GdkPixbuf");
    return;
  }

  g_autoptr(GFile) first = g_file_new_for_path(png);
  Viewer *v = viewer_new(GTK_APPLICATION(app));
  open_file(v, first);
  wait_load(v);
  g_assert_cmpuint(v->files->len, ==, 1);
  g_assert_cmpstr(v->files->pdata[0], ==, "photo.png");
  g_assert_cmpint(v->index, ==, 0);
  g_assert_nonnull(v->canvas->texture);
  g_assert_false(gtk_widget_get_visible(v->previous));
  g_assert_false(gtk_widget_get_visible(v->next));

  gtk_window_destroy(GTK_WINDOW(v->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_cmpint(g_unlink(png), ==, 0);
  g_assert_cmpint(g_unlink(unsupported), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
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

static void test_display_size(void)
{
  int w, h;
  g_assert_false(display_size(3000, 3000, &w, &h));
  g_assert_cmpint(w, ==, 3000);
  g_assert_cmpint(h, ==, 3000);
  g_assert_true(display_size(10000, 10000, &w, &h));
  g_assert_cmpint(w, ==, 3162);
  g_assert_cmpint(h, ==, 3162);
  g_assert_cmpint((gint64)w * h, <=, MAX_DISPLAY_PIXELS);
  g_assert_true(display_size(20000, 4000, &w, &h));
  g_assert_cmpint((gint64)w * h, <=, MAX_DISPLAY_PIXELS);
  g_assert_cmpint(ABS((gint64)w * 4000 - (gint64)h * 20000), <=, 20000); /* aspect ratio within rounding */
  g_assert_cmpint(w, ==, 7071);
  g_assert_cmpint(h, ==, 1414);
}

static void test_scale_for_display(void)
{
  GdkPixbuf *src = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 4, 4);
  gdk_pixbuf_fill(src, 0x0a141eff); /* premultiplied doesn't matter: R=10 G=20 B=30 A=255 */
  g_autoptr(GdkPixbuf) scaled = scale_for_display(src, 2, 2, NULL);
  g_assert_nonnull(scaled);
  g_assert_cmpint(gdk_pixbuf_get_width(scaled), ==, 2);
  g_assert_cmpint(gdk_pixbuf_get_height(scaled), ==, 2);
  const guint8 *p = gdk_pixbuf_read_pixels(scaled);
  for (int i = 0; i < 4; i++) {
    g_assert_cmpint(p[i * 4 + 0], ==, 10);
    g_assert_cmpint(p[i * 4 + 1], ==, 20);
    g_assert_cmpint(p[i * 4 + 2], ==, 30);
    g_assert_cmpint(p[i * 4 + 3], ==, 255);
  }
  g_object_unref(src);

  /* The second sample is beyond the range of a 16-bit column index. */
  g_autoptr(GdkPixbuf) wide = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 100000, 1);
  g_assert_nonnull(wide);
  gdk_pixbuf_fill(wide, 0);
  memset(gdk_pixbuf_get_pixels(wide) + 3 * 65536, 255, 3 * (100000 - 65536));
  g_autoptr(GdkPixbuf) pair = scale_for_display(wide, 2, 1, NULL);
  g_assert_nonnull(pair);
  g_assert_cmpint(gdk_pixbuf_read_pixels(pair)[0], ==, 0);
  g_assert_cmpint(gdk_pixbuf_read_pixels(pair)[3], ==, 255);
}

static void test_oversized_header(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewerBig", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-big-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = g_build_filename(dir, "huge.png", NULL);
  /* Only the header is needed: the viewer refuses by dimensions before decoding. */
  static const guint8 png[] = {
    0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
    0x00, 0x00, 0x00, 0x0d, 'I', 'H', 'D', 'R',
    0x00, 0x00, 0x4e, 0x20, /* 20000 */
    0x00, 0x00, 0x4e, 0x20,
    0x08, 0x02, 0x00, 0x00, 0x00,
    0x6c, 0x12, 0xd1, 0x6e, /* CRC of IHDR */
    0x00, 0x00, 0x00, 0x00, 'I', 'D', 'A', 'T', 0x35, 0xaf, 0x06, 0x1e, /* empty IDAT */
    0x00, 0x00, 0x00, 0x00, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82
  };
  g_assert_true(g_file_set_contents(path, (const char *)png, sizeof png, NULL));
  Viewer *v = viewer_new(GTK_APPLICATION(app));
  gtk_window_present(GTK_WINDOW(v->window));
  g_autoptr(GFile) f = g_file_new_for_path(path);
  open_file(v, f);
  wait_load(v);
  g_assert_null(v->canvas->texture);
  g_assert_cmpstr(gtk_stack_get_visible_child_name(GTK_STACK(v->stack)), ==, "status");
  g_assert_cmpstr(adw_status_page_get_description(ADW_STATUS_PAGE(v->status)), ==, "This picture is too large (20000 × 20000)");
  gtk_window_close(GTK_WINDOW(v->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_rapid_navigation(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewerRapid", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-rapid-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *a = g_build_filename(dir, "a.png", NULL);
  g_autofree char *b = g_build_filename(dir, "b.png", NULL);
  g_autofree char *c = g_build_filename(dir, "c.png", NULL);
  g_assert_true(make_png(a, 64, 32));
  g_assert_true(make_png(b, 32, 64));
  g_assert_true(make_png(c, 48, 48));
  Viewer *v = viewer_new(GTK_APPLICATION(app));
  gtk_window_present(GTK_WINDOW(v->window));
  g_autoptr(GFile) fa = g_file_new_for_path(a);
  open_file(v, fa);
  wait_load(v);
  /* Like pressing Right faster than pictures decode: only the last one must win. */
  go(v, 1);
  go(v, 1);
  go(v, 1);
  wait_load(v);
  g_assert_cmpint(v->index, ==, 0);
  g_assert_nonnull(v->canvas->texture);
  g_assert_cmpint(gdk_texture_get_width(v->canvas->texture), ==, 64);
  g_assert_cmpstr(adw_window_title_get_title(ADW_WINDOW_TITLE(v->title)), ==, "a.png");
  gtk_window_close(GTK_WINDOW(v->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_cmpint(g_unlink(a), ==, 0);
  g_assert_cmpint(g_unlink(b), ==, 0);
  g_assert_cmpint(g_unlink(c), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static gboolean drop_files(Viewer *v, GFile **files, gsize n)
{
  GValue value = G_VALUE_INIT;
  g_value_init(&value, GDK_TYPE_FILE_LIST);
  g_value_take_boxed(&value, gdk_file_list_new_from_array(files, n));
  gboolean handled = on_drop(NULL, &value, 0, 0, v);
  g_value_unset(&value);
  return handled;
}

static void test_multi_file_drop(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewerDrop", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-drop-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *a = g_build_filename(dir, "drop-a.png", NULL);
  g_autofree char *b = g_build_filename(dir, "drop-b.png", NULL);
  g_autofree char *c = g_build_filename(dir, "drop-c.png", NULL);
  g_assert_true(make_png(a, 2, 3));
  g_assert_true(make_png(b, 4, 5));
  g_assert_true(make_png(c, 6, 7));
  g_autoptr(GFile) fa = g_file_new_for_path(a);
  g_autoptr(GFile) fb = g_file_new_for_path(b);
  g_autoptr(GFile) fc = g_file_new_for_path(c);

  Viewer *v = viewer_new(GTK_APPLICATION(app));
  gtk_window_present(GTK_WINDOW(v->window));
  GFile *dropped[] = { fa, fb, fc };
  g_assert_true(drop_files(v, dropped, G_N_ELEMENTS(dropped)));

  GList *windows = gtk_application_get_windows(GTK_APPLICATION(app));
  g_assert_cmpuint(g_list_length(windows), ==, 3);
  gboolean saw_a = FALSE, saw_b = FALSE, saw_c = FALSE;
  for (GList *l = windows; l; l = l->next) {
    GtkWindow *window = l->data;
    g_assert_true(gtk_widget_get_visible(GTK_WIDGET(window)));
    Viewer *view = g_object_get_data(G_OBJECT(window), "viewer");
    g_assert_nonnull(view);
    wait_load(view);
    g_assert_nonnull(view->file);
    g_assert_nonnull(view->canvas->texture);
    if (g_file_equal(view->file, fa)) {
      g_assert_false(saw_a);
      saw_a = TRUE;
      g_assert_cmpint(gdk_texture_get_width(view->canvas->texture), ==, 2);
      g_assert_cmpint(gdk_texture_get_height(view->canvas->texture), ==, 3);
    } else if (g_file_equal(view->file, fb)) {
      g_assert_false(saw_b);
      saw_b = TRUE;
      g_assert_cmpint(gdk_texture_get_width(view->canvas->texture), ==, 4);
      g_assert_cmpint(gdk_texture_get_height(view->canvas->texture), ==, 5);
    } else {
      g_assert_true(g_file_equal(view->file, fc));
      g_assert_false(saw_c);
      saw_c = TRUE;
      g_assert_cmpint(gdk_texture_get_width(view->canvas->texture), ==, 6);
      g_assert_cmpint(gdk_texture_get_height(view->canvas->texture), ==, 7);
    }
  }
  g_assert_true(saw_a && saw_b && saw_c);
  g_assert_true(g_file_equal(v->file, fa));

  for (;;) {
    GList *open = gtk_application_get_windows(GTK_APPLICATION(app));
    if (!open)
      break;
    gtk_window_destroy(GTK_WINDOW(open->data));
    while (g_main_context_iteration(NULL, FALSE))
      ;
  }
  g_assert_cmpint(g_unlink(a), ==, 0);
  g_assert_cmpint(g_unlink(b), ==, 0);
  g_assert_cmpint(g_unlink(c), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

/* Two looping frames, each a second long. Use source IDs rather than sleeps
 * so a slow test host cannot change the expected animation timer counts. */
static void test_animation_visibility(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestViewerAnimation", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-animation-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *gif = g_build_filename(dir, "loop.gif", NULL);
  g_autofree char *png = g_build_filename(dir, "still.png", NULL);
  gsize size;
  g_autofree guchar *bytes = g_base64_decode(
    "R0lGODlhAgADAIEAAP8AAAAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQAZAAAACwAAAAAAgADAAAIBgABCBwYEAAh+QQBZAABACwAAAAAAgADAIEAAP8AAAAAAAAAAAAIBgABCBwYEAA7", &size);
  g_assert_true(g_file_set_contents(gif, (const char *)bytes, size, NULL));
  g_assert_true(make_png(png, 4, 5));
  g_autoptr(GFile) loop = g_file_new_for_path(gif);
  g_autoptr(GFile) still = g_file_new_for_path(png);
  Viewer *v = viewer_new(GTK_APPLICATION(app));
  open_file(v, loop); /* loading completes before the window has been mapped */
  wait_load(v);
  g_assert_nonnull(v->animation);
  g_assert_nonnull(v->canvas->texture);
  g_assert_cmpuint(v->frame, ==, 0);

  gtk_window_present(GTK_WINDOW(v->window));
  wait_load(v);
  g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(v->canvas)));
  g_assert_cmpuint(v->frame, !=, 0);
  guint previous = v->frame;
  GSource *source = g_main_context_find_source_by_id(NULL, previous);
  g_assert_nonnull(source);
  /* Repeated visibility reports do not add another timer. */
  set_animation_visible(v, TRUE);
  g_assert_cmpuint(v->frame, ==, previous);
  /* Dispatch one visible frame opportunity and prove the one-shot re-arms. */
  g_source_set_ready_time(source, 0);
  wait_load(v);
  g_assert_cmpuint(v->frame, !=, 0);
  g_assert_cmpuint(v->frame, !=, previous);
  g_assert_null(g_main_context_find_source_by_id(NULL, previous));

  act_right(NULL, NULL, v);
  act_in(NULL, NULL, v);
  double zoom = v->canvas->zoom;
  previous = v->frame;
  gtk_widget_set_visible(v->window, FALSE);
  g_assert_false(gtk_widget_get_mapped(GTK_WIDGET(v->canvas)));
  g_assert_cmpuint(v->frame, ==, 0);
  g_assert_null(g_main_context_find_source_by_id(NULL, previous));
  g_assert_nonnull(v->animation);
  gtk_window_present(GTK_WINDOW(v->window));
  wait_load(v);
  g_assert_cmpuint(v->frame, !=, 0);
  g_assert_cmpint(v->canvas->turns, ==, 1);
  g_assert_cmpfloat(v->canvas->zoom, ==, zoom);

  /* The canvas can also disappear while the toplevel stays mapped. */
  previous = v->frame;
  gtk_stack_set_visible_child_name(GTK_STACK(v->stack), "status");
  g_assert_cmpuint(v->frame, ==, 0);
  g_assert_null(g_main_context_find_source_by_id(NULL, previous));
  gtk_stack_set_visible_child_name(GTK_STACK(v->stack), "picture");
  g_assert_cmpuint(v->frame, !=, 0);

  /* The suspension handler shares exactly the same timer transition.
   * A compositor-specific minimize/occlusion test needs a Wayland session. */
  previous = v->frame;
  set_animation_visible(v, FALSE);
  g_assert_cmpuint(v->frame, ==, 0);
  g_assert_null(g_main_context_find_source_by_id(NULL, previous));
  on_suspended(G_OBJECT(v->window), NULL, v);
  g_assert_cmpuint(v->frame, !=, 0);

  gtk_widget_set_visible(v->window, FALSE);
  open_file(v, still);
  wait_load(v);
  g_assert_null(v->animation);
  g_assert_cmpuint(v->frame, ==, 0);
  gtk_window_present(GTK_WINDOW(v->window));
  wait_load(v);
  g_assert_cmpuint(v->frame, ==, 0);
  gtk_widget_set_visible(v->window, FALSE);
  open_file(v, loop);
  wait_load(v);
  g_assert_nonnull(v->animation);
  g_assert_cmpuint(v->frame, ==, 0);
  gtk_window_present(GTK_WINDOW(v->window));
  wait_load(v);
  previous = v->frame;
  g_assert_cmpuint(previous, !=, 0);
  gtk_window_close(GTK_WINDOW(v->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_assert_null(g_main_context_find_source_by_id(NULL, previous));
  g_assert_cmpint(g_unlink(gif), ==, 0);
  g_assert_cmpint(g_unlink(png), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  adw_init();
  g_test_add_func("/viewer/folder-scan", test_folder_scan);
  g_test_add_func("/viewer/folder-formats", test_folder_formats);
  g_test_add_func("/viewer/navigation", test_navigation);
  g_test_add_func("/viewer/broken-image", test_broken_image);
  g_test_add_func("/viewer/wheel-before-motion", test_wheel_before_pointer_moves);
  g_test_add_func("/viewer/oversized-header", test_oversized_header);
  g_test_add_func("/viewer/rapid-navigation", test_rapid_navigation);
  g_test_add_func("/viewer/multi-file-drop", test_multi_file_drop);
  g_test_add_func("/viewer/animation-visibility", test_animation_visibility);
  g_test_add_func("/viewer/display-size", test_display_size);
  g_test_add_func("/viewer/scale", test_scale_for_display);
  return g_test_run();
}
