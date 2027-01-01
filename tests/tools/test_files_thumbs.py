"""A cached thumbnail must be one stable, regular, bounded image."""
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
THUMBS = TOP / "src/shell/files/thumbs.c"
HARNESS = r'''
#include "thumbs.c"
#include <glib/gstdio.h>
#include <stdarg.h>

static int probes;
static const char *swap_from, *swap_to;
static gboolean swap_armed;
static const char *probe_swap_from, *probe_swap_to;
static gboolean probe_swap_armed;

GdkPixbufFormat *__real_gdk_pixbuf_get_file_info(const gchar *filename, gint *width, gint *height);
GdkPixbufFormat *__wrap_gdk_pixbuf_get_file_info(const gchar *filename, gint *width, gint *height)
{
  probes++;
  GdkPixbufFormat *format = __real_gdk_pixbuf_get_file_info(filename, width, height);
  /* Replace the source between a separate probe and a later decode by pathname. */
  if (format && probe_swap_armed && g_strcmp0(filename, probe_swap_from) == 0) {
    probe_swap_armed = FALSE;
    g_assert_cmpint(g_rename(probe_swap_to, probe_swap_from), ==, 0);
  }
  return format;
}

int __real_open(const char *filename, int flags, ...);
int __wrap_open(const char *filename, int flags, ...)
{
  mode_t mode = 0;
  if (flags & O_CREAT) {
    va_list ap;
    va_start(ap, flags);
    mode = va_arg(ap, int);
    va_end(ap);
  }
  int fd = __real_open(filename, flags, mode);
  /* Replace the actual path after the cache reader has acquired its fd but
   * before it can inspect the fd or decode any bytes. */
  if (fd >= 0 && swap_armed && g_strcmp0(filename, swap_from) == 0) {
    swap_armed = FALSE;
    g_assert_cmpint(g_rename(swap_to, swap_from), ==, 0);
  }
  return fd;
}

static char *save_png(const char *path, int width, int height, const char *uri,
                      const char *mtime, gsize pad)
{
  g_autoptr(GdkPixbuf) p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, width, height);
  gdk_pixbuf_fill(p, 0x336699ff);
  if (pad) {
    g_autofree char *padding = g_strnfill((gssize)pad, 'x');
    if (!gdk_pixbuf_save(p, path, "png", NULL, "tEXt::Thumb::URI", uri,
                         "tEXt::Thumb::MTime", mtime, "tEXt::Pad", padding, NULL))
      return NULL;
  } else if (!gdk_pixbuf_save(p, path, "png", NULL, "tEXt::Thumb::URI", uri,
                              "tEXt::Thumb::MTime", mtime, NULL)) {
    return NULL;
  }
  return g_strdup(path);
}

static char *save_colored_png(const char *path, guint32 color)
{
  g_autoptr(GdkPixbuf) p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 128, 128);
  gdk_pixbuf_fill(p, color);
  if (!gdk_pixbuf_save(p, path, "png", NULL, NULL))
    return NULL;
  return g_strdup(path);
}

int main(void)
{
  g_autofree char *dir = g_dir_make_tmp("andesite-thumbs-XXXXXX", NULL);
  g_assert_nonnull(dir);
  const char *uri = "file:///tmp/example.png", *mtime = "1700000000";
  const gint64 mtime_value = 1700000000;
  g_autofree char *small = g_build_filename(dir, "small.png", NULL);
  g_autofree char *max = g_build_filename(dir, "max.png", NULL);
  g_autofree char *large = g_build_filename(dir, "large.png", NULL);
  g_autofree char *wrong = g_build_filename(dir, "wrong.png", NULL);
  g_autofree char *bad_time = g_build_filename(dir, "bad-time.png", NULL);
  g_autofree char *huge = g_build_filename(dir, "huge.png", NULL);
  g_autofree char *subdir = g_build_filename(dir, "a-directory", NULL);
  g_autofree char *race = g_build_filename(dir, "race.png", NULL);
  g_autofree char *racer = g_build_filename(dir, "racer.png", NULL);
  g_assert_nonnull(save_png(small, 128, 128, uri, mtime, 0));
  g_assert_nonnull(save_png(max, 256, 256, uri, mtime, 0));
  g_assert_nonnull(save_png(large, 300, 256, uri, mtime, 0));
  g_assert_nonnull(save_png(wrong, 128, 128, "file:///tmp/other.png", mtime, 0));
  g_assert_nonnull(save_png(bad_time, 128, 128, uri, "1700000000junk", 0));
  g_assert_nonnull(save_png(huge, 128, 128, uri, mtime, 3 << 20));
  g_assert_cmpint(g_mkdir(subdir, 0700), ==, 0);

  g_autoptr(GdkPixbuf) ok = load_cached(small, uri, mtime_value);
  g_assert_nonnull(ok);
  g_assert_cmpint(gdk_pixbuf_get_width(ok), ==, 128);
  g_autoptr(GdkPixbuf) exact = load_cached(max, uri, mtime_value);
  g_assert_nonnull(exact);
  g_assert_cmpint(gdk_pixbuf_get_width(exact), ==, 256);
  g_assert_cmpint(gdk_pixbuf_get_height(exact), ==, 256);

  /* Oversized entries, bad metadata and directories are rejected. */
  g_assert_null(load_cached(large, uri, mtime_value));
  g_assert_null(load_cached(huge, uri, mtime_value));
  g_assert_null(load_cached(wrong, uri, mtime_value));
  g_assert_null(load_cached(small, uri, mtime_value + 1));
  int before = probes;
  g_assert_null(load_cached(subdir, uri, mtime_value));
  g_assert_cmpint(probes, ==, before); /* a directory is not probed as an image */

  /* If the pathname is replaced after it was checked, decode only what the
   * first regular file supplied; never reopen the new pathname. */
  g_assert_nonnull(save_png(race, 128, 128, uri, mtime, 0));
  g_assert_nonnull(save_png(racer, 300, 256, uri, mtime, 0));
  swap_from = race;
  swap_to = racer;
  swap_armed = TRUE;
  g_autoptr(GdkPixbuf) raced = load_cached(race, uri, mtime_value);
  g_assert_false(swap_armed); /* the replacement really took place */
  g_assert_nonnull(raced);
  g_assert_cmpint(gdk_pixbuf_get_width(raced), ==, 128);
  g_assert_cmpint(gdk_pixbuf_get_height(raced), ==, 128);
  g_assert_null(load_cached(race, uri, mtime_value)); /* a new open sees the oversized replacement */

  /* Metadata must be the exact MTime, not merely a prefix of it. */
  g_assert_null(load_cached(bad_time, uri, mtime_value));

  /* Generating a thumbnail must read the source through one stable open, not
   * probe the path and then decode a replacement. */
  g_autofree char *source = g_build_filename(dir, "source.png", NULL);
  g_autofree char *replacement = g_build_filename(dir, "replacement.png", NULL);
  g_autofree char *made_cache = g_build_filename(dir, "made-cache.png", NULL);
  g_assert_nonnull(save_png(source, 128, 128, uri, mtime, 0));
  g_assert_nonnull(save_colored_png(replacement, 0xcc2211ff));
  probe_swap_from = source;
  probe_swap_to = replacement;
  probe_swap_armed = TRUE;
  g_autoptr(GdkPixbuf) made = make(source, made_cache, uri, mtime_value);
  g_assert_nonnull(made);
  const guchar *made_pixel = gdk_pixbuf_read_pixels(made);
  g_assert_cmpint(made_pixel[0], ==, 0x33);
  g_assert_cmpint(made_pixel[1], ==, 0x66);
  g_assert_cmpint(made_pixel[2], ==, 0x99);
  g_autoptr(GdkPixbuf) cached_made = load_cached(made_cache, uri, mtime_value);
  g_assert_nonnull(cached_made);
  const guchar *cached_made_pixel = gdk_pixbuf_read_pixels(cached_made);
  g_assert_cmpint(cached_made_pixel[0], ==, 0x33);
  g_assert_cmpint(cached_made_pixel[1], ==, 0x66);
  g_assert_cmpint(cached_made_pixel[2], ==, 0x99);

  g_clear_object(&made);
  g_clear_object(&cached_made);
  g_clear_object(&raced);
  g_clear_object(&ok);
  g_clear_object(&exact);
  g_remove(small); g_remove(max); g_remove(large); g_remove(wrong);
  g_remove(bad_time); g_remove(huge); g_remove(subdir);
  g_remove(race); g_remove(racer);
  g_remove(source); g_remove(replacement); g_remove(made_cache);
  g_rmdir(dir);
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
                 str(source), "-Wl,--wrap=gdk_pixbuf_get_file_info", "-Wl,--wrap=open",
                 "-o", str(binary), *flags],
                text=True, capture_output=True, timeout=60)
            self.assertEqual(build.returncode, 0, build.stderr)
            run = subprocess.run([str(binary)], text=True, capture_output=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("ok", run.stdout)


if __name__ == "__main__":
    unittest.main()
