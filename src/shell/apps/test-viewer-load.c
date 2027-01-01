/* The decoder and scaler run without a display. Exercise cancellation before a
 * deferred raster allocation and before any obsolete scale rows are written. */
#define main viewer_main
#include "viewer.c"
#undef main

static GdkPixbufLoader *tiff_loader(void)
{
  /* A synthetic 2x3 RGB TIFF, with all six pixels (10, 20, 30).
   * Its incremental loader does not allocate a raster until close. */
  static const char image[] =
    "SUkqAAgAAAAKAAABBAABAAAAAgAAAAEBBAABAAAAAwAAAAIBAwADAAAAhgAAAAMBAwABAAAAAQAAAAYBAwABAAAAAgAAABEB"
    "BAABAAAAjAAAABUBAwABAAAAAwAAABYBBAABAAAAAwAAABcBBAABAAAAEgAAABwBAwABAAAAAQAAAAAAAAAIAAgACAAKFB4K"
    "FB4KFB4KFB4KFB4KFB4=";
  g_autoptr(GError) error = NULL;
  GdkPixbufLoader *loader = gdk_pixbuf_loader_new_with_type("tiff", &error);
  if (!loader) {
    g_assert_error(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_UNKNOWN_TYPE);
    g_test_skip("TIFF loader not installed on the development host");
    return NULL;
  }
  gsize size;
  g_autofree guchar *bytes = g_base64_decode(image, &size);
  g_assert_true(gdk_pixbuf_loader_write(loader, bytes, size, &error));
  g_assert_no_error(error);
  g_assert_null(gdk_pixbuf_loader_get_pixbuf(loader));
  return loader;
}

static void prepared(GdkPixbufLoader *loader, guint *count) { (*count)++; }

static void test_tiff_late_cancel(void)
{
  g_autoptr(GdkPixbufLoader) loader = tiff_loader();
  if (!loader)
    return;
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  g_signal_connect(loader, "size-prepared", G_CALLBACK(cancel_before_pixels), cancel);
  guint count = 0;
  g_signal_connect(loader, "area-prepared", G_CALLBACK(prepared), &count);
  /* Simulate a new picture arriving after the previous TIFF was read but
   * before its close has allocated the raster. Closing is still required. */
  g_cancellable_cancel(cancel);
  gdk_pixbuf_loader_close(loader, NULL);
  g_assert_cmpuint(count, ==, 0);
  g_assert_null(gdk_pixbuf_loader_get_pixbuf(loader));
}

static void test_tiff_active(void)
{
  g_autoptr(GdkPixbufLoader) loader = tiff_loader();
  if (!loader)
    return;
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  g_signal_connect(loader, "size-prepared", G_CALLBACK(cancel_before_pixels), cancel);
  guint count = 0;
  g_signal_connect(loader, "area-prepared", G_CALLBACK(prepared), &count);
  g_autoptr(GError) error = NULL;
  g_assert_true(gdk_pixbuf_loader_close(loader, &error));
  g_assert_no_error(error);
  GdkPixbuf *pix = gdk_pixbuf_loader_get_pixbuf(loader);
  g_assert_nonnull(pix);
  g_assert_cmpuint(count, ==, 1);
  g_assert_cmpint(gdk_pixbuf_get_width(pix), ==, 2);
  g_assert_cmpint(gdk_pixbuf_get_height(pix), ==, 3);
  for (int y = 0; y < 3; y++)
    for (int x = 0; x < 2; x++) {
      const guchar *p = gdk_pixbuf_read_pixels(pix) + y * gdk_pixbuf_get_rowstride(pix) +
                        x * gdk_pixbuf_get_n_channels(pix);
      g_assert_cmpint(p[0], ==, 10);
      g_assert_cmpint(p[1], ==, 20);
      g_assert_cmpint(p[2], ==, 30);
    }
}

static void test_cancelled_scale_rows(void)
{
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  const guint8 src[] = { 10, 20, 30, 40, 50, 60 };
  guint8 dst[] = { 0xa5, 0xa5, 0xa5, 0xa5, 0xa5, 0xa5 };
  const guint32 x0[] = { 0, 1 }, x1[] = { 1, 1 };
  const guint16 xf[] = { 0, 0 };
  ScalePart part = { .src = src, .dst = dst, .sw = 2, .sh = 1, .sstride = 6, .n = 3,
                     .dw = 2, .dh = 1, .dstride = 6, .y0 = 0, .y1 = 1,
                     .x0 = x0, .x1 = x1, .xf = xf, .cancel = cancel };
  g_cancellable_cancel(cancel);
  scale_rows(&part);
  for (guint i = 0; i < G_N_ELEMENTS(dst); i++)
    g_assert_cmphex(dst[i], ==, 0xa5);
}

static void test_scale_active_and_cancelled(void)
{
  g_autoptr(GdkPixbuf) src = gdk_pixbuf_new(GDK_COLORSPACE_RGB, TRUE, 8, 128, 128);
  gdk_pixbuf_fill(src, 0x0a141eff);
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  /* Cover both the serial and two-worker scaling paths with an active request. */
  const int sizes[] = { 32, 64 };
  for (guint i = 0; i < G_N_ELEMENTS(sizes); i++) {
    int size = sizes[i];
    g_autoptr(GdkPixbuf) result = scale_for_display(src, size, size, cancel);
    g_assert_nonnull(result);
    g_assert_cmpint(gdk_pixbuf_get_width(result), ==, size);
    g_assert_cmpint(gdk_pixbuf_get_height(result), ==, size);
    for (int y = 0; y < size; y++)
      for (int x = 0; x < size; x++) {
        const guchar *p = gdk_pixbuf_read_pixels(result) + y * gdk_pixbuf_get_rowstride(result) + x * 4;
        g_assert_cmpint(p[0], ==, 10);
        g_assert_cmpint(p[1], ==, 20);
        g_assert_cmpint(p[2], ==, 30);
        g_assert_cmpint(p[3], ==, 255);
      }
  }
  g_cancellable_cancel(cancel);
  for (guint i = 0; i < G_N_ELEMENTS(sizes); i++)
    g_assert_null(scale_for_display(src, sizes[i], sizes[i], cancel));
}

static void cancelled_load_done(GObject *source, GAsyncResult *result, gpointer data)
{
  gboolean *done = data;
  g_autoptr(GError) error = NULL;
  g_assert_null(g_task_propagate_pointer(G_TASK(result), &error));
  g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  *done = TRUE;
}

static void test_cancelled_load(void)
{
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  g_autoptr(GFile) file = g_file_new_for_path("/not-opened-cancelled-image.png");
  gboolean done = FALSE;
  g_autoptr(GTask) task = g_task_new(NULL, cancel, cancelled_load_done, &done);
  g_task_set_task_data(task, g_object_ref(file), g_object_unref);
  g_cancellable_cancel(cancel);
  g_task_run_in_thread(task, load_thread);
  while (!done)
    g_main_context_iteration(NULL, TRUE);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/viewer-load/tiff-late-cancel", test_tiff_late_cancel);
  g_test_add_func("/viewer-load/tiff-active", test_tiff_active);
  g_test_add_func("/viewer-load/cancelled-scale-rows", test_cancelled_scale_rows);
  g_test_add_func("/viewer-load/scale-active-and-cancelled", test_scale_active_and_cancelled);
  g_test_add_func("/viewer-load/cancelled-load", test_cancelled_load);
  return g_test_run();
}
