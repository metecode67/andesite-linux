"""A cached thumbnail must not decode an oversized or oversized-file image."""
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

static char *save_png(const char *path, int size, const char *uri, gint64 mtime)
{
  g_autoptr(GdkPixbuf) p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, size, size);
  gdk_pixbuf_fill(p, 0x336699ff);
  g_autofree char *m = g_strdup_printf("%" G_GINT64_FORMAT, mtime);
  if (!gdk_pixbuf_save(p, path, "png", NULL, "tEXt::Thumb::URI", uri,
                       "tEXt::Thumb::MTime", m, NULL))
    return NULL;
  return g_strdup(path);
}

int main(void)
{
  g_autofree char *dir = g_dir_make_tmp("andesite-thumbs-XXXXXX", NULL);
  g_assert_nonnull(dir);
  g_autofree char *uri = g_strdup("file:///tmp/example.png");
  const gint64 mtime = 1700000000;
  g_autofree char *small = g_build_filename(dir, "small.png", NULL);
  g_autofree char *large = g_build_filename(dir, "large.png", NULL);
  g_autofree char *wrong = g_build_filename(dir, "wrong.png", NULL);
  g_autofree char *huge = g_build_filename(dir, "huge.png", NULL);
  g_assert_nonnull(save_png(small, 128, uri, mtime));
  g_assert_nonnull(save_png(large, 512, uri, mtime));
  g_assert_nonnull(save_png(wrong, 128, "file:///tmp/other.png", mtime));
  g_autofree char *bytes = g_malloc0(MAX_CACHE_BYTES + 1);
  g_assert_true(g_file_set_contents(huge, bytes, MAX_CACHE_BYTES + 1, NULL));

  g_autoptr(GdkPixbuf) ok = load_cached(small, uri, mtime);
  g_assert_nonnull(ok);
  g_assert_cmpint(gdk_pixbuf_get_width(ok), ==, 128);
  /* Oversized entries must be rejected before a full-size decode. */
  g_assert_null(load_cached(large, uri, mtime));
  g_assert_null(load_cached(huge, uri, mtime));
  g_assert_null(load_cached(wrong, uri, mtime));
  g_assert_null(load_cached(small, uri, mtime + 1));
  g_remove(small); g_remove(large); g_remove(wrong); g_remove(huge); g_rmdir(dir);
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
            run = subprocess.run([str(binary)], text=True, capture_output=True, timeout=30)
            self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
            self.assertIn("ok", run.stdout)


if __name__ == "__main__":
    unittest.main()
