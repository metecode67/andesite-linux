"""Thumbnail cache bounds, metadata and cancellation between decode stages."""
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
THUMBS = TOP / "src/shell/files/thumbs.c"
HARNESS = r'''
#include <gtk/gtk.h>
#include <glib/gstdio.h>
#include <string.h>

/* Stop a real request after the chosen I/O stage returns. No timing dependency. */
enum { NO_STOP, CACHE_HEADER, SOURCE_HEADER, SOURCE_PIXELS };
static int stop_at, source_headers, source_pixels, cache_pixels;
static const char *source_path, *cache_path;
static void abandon_request(void);

static GdkPixbufFormat *read_header(const char *path, int *w, int *h)
{
  GdkPixbufFormat *fmt = gdk_pixbuf_get_file_info(path, w, h);
  if (g_strcmp0(path, source_path) == 0) {
    source_headers++;
    if (stop_at == SOURCE_HEADER) abandon_request();
  } else if (g_strcmp0(path, cache_path) == 0 && stop_at == CACHE_HEADER)
    abandon_request();
  return fmt;
}

static GdkPixbuf *read_cache_pixels(const char *path, GError **error)
{
  if (g_strcmp0(path, cache_path) == 0) cache_pixels++;
  return gdk_pixbuf_new_from_file(path, error);
}

static GdkPixbuf *read_source_pixels(const char *path, int w, int h,
                                     gboolean preserve, GError **error)
{
  GdkPixbuf *p = gdk_pixbuf_new_from_file_at_scale(path, w, h, preserve, error);
  if (g_strcmp0(path, source_path) == 0) {
    source_pixels++;
    if (stop_at == SOURCE_PIXELS) abandon_request();
  }
  return p;
}

#define gdk_pixbuf_get_file_info read_header
#define gdk_pixbuf_new_from_file read_cache_pixels
#define gdk_pixbuf_new_from_file_at_scale read_source_pixels
#include "thumbs.c"
#undef gdk_pixbuf_get_file_info
#undef gdk_pixbuf_new_from_file
#undef gdk_pixbuf_new_from_file_at_scale

static Request *running;
static gboolean widget_gone;

static void abandon_request(void)
{
  if (widget_gone)
    cancel_request(running);  /* destroy need not cancel a shared token */
  else
    g_cancellable_cancel(running->cancellable);
}

static gboolean save_png(const char *path, int size, const char *uri, gint64 mtime)
{
  g_autoptr(GdkPixbuf) p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, size, size);
  gdk_pixbuf_fill(p, 0x336699ff);
  g_autofree char *m = g_strdup_printf("%" G_GINT64_FORMAT, mtime);
  return gdk_pixbuf_save(p, path, "png", NULL, "tEXt::Thumb::URI", uri,
                         "tEXt::Thumb::MTime", m, NULL);
}

static void check_stages(const char *dir, gint64 mtime)
{
  g_autofree char *path = g_build_filename(dir, "picture.png", NULL);
  g_autofree char *uri = g_filename_to_uri(path, NULL, NULL);
  g_autofree char *sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
  g_autofree char *name = g_strconcat(sum, ".png", NULL);
  g_autofree char *thumb_dir = g_build_filename(g_get_user_cache_dir(), "thumbnails", "large", NULL);
  g_autofree char *cached = g_build_filename(thumb_dir, name, NULL);
  g_assert_cmpint(g_mkdir_with_parents(thumb_dir, 0700), ==, 0);
  g_assert_true(save_png(path, 512, uri, mtime));
  source_path = path;
  cache_path = cached;
  /* First two rows also verify normal regeneration and a subsequent disk hit. */
  const int stages[] = {NO_STOP, NO_STOP, CACHE_HEADER, SOURCE_HEADER, SOURCE_PIXELS, CACHE_HEADER};
  for (size_t i = 0; i < G_N_ELEMENTS(stages); i++) {
    stop_at = stages[i];
    widget_gone = i == G_N_ELEMENTS(stages) - 1;
    if (i != 1) g_assert_true(save_png(cached, 128, uri, mtime - 1));
    source_headers = source_pixels = cache_pixels = 0;
    g_autoptr(GCancellable) c = g_cancellable_new();
    Request req = {.path = path, .mtime = mtime, .cancellable = c, .state = REQ_RUNNING};
    running = &req;
    do_work(&req);
    if (stop_at == NO_STOP) {
      g_assert_nonnull(req.texture);
      g_assert_cmpint(gdk_texture_get_width(req.texture), ==, THUMB_SIZE);
      g_assert_cmpint(source_pixels, ==, i == 0 ? 1 : 0);
      g_clear_object(&req.texture);
    } else {
      g_assert_null(req.texture);
      g_assert_cmpint(g_cancellable_is_cancelled(c), ==, !widget_gone);
      g_assert_cmpint(cache_pixels, ==, stop_at == CACHE_HEADER ? 0 : 1);
      g_assert_cmpint(source_headers, ==, stop_at == CACHE_HEADER ? 0 : 1);
      g_assert_cmpint(source_pixels, ==, stop_at == SOURCE_PIXELS ? 1 : 0);
      g_autoptr(GdkPixbuf) retained = gdk_pixbuf_new_from_file(cached, NULL);
      g_assert_nonnull(retained);
      g_assert_cmpstr(gdk_pixbuf_get_option(retained, "tEXt::Thumb::MTime"), ==, "1699999999");
    }
  }
}

int main(void)
{
  g_autofree char *dir = g_get_current_dir();
  g_autofree char *cache = g_build_filename(dir, "cache", NULL);
  g_setenv("XDG_CACHE_HOME", cache, TRUE);
  g_autoptr(GCancellable) c = g_cancellable_new();
  g_autofree char *uri = g_strdup("file:///tmp/example.png");
  const gint64 mtime = 1700000000;
  g_autofree char *small = g_build_filename(dir, "small.png", NULL);
  g_autofree char *large = g_build_filename(dir, "large.png", NULL);
  g_autofree char *wrong = g_build_filename(dir, "wrong.png", NULL);
  g_autofree char *huge = g_build_filename(dir, "huge.png", NULL);
  g_assert_true(save_png(small, 128, uri, mtime));
  g_assert_true(save_png(large, 512, uri, mtime));
  g_assert_true(save_png(wrong, 128, "file:///tmp/other.png", mtime));
  g_autofree char *bytes = g_malloc0(MAX_CACHE_BYTES + 1);
  g_assert_true(g_file_set_contents(huge, bytes, MAX_CACHE_BYTES + 1, NULL));

  Request req = {.mtime = mtime, .cancellable = c};
  g_autoptr(GdkPixbuf) ok = load_cached(&req, small, uri);
  g_assert_nonnull(ok);
  g_assert_cmpint(gdk_pixbuf_get_width(ok), ==, 128);
  /* Oversized entries must be rejected before a full-size decode. */
  g_assert_null(load_cached(&req, large, uri));
  g_assert_null(load_cached(&req, huge, uri));
  g_assert_null(load_cached(&req, wrong, uri));
  req.mtime++;
  g_assert_null(load_cached(&req, small, uri));
  check_stages(dir, mtime);
  g_print("ok\n");
  return 0;
}
'''


class FilesThumbs(unittest.TestCase):
    def test_cached_thumbnail_size_and_metadata_checks(self):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            self.skipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gtk4"]).returncode:
            self.skipTest("needs gtk4 development files")
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gtk4"], text=True))
        with tempfile.TemporaryDirectory(prefix="andesite-thumbs-test.") as tmp:
            root = Path(tmp)
            source = root / "harness.c"
            binary = root / "harness"
            source.write_text(HARNESS)
            build = subprocess.run(
                ["cc", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter", "-I", str(THUMBS.parent),
                 str(source), "-o", str(binary), *flags],
                text=True, capture_output=True, timeout=60)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(binary)], cwd=root, text=True, capture_output=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("ok", run.stdout)


if __name__ == "__main__":
    unittest.main()
