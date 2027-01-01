"""The packaged SVG GdkPixbuf loader must make the desktop's SVG icons loadable."""
import glob
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys
import tempfile
import unittest

TOP = Path(__file__).resolve().parents[2]
PACKAGES = TOP / "packages"
LOADER_DIR = PACKAGES / "librsvg"
ICONS = TOP / "src/shell/data/icons/hicolor/scalable/apps"
PROJECT_ICONS = sorted(ICONS.glob("*.svg"))

HARNESS = r"""
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdio.h>
#include <string.h>

static gboolean has_mime(GdkPixbufFormat *format, const char *wanted)
{
    gchar **types = gdk_pixbuf_format_get_mime_types(format);
    gboolean found = FALSE;
    for (gchar **type = types; *type; type++)
        if (strcmp(*type, wanted) == 0)
            found = TRUE;
    g_strfreev(types);
    return found;
}

static int visible_pixels(GdkPixbuf *pixbuf)
{
    int width = gdk_pixbuf_get_width(pixbuf);
    int height = gdk_pixbuf_get_height(pixbuf);
    int channels = gdk_pixbuf_get_n_channels(pixbuf);
    int stride = gdk_pixbuf_get_rowstride(pixbuf);
    const guchar *pixels = gdk_pixbuf_get_pixels(pixbuf);
    int visible = 0;
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++)
            if (pixels[y * stride + x * channels + 3] != 0)
                visible++;
    return visible;
}

/* Four solid white bars cover a quarter, half, three quarters and full opacity.
 * GdkPixbuf exposes straight RGB. Compositing should apply that coverage once. */
static int check_alpha_samples(const char *path, GdkPixbuf *pixbuf, const char *how)
{
    const int alpha[] = {64, 128, 191, 255};
    GdkPixbuf *black = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 48, 48);
    gdk_pixbuf_fill(black, 0x000000ff);
    gdk_pixbuf_composite(pixbuf, black, 0, 0, 48, 48, 0, 0, 1, 1,
                         GDK_INTERP_NEAREST, 255);
    int failures = 0;
    for (int i = 0; i < 4; i++) {
        int x = 12 * i + 6;
        const guchar *p = gdk_pixbuf_get_pixels(pixbuf)
            + 24 * gdk_pixbuf_get_rowstride(pixbuf) + x * 4;
        const guchar *rgb = gdk_pixbuf_get_pixels(black)
            + 24 * gdk_pixbuf_get_rowstride(black) + x * 3;
        if (p[0] != 255 || p[1] != 255 || p[2] != 255 || ABS(p[3] - alpha[i]) > 1 ||
            ABS(rgb[0] - alpha[i]) > 1 || ABS(rgb[1] - alpha[i]) > 1 ||
            ABS(rgb[2] - alpha[i]) > 1) {
            fprintf(stderr, "FAIL %s (%s): white at alpha %d: RGBA %u,%u,%u,%u; "
                    "over black %u,%u,%u\n", path, how, alpha[i], p[0], p[1], p[2],
                    p[3], rgb[0], rgb[1], rgb[2]);
            failures++;
        }
    }
    g_object_unref(black);
    return failures;
}

static int check_pixbuf(const char *path, GdkPixbuf *pixbuf, const char *how, gboolean samples)
{
    if (!pixbuf) {
        fprintf(stderr, "FAIL %s (%s): no pixbuf\n", path, how);
        return 1;
    }
    int failures = 0;
    if (gdk_pixbuf_get_width(pixbuf) != 48 || gdk_pixbuf_get_height(pixbuf) != 48) {
        fprintf(stderr, "FAIL %s (%s): size %dx%d\n", path, how,
                gdk_pixbuf_get_width(pixbuf), gdk_pixbuf_get_height(pixbuf));
        failures++;
    }
    if (!gdk_pixbuf_get_has_alpha(pixbuf) || gdk_pixbuf_get_n_channels(pixbuf) != 4) {
        fprintf(stderr, "FAIL %s (%s): no RGBA\n", path, how);
        return failures + 1;
    }
    if (visible_pixels(pixbuf) == 0) {
        fprintf(stderr, "FAIL %s (%s): transparent image\n", path, how);
        failures++;
    }
    if (samples && !failures)
        failures += check_alpha_samples(path, pixbuf, how);
    return failures;
}

static int check_icon(const char *path, gboolean samples)
{
    GError *error = NULL;
    int failures = 0;
    int width = -1, height = -1;
    GdkPixbufFormat *format = gdk_pixbuf_get_file_info(path, &width, &height);
    if (!format) {
        fprintf(stderr, "FAIL %s: not recognised as an image\n", path);
        return 1;
    }
    gchar *name = gdk_pixbuf_format_get_name(format);
    if (!name || strcmp(name, "svg") != 0 || width <= 0 || height <= 0 ||
        !gdk_pixbuf_format_is_scalable(format) ||
        !has_mime(format, "image/svg+xml") || !has_mime(format, "image/svg")) {
        fprintf(stderr, "FAIL %s: format=%s size=%dx%d mime/scalable missing\n",
                path, name ? name : "?", width, height);
        failures++;
    }
    g_free(name);

    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file_at_size(path, 48, 48, &error);
    if (!pixbuf) {
        fprintf(stderr, "FAIL %s: %s\n", path, error ? error->message : "load failed");
        g_clear_error(&error);
        return failures + 1;
    }
    failures += check_pixbuf(path, pixbuf, "file", samples);
    g_object_unref(pixbuf);

    gchar *data = NULL;
    gsize len = 0;
    if (!g_file_get_contents(path, &data, &len, &error)) {
        fprintf(stderr, "FAIL %s: %s\n", path, error ? error->message : "read failed");
        g_clear_error(&error);
        return failures + 1;
    }
    GdkPixbufLoader *loader = gdk_pixbuf_loader_new_with_type("svg", &error);
    if (!loader) {
        fprintf(stderr, "FAIL %s: %s\n", path, error ? error->message : "no svg loader");
        g_clear_error(&error);
        g_free(data);
        return failures + 1;
    }
    int before_stream = failures;
    gdk_pixbuf_loader_set_size(loader, 48, 48);
    for (gsize offset = 0; offset < len; offset += 17) {
        gsize chunk = MIN((gsize)17, len - offset);
        if (!gdk_pixbuf_loader_write(loader, (const guchar *)data + offset, chunk, &error)) {
            fprintf(stderr, "FAIL %s: write: %s\n", path, error ? error->message : "?");
            g_clear_error(&error);
            failures++;
            break;
        }
    }
    if (!gdk_pixbuf_loader_close(loader, &error)) {
        fprintf(stderr, "FAIL %s: close: %s\n", path, error ? error->message : "?");
        g_clear_error(&error);
        failures++;
    }
    GdkPixbuf *streamed = gdk_pixbuf_loader_get_pixbuf(loader);
    if (failures == before_stream)
        failures += check_pixbuf(path, streamed, "stream", samples);
    g_object_unref(loader);
    g_free(data);
    return failures;
}

int main(int argc, char **argv)
{
    int failures = 0;
    gboolean samples = argc > 1 && strcmp(argv[1], "--alpha-samples") == 0;
    int first = samples ? 2 : 1;
    for (int i = first; i < argc; i++)
        failures += check_icon(argv[i], samples);
    if (failures)
        return 1;
    printf("loaded %d SVG icons\n", argc - first);
    return 0;
}
"""

GTK_LOOKUP = r"""
import sys
import gi
gi.require_version("Gtk", "4.0")
from gi.repository import GdkPixbuf, Gtk
root, icon = sys.argv[1], sys.argv[2]
theme = Gtk.IconTheme.new()
theme.set_theme_name("hicolor")
theme.set_search_path([root])
assert theme.has_icon(icon), "icon theme did not find " + icon
info = theme.lookup_icon(icon, None, 48, 1, Gtk.TextDirection.NONE, Gtk.IconLookupFlags(0))
assert info is not None and info.get_icon_name() == icon, info and info.get_icon_name()
file = info.get_file()
assert file is not None, "GTK fell back to image-missing; does GdkPixbuf advertise image/svg?"
path = file.get_path()
assert path and path.endswith(".svg"), path
pixbuf = GdkPixbuf.Pixbuf.new_from_file_at_size(path, 48, 48)
stride = pixbuf.get_rowstride()
channels = pixbuf.get_n_channels()
pixels = pixbuf.get_pixels()
visible = sum(
    1 for y in range(pixbuf.get_height()) for x in range(pixbuf.get_width())
    if pixels[y * stride + x * channels + 3] != 0
)
assert pixbuf.get_width() == 48 and pixbuf.get_height() == 48 and visible > 0
print(path, visible)
"""


def shell_dependencies(path):
    text = re.sub(r"\\\n", " ", path.read_text())
    match = re.search(r"^depends=\((.*?)\)", text, re.M | re.S)
    return shlex.split(match.group(1)) if match else []


def find_query_loaders():
    found = shutil.which("gdk-pixbuf-query-loaders")
    if found:
        return found
    patterns = (
        "/usr/lib/*/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders",
        "/usr/lib/gdk-pixbuf-2.0/gdk-pixbuf-query-loaders",
        "/usr/libexec/gdk-pixbuf-query-loaders",
    )
    for pattern in patterns:
        matches = sorted(glob.glob(pattern))
        if matches:
            return matches[0]
    return None


class PackagedLoader(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cc = shutil.which("cc") or shutil.which("gcc")
        pkg_config = shutil.which("pkg-config")
        query = find_query_loaders()
        if not (cc and pkg_config and query):
            raise unittest.SkipTest("needs cc, pkg-config and gdk-pixbuf-query-loaders")
        if subprocess.run([pkg_config, "--exists", "gdk-pixbuf-2.0"]).returncode:
            raise unittest.SkipTest("needs the GdkPixbuf development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-svg-loader.")
        cls.root = Path(cls.tmp.name)
        cls.cflags = shlex.split(subprocess.check_output(
            [pkg_config, "--cflags", "gdk-pixbuf-2.0"], text=True))
        cls.libs = shlex.split(subprocess.check_output(
            [pkg_config, "--libs", "gdk-pixbuf-2.0"], text=True))
        cls.module = cls.root / "libpixbufloader-svg.so"
        subprocess.run(
            [cc, "-O2", "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared",
             "-Wl,-soname,libpixbufloader-svg.so", f"-I{LOADER_DIR}", *cls.cflags,
             str(LOADER_DIR / "loader.c"), "-o", str(cls.module), *cls.libs, "-lm"],
            check=True, timeout=60, capture_output=True, text=True)
        cls.cache = cls.root / "loaders.cache"
        result = subprocess.run([query, str(cls.module)], check=True, timeout=30,
                                capture_output=True, text=True)
        cls.cache.write_text(result.stdout)
        cls.harness = cls.root / "check-icons"
        source = cls.root / "check-icons.c"
        source.write_text(HARNESS)
        subprocess.run(
            [cc, "-O2", "-Wall", "-Wextra", "-Werror", "-o", str(cls.harness), str(source),
             *cls.cflags, *cls.libs],
            check=True, timeout=60, capture_output=True, text=True)
        cls.env = dict(os.environ, GDK_PIXBUF_MODULE_FILE=str(cls.cache))

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_loader_registers_svg_mime_types(self):
        cache = self.cache.read_text()
        self.assertIn(str(self.module), cache)
        self.assertRegex(cache, r'(?m)^"image/svg\+xml" ')
        # GTK 4's icon theme only uses SVG icons when "image/svg" is present.
        self.assertIn('"image/svg"', cache)
        self.assertRegex(cache, r'(?m)^"svg" ')

    def test_loader_loads_every_project_icon(self):
        self.assertGreaterEqual(len(PROJECT_ICONS), 14)
        result = subprocess.run([str(self.harness), *map(str, PROJECT_ICONS)],
                                env=self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(f"loaded {len(PROJECT_ICONS)} SVG icons", result.stdout)

    def test_translucent_colors_composite_once(self):
        path = self.root / "opacity.svg"
        bars = "".join(
            f'<rect x="{12 * i}" width="12" height="48" fill="#ffffff" fill-opacity="{opacity}"/>'
            for i, opacity in enumerate(("0.25", "0.5", "0.75", "1")))
        path.write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="48" height="48">{bars}</svg>')
        result = subprocess.run([str(self.harness), "--alpha-samples", str(path)],
                                env=self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    def test_gtk_icon_theme_resolves_project_icon(self):
        probe = subprocess.run(
            [sys.executable, "-c",
             "import gi; gi.require_version('Gtk', '4.0'); from gi.repository import Gtk"],
            capture_output=True, text=True, timeout=20)
        if probe.returncode:
            self.skipTest("needs GTK 4 introspection files")
        root = self.root / "icons"
        apps = root / "hicolor/scalable/apps"
        apps.mkdir(parents=True)
        shutil.copyfile(ICONS / "org.andesite.Files.svg", apps / "org.andesite.Files.svg")
        (root / "hicolor/index.theme").write_text(
            "[Icon Theme]\nName=Hicolor\nComment=Test\nDirectories=scalable/apps\n"
            "[scalable/apps]\nSize=128\nType=Scalable\nMinSize=8\nMaxSize=512\n")
        result = subprocess.run(
            [sys.executable, "-c", GTK_LOOKUP, str(root), "org.andesite.Files"],
            env=self.env, capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("org.andesite.Files.svg", result.stdout)


class Recipe(unittest.TestCase):
    def test_loader_recipe_builds_gdk_pixbuf_module(self):
        recipe = (LOADER_DIR / "recipe.sh").read_text()
        self.assertRegex(recipe, r"(?m)^name=librsvg$")
        self.assertIn("libpixbufloader-svg.so", recipe)
        self.assertIn("usr/lib/gdk-pixbuf-2.0/2.10.0/loaders", recipe)
        self.assertRegex(recipe, r"pkg-config .*gdk-pixbuf-2\.0")
        loader = (LOADER_DIR / "loader.c").read_text()
        self.assertIn('"image/svg+xml"', loader)
        self.assertIn('"image/svg"', loader)
        self.assertIn("GDK_PIXBUF_FORMAT_SCALABLE", loader)
        for name in ("nanosvg.h", "nanosvgrast.h", "nanosvg-LICENSE.txt"):
            self.assertTrue((LOADER_DIR / name).is_file(), name)

    def test_icon_theme_and_desktop_depend_on_loader(self):
        self.assertIn("librsvg", shell_dependencies(PACKAGES / "adwaita-icon-theme/recipe.sh"))
        self.assertIn("librsvg", shell_dependencies(PACKAGES / "andesite-shell/recipe.sh"))


if __name__ == "__main__":
    unittest.main()
