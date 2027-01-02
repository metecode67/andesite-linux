"""Compile libandesite's style resource and check its CSS and lookup paths."""
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
STYLE = TOP / "src/shell/data/style"
XML = STYLE / "andesite.gresource.xml"
STYLE_CSS = STYLE / "style.css"
DOCK_CSS = STYLE / "dock.css"
STYLE_C = TOP / "src/shell/lib/style.c"
PREFIX = "/org/andesite/style"

# Rules other programs and Settings rely on. Extra rules are allowed.
SHARED_RULES = {
    ".andesite-tile",
    ".andesite-hero",
    ".andesite-lead",
    "button.accent-swatch",
    "button.accent-swatch.selected",
    ".andesite-preview",
    ".andesite-preview.selected",
}
DOCK_RULES = {
    "windowcontrols",
    "windowcontrols > button",
    "windowcontrols > button > image",
    "windowcontrols > button:hover > image",
    "windowcontrols > button:active > image",
    "windowcontrols.start:not(.empty)",
    "windowcontrols > button.close > image",
    "windowcontrols > button.close:hover > image",
    "windowcontrols > button.minimize > image",
    "windowcontrols > button.minimize:hover > image",
    "windowcontrols > button.maximize > image",
    "windowcontrols > button.maximize:hover > image",
    "windowcontrols:hover > button > image",
    "windowcontrols > button:focus-visible > image",
    "windowcontrols > button:active > image",
    "windowcontrols > button:backdrop > image",
    "windowcontrols:hover > button.close:backdrop > image",
    "windowcontrols:hover > button.minimize:backdrop > image",
    "windowcontrols:hover > button.maximize:backdrop > image",
}


def css_selectors(path):
    """Return normalized selectors after checking the stylesheet's basic syntax."""
    text = path.read_text(encoding="utf-8")
    if text.count("/*") != text.count("*/"):
        raise AssertionError(f"{path.name}: unbalanced comment")
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)

    selectors = []
    position = 0
    for match in re.finditer(r"([^{}]+)\{([^{}]*)\}", text):
        if text[position:match.start()].strip():
            raise AssertionError(f"{path.name}: unexpected CSS text {text[position:match.start()]!r}")
        position = match.end()
        declarations = [item.strip() for item in match.group(2).split(";") if item.strip()]
        if not declarations:
            raise AssertionError(f"{path.name}: rule with no declarations")
        for declaration in declarations:
            prop, sep, value = declaration.partition(":")
            if not sep or not prop.strip() or not value.strip():
                raise AssertionError(f"{path.name}: malformed declaration {declaration!r}")
        rule = [re.sub(r"\s+", " ", item.strip()) for item in match.group(1).split(",") if item.strip()]
        if not rule:
            raise AssertionError(f"{path.name}: rule with no selector")
        selectors.extend(rule)
    if text[position:].strip():
        raise AssertionError(f"{path.name}: unexpected trailing CSS text {text[position:]!r}")
    if text.count("{") != text.count("}"):
        raise AssertionError(f"{path.name}: unbalanced braces")
    return set(selectors)


class StyleResources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("glib-compile-resources") and shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs glib-compile-resources, cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-style-resources.")
        root = Path(cls.tmp.name)
        generated = root / "style-resources.c"
        subprocess.run(
            ["glib-compile-resources", "--sourcedir", str(STYLE), "--generate-source",
             "--c-name=andesite", "--target", str(generated), str(XML)],
            check=True, text=True, capture_output=True, timeout=30,
        )
        harness = root / "lookup.c"
        harness.write_text(r"""
#include <gio/gio.h>
#include <stdio.h>
GResource *andesite_get_resource(void);
int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    GResource *resource = andesite_get_resource();
    if (!resource)
        return 3;
    g_resources_register(resource);
    GError *error = NULL;
    GBytes *bytes = g_resources_lookup_data(argv[1], G_RESOURCE_LOOKUP_FLAGS_NONE, &error);
    if (!bytes) {
        g_printerr("%s\n", error ? error->message : "missing resource");
        return 4;
    }
    gsize len = 0;
    const char *data = g_bytes_get_data(bytes, &len);
    if (fwrite(data, 1, len, stdout) != len)
        return 5;
    g_bytes_unref(bytes);
    return 0;
}
""")
        cls.binary = root / "lookup"
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
             "-o", str(cls.binary), str(harness), str(generated), *flags],
            text=True, capture_output=True, timeout=30,
        )
        if result.returncode != 0:
            raise AssertionError("cannot compile the style resource fixture:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_resource_paths_and_style_lookup_paths(self):
        root = ET.parse(XML).getroot()
        resources = root.findall("gresource")
        self.assertEqual(len(resources), 1)
        resource = resources[0]
        self.assertEqual(resource.get("prefix"), PREFIX)
        self.assertEqual({item.text for item in resource.findall("file")}, {"style.css", "dock.css"})

        source = STYLE_C.read_text(encoding="utf-8")
        for name in ("style.css", "dock.css"):
            lookup = f"{PREFIX}/{name}"
            self.assertRegex(
                source,
                r'gtk_css_provider_load_from_resource\(\s*[^,]+,\s*"' + re.escape(lookup) + r'"\s*\)',
                f"style.c does not load {lookup}",
            )
            result = subprocess.run(
                [str(self.binary), lookup], capture_output=True, timeout=10,
            )
            self.assertEqual(result.returncode, 0, result.stderr.decode(errors="replace"))
            self.assertEqual(result.stdout, (STYLE / name).read_bytes())

    def test_stylesheets_parse_and_define_expected_rules(self):
        shared = css_selectors(STYLE_CSS)
        dock = css_selectors(DOCK_CSS)
        self.assertLessEqual(SHARED_RULES, shared,
                             f"missing shared rules: {sorted(SHARED_RULES - shared)}")
        self.assertLessEqual(DOCK_RULES, dock,
                             f"missing dock rules: {sorted(DOCK_RULES - dock)}")
        self.assertIn("outline: 3px solid @accent_bg_color", STYLE_CSS.read_text())
        for name in ("close", "minimize", "maximize"):
            self.assertTrue(any(f"button.{name}" in selector for selector in dock),
                            f"dock.css has no {name} button rule")


if __name__ == "__main__":
    unittest.main()
