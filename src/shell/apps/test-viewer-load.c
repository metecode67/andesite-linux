/* The decoder and scaler run without a display. Observe the actual decoder
 * API calls, cancelling just before closing a TIFF's buffered stream. */
#include "andesite.h"
#include <glib/gstdio.h>
#include <string.h>

typedef struct {
  GCancellable *cancel_at_close;
  guint closes, zero_size_hints, prepared;
} DecodeObservation;

/* Set by the test around one synchronous worker invocation. Interpose only
 * viewer.c's own calls and always delegate to the actual library. */
static DecodeObservation *observation;

static void prepared(GdkPixbufLoader *loader, DecodeObservation *o) { o->prepared++; }

static void observe_set_size(GdkPixbufLoader *loader, int width, int height)
{
  if (observation && width == 0 && height == 0)
    observation->zero_size_hints++;
  gdk_pixbuf_loader_set_size(loader, width, height);
}

static gboolean observe_close(GdkPixbufLoader *loader, GError **error)
{
  if (observation) {
    observation->closes++;
    g_signal_connect(loader, "area-prepared", G_CALLBACK(prepared), observation);
    if (observation->cancel_at_close)
      g_cancellable_cancel(observation->cancel_at_close);
  }
  return gdk_pixbuf_loader_close(loader, error);
}

typedef struct {
  GCancellable *cancel;
  gsize bytes;
  guint reads, writes;
} StreamProbe;

static StreamProbe *stream_probe;

static gssize counted_stream_read(GInputStream *stream, void *buffer, gsize count,
                                  GCancellable *cancel, GError **error)
{
  gssize n = g_input_stream_read(stream, buffer, count, cancel, error);
  if (stream_probe && n > 0) {
    stream_probe->bytes += (gsize)n;
    stream_probe->reads++;
    if (stream_probe->cancel)
      g_cancellable_cancel(stream_probe->cancel);
  }
  return n;
}

static gboolean observe_write(GdkPixbufLoader *loader, const guchar *buf, gsize count, GError **error)
{
  if (stream_probe)
    stream_probe->writes++;
  return gdk_pixbuf_loader_write(loader, buf, count, error);
}

#define g_input_stream_read counted_stream_read
#define gdk_pixbuf_loader_write observe_write
#define gdk_pixbuf_loader_set_size observe_set_size
#define gdk_pixbuf_loader_close observe_close
#define main viewer_main
#include "viewer.c"
#undef main
#undef gdk_pixbuf_loader_close
#undef gdk_pixbuf_loader_set_size
#undef gdk_pixbuf_loader_write
#undef g_input_stream_read

static char *make_tiff(const char *dir)
{
  /* A synthetic 2x3 RGB TIFF, with all six pixels (10, 20, 30).
   * Both native TIFF and Glycin buffer it until close. */
  static const char image[] =
    "SUkqAAgAAAAKAAABBAABAAAAAgAAAAEBBAABAAAAAwAAAAIBAwADAAAAhgAAAAMBAwABAAAAAQAAAAYBAwABAAAAAgAAABEB"
    "BAABAAAAjAAAABUBAwABAAAAAwAAABYBBAABAAAAAwAAABcBBAABAAAAEgAAABwBAwABAAAAAQAAAAAAAAAIAAgACAAKFB4K"
    "FB4KFB4KFB4KFB4KFB4=";
  gsize size;
  g_autofree guchar *bytes = g_base64_decode(image, &size);
  char *path = g_build_filename(dir, "late.tiff", NULL);
  g_assert_true(g_file_set_contents(path, (const char *)bytes, size, NULL));
  return path;
}

static void assert_cancelled_decode(DecodeObservation *o)
{
  g_assert_cmpuint(o->closes, ==, 1);
  g_assert_cmpuint(o->zero_size_hints, ==, 1);
  /* Native TIFF honours the documented zero-size hint and avoids allocating
   * the raster. Glycin (including Ubuntu's CI build) still prepares a frame.
   * Cancellation must discard the result regardless of the decoder. */
  g_test_message("Cancelled TIFF raster preparations: %u (backend-dependent)", o->prepared);
}

static void test_tiff_late_cancel(void)
{
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-load-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = make_tiff(dir);
  g_autoptr(GFile) file = g_file_new_for_path(path);
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  DecodeObservation o = { .cancel_at_close = cancel };
  g_autoptr(GError) error = NULL;
  Loaded partial = {0};

  observation = &o;
  gboolean ok = load_with_loader(file, path, &partial, &error, cancel);
  observation = NULL;
  g_assert_false(ok);
  g_assert_true(g_cancellable_is_cancelled(cancel));
  g_assert_nonnull(error);
  g_assert_null(partial.texture);
  g_assert_null(partial.animation);
  assert_cancelled_decode(&o);

  /* Also test the worker's actual cancellation result. Disable GTask's
   * automatic masking of a successful result so it cannot hide a mistake
   * in load_thread's own cancellation/fallback handling. */
  g_clear_error(&error);
  g_clear_object(&cancel);
  cancel = g_cancellable_new();
  o = (DecodeObservation){ .cancel_at_close = cancel };
  g_autoptr(GTask) task = g_task_new(NULL, cancel, NULL, NULL);
  g_task_set_check_cancellable(task, FALSE);
  g_task_set_task_data(task, g_object_ref(file), g_object_unref);
  observation = &o;
  g_task_run_in_thread_sync(task, load_thread);
  observation = NULL;
  g_assert_null(g_task_propagate_pointer(task, &error));
  g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  assert_cancelled_decode(&o);

  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_tiff_stream_cancel(void)
{
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-stream-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = make_tiff(dir);
  g_autofree char *contents = NULL;
  gsize len = 0;
  g_assert_true(g_file_get_contents(path, &contents, &len, NULL));
  gsize padded = 128 * 1024;
  g_assert_cmpuint(len, <, padded);
  g_autofree guchar *data = g_malloc0(padded);
  memcpy(data, contents, len);
  g_assert_true(g_file_set_contents(path, (const char *)data, padded, NULL));
  g_autoptr(GFile) file = g_file_new_for_path(path);
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  g_autoptr(GError) error = NULL;
  Loaded partial = {0};
  StreamProbe probe = { .cancel = cancel };
  stream_probe = &probe;
  gboolean ok = load_with_loader(file, path, &partial, &error, cancel);
  stream_probe = NULL;
  g_assert_false(ok);
  g_assert_true(g_cancellable_is_cancelled(cancel));
  g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
  g_assert_cmpuint(probe.reads, ==, 1);
  g_assert_cmpuint(probe.writes, ==, 0);
  g_assert_cmpuint(probe.bytes, >, 0);
  g_assert_cmpuint(probe.bytes, <=, 32768);
  g_assert_null(partial.texture);
  g_assert_null(partial.animation);
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_tiff_active(void)
{
  g_autofree char *dir = g_dir_make_tmp("andesite-viewer-load-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *path = make_tiff(dir);
  g_autoptr(GFile) file = g_file_new_for_path(path);
  g_autoptr(GCancellable) cancel = g_cancellable_new();
  DecodeObservation o = {0};
  g_autoptr(GError) error = NULL;
  Loaded l = {0};

  observation = &o;
  gboolean ok = load_with_loader(file, path, &l, &error, cancel);
  observation = NULL;
  g_assert_true(ok);
  g_assert_no_error(error);
  g_assert_cmpuint(o.closes, ==, 1);
  g_assert_cmpuint(o.zero_size_hints, ==, 0);
  g_assert_cmpuint(o.prepared, ==, 1);
  g_assert_nonnull(l.texture);
  g_assert_null(l.animation);
  g_assert_cmpint(gdk_texture_get_width(l.texture), ==, 2);
  g_assert_cmpint(gdk_texture_get_height(l.texture), ==, 3);
  g_autoptr(GdkTextureDownloader) downloader = gdk_texture_downloader_new(l.texture);
  gdk_texture_downloader_set_format(downloader, GDK_MEMORY_R8G8B8A8);
  gsize stride;
  g_autoptr(GBytes) pixels = gdk_texture_downloader_download_bytes(downloader, &stride);
  gsize size;
  const guchar *data = g_bytes_get_data(pixels, &size);
  g_assert_cmpuint(size, >=, 2 * stride + 8);
  for (int y = 0; y < 3; y++)
    for (int x = 0; x < 2; x++) {
      const guchar *pixel = data + y * stride + x * 4;
      g_assert_cmpint(pixel[0], ==, 10);
      g_assert_cmpint(pixel[1], ==, 20);
      g_assert_cmpint(pixel[2], ==, 30);
      g_assert_cmpint(pixel[3], ==, 255);
    }
  g_clear_object(&l.texture);
  g_assert_cmpint(g_unlink(path), ==, 0);
  g_assert_cmpint(g_rmdir(dir), ==, 0);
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
  g_test_add_func("/viewer-load/tiff-stream-cancel", test_tiff_stream_cancel);
  g_test_add_func("/viewer-load/tiff-active", test_tiff_active);
  g_test_add_func("/viewer-load/cancelled-scale-rows", test_cancelled_scale_rows);
  g_test_add_func("/viewer-load/scale-active-and-cancelled", test_scale_active_and_cancelled);
  g_test_add_func("/viewer-load/cancelled-load", test_cancelled_load);
  return g_test_run();
}
