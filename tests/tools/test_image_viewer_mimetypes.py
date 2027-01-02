"""Image Viewer must advertise only image types the packaged loaders can decode."""
import configparser
from pathlib import Path
import re
import shlex
import unittest


TOP = Path(__file__).resolve().parents[2]
DESKTOP = TOP / "src/shell/apps/org.andesite.ImageViewer.desktop"
SOURCE = TOP / "src/shell/apps/viewer.c"
PACKAGES = TOP / "packages"

# MIME types registered by the built-in loaders in gdk-pixbuf 2.44.
BUILTIN_MIME = {
    "png": {"image/png"},
    "jpeg": {"image/jpeg"},
    "tiff": {"image/tiff"},
    "gif": {"image/gif"},
    "ani": {"application/x-navi-animation"},
    "bmp": {"image/bmp", "image/x-bmp"},
    "icns": {"image/x-icns"},
    "ico": {"image/x-icon"},
    "pnm": {"image/x-portable-anymap", "image/x-portable-bitmap", "image/x-portable-graymap",
            "image/x-portable-pixmap"},
    "qtif": {"image/x-quicktime"},
    "tga": {"image/x-tga"},
    "xbm": {"image/x-xbitmap"},
    "xpm": {"image/x-xpixmap"},
}
OTHERS = {"bmp", "icns", "ico", "pnm", "qtif", "tga", "xbm", "xpm"}
ICO_ALIAS = "image/vnd.microsoft.icon"


def meson_options(recipe):
    text = recipe.read_text().replace("\\\n", " ")
    return dict(re.findall(r"-D([A-Za-z0-9_-]+)=([^\s\\]+)", text))


def gdk_pixbuf_mime_types():
    options = meson_options(PACKAGES / "gdk-pixbuf/recipe.sh")
    if options.get("glycin") != "disabled":
        raise AssertionError("update this test for the enabled glycin loader")
    builtin = options.get("builtin_loaders", "")
    enabled = set(BUILTIN_MIME) if builtin == "all" else set(filter(None, builtin.split(",")))
    if options.get("png") == "disabled":
        enabled.discard("png")
    if options.get("jpeg") == "disabled":
        enabled.discard("jpeg")
    if options.get("tiff") == "disabled":
        enabled.discard("tiff")
    if options.get("gif") == "disabled":
        enabled -= {"gif", "ani"}
    if options.get("others") == "disabled":
        enabled -= OTHERS
    mime_types = set()
    for loader in enabled:
        mime_types |= BUILTIN_MIME.get(loader, set())
    if "ico" in enabled:
        # GIO reports .ico files as image/vnd.microsoft.icon; the ico loader decodes them.
        mime_types.add(ICO_ALIAS)
    return mime_types


def packaged_loader_mime_types():
    supported = gdk_pixbuf_mime_types()
    if (PACKAGES / "webp-pixbuf-loader/recipe.sh").is_file():
        supported.add("image/webp")
    avif = PACKAGES / "libavif/recipe.sh"
    if avif.is_file():
        options = dict(re.findall(r"-D([A-Za-z0-9_]+)=([^\s\\]+)", avif.read_text().replace("\\\n", " ")))
        if options.get("AVIF_BUILD_GDK_PIXBUF", "").upper() in {"ON", "TRUE", "1"}:
            supported.add("image/avif")
    # A small standalone loader may install libpixbufloader-<format>.so.
    for recipe in PACKAGES.glob("*/recipe.sh"):
        text = recipe.read_text()
        for name, mime in (("svg", "image/svg+xml"), ("avif", "image/avif"),
                           ("heif", "image/heif"), ("jxl", "image/jxl")):
            if re.search(rf"libpixbufloader-?{name}\b", text, re.I):
                supported.add(mime)
    return supported


class ImageViewerMimeTypes(unittest.TestCase):
    def test_desktop_entry_only_advertises_decodable_formats(self):
        desktop = configparser.ConfigParser(interpolation=None)
        desktop.read(DESKTOP)
        entry = desktop["Desktop Entry"]
        advertised = {item for item in entry["MimeType"].strip(";").split(";") if item}
        supported = packaged_loader_mime_types()
        unsupported = advertised - supported
        self.assertFalse(unsupported,
                         f"Image Viewer advertises formats the packaged loaders cannot decode: {sorted(unsupported)}")
        required = packaged_loader_mime_types()
        self.assertTrue(required <= advertised,
                        f"Image Viewer no longer advertises decodable formats: {sorted(required - advertised)}")
        self.assertIn(ICO_ALIAS, supported)

    def test_desktop_entry_uses_executable_wm_class(self):
        desktop = configparser.ConfigParser(interpolation=None)
        desktop.read(DESKTOP)
        entry = desktop["Desktop Entry"]
        self.assertEqual(entry["StartupNotify"], "true")
        tokens = shlex.split(entry["Exec"])
        self.assertTrue(tokens)
        self.assertEqual(entry.get("StartupWMClass"), Path(tokens[0]).name,
                         "StartupWMClass must match the X11 WM_CLASS of the executable")
        self.assertIsNone(re.search(r"\bg_set_prgname\s*\(", SOURCE.read_text(encoding="utf-8")),
                          "a g_set_prgname override would change WM_CLASS")


if __name__ == "__main__":
    unittest.main()
