"""Compile the greeter resource bundle and check its paths, header and CSS."""
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
GREETER = TOP / "src/shell/greeter"
XML = GREETER / "greeter.gresource.xml"
CSS = GREETER / "greeter.css"
MAIN = GREETER / "main.c"
PREFIX = "/org/andesite/greeter"
RESOURCE_PATH = f"{PREFIX}/greeter.css"

# Classes added by main.c that must have a rule in greeter.css.  numeric and
# suggested-action are libadwaita built-in classes and need no local rule.
REQUIRED_CLASSES = {
    ".greeter": (None, frozenset({"greeter"})),
    ".shade": (None, frozenset({"shade"})),
    ".greeter-clock": (None, frozenset({"greeter-clock"})),
    ".greeter-date": (None, frozenset({"greeter-date"})),
    ".greeter-name": (None, frozenset({"greeter-name"})),
    ".greeter-hint": (None, frozenset({"greeter-hint"})),
    ".greeter-error": (None, frozenset({"greeter-error"})),
    "entry.password": ("entry", frozenset({"password"})),
    "entry.login-name": ("entry", frozenset({"login-name"})),
    "button.go": ("button", frozenset({"go"})),
    ".bar": (None, frozenset({"bar"})),
    "button.person": ("button", frozenset({"person"})),
    ".selected": (None, frozenset({"selected"})),
}


def parse_stylesheet(path):
    """Check the sheet's basic syntax and return its normalized selectors."""
    text = path.read_text(encoding="utf-8")
    if text.count("/*") != text.count("*/"):
        raise AssertionError(f"{path.name}: unbalanced comment")
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)

    selectors = []
    position = 0
    for match in re.finditer(r"([^{}]+)\{([^{}]*)\}", text):
        gap = text[position:match.start()]
        if gap.strip():
            raise AssertionError(f"{path.name}: unexpected CSS text {gap!r}")
        position = match.end()

        selector_text = match.group(1).strip()
        if not selector_text:
            raise AssertionError(f"{path.name}: rule with no selector")
        for selector in selector_text.split(","):
            normalized = re.sub(r"\s+", " ", selector.strip())
            if (not normalized or normalized.startswith((">", "+", "~"))
                    or normalized.endswith((">", "+", "~"))):
                raise AssertionError(f"{path.name}: malformed selector {selector!r}")
            selectors.append(normalized)

        declarations = [item.strip() for item in match.group(2).split(";") if item.strip()]
        if not declarations:
            raise AssertionError(f"{path.name}: rule with no declarations")
        for declaration in declarations:
            prop, sep, value = declaration.partition(":")
            if (not sep or not re.fullmatch(r"-?[A-Za-z][A-Za-z0-9-]*", prop.strip())
                    or not value.strip()):
                raise AssertionError(f"{path.name}: malformed declaration {declaration!r}")

    if text[position:].strip():
        raise AssertionError(f"{path.name}: unexpected trailing CSS text {text[position:]!r}")
    if text.count("{") != text.count("}"):
        raise AssertionError(f"{path.name}: unbalanced braces")
    return selectors


def compound_selectors(selectors):
    """Return (element, classes) for every compound selector in the sheet."""
    result = []
    for selector in selectors:
        spaced = re.sub(r"\s*([>+~])\s*", r" \1 ", selector)
        for compound in spaced.split():
            if compound in (">", "+", "~"):
                continue
            element = re.match(r"^([A-Za-z][A-Za-z0-9_-]*)?", compound).group(1) or None
            classes = frozenset(re.findall(r"\.([A-Za-z_][A-Za-z0-9_-]*)", compound))
            result.append((element, classes))
    return result


class GreeterResources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("glib-compile-resources") and shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs glib-compile-resources, cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-greeter-resources.")
        root = Path(cls.tmp.name)
        generated = root / "greeter-resources.c"
        subprocess.run(
            ["glib-compile-resources", "--sourcedir", str(GREETER), "--generate-source",
             "--c-name=greeter", "--target", str(generated), str(XML)],
            check=True, text=True, capture_output=True, timeout=30,
        )
        harness = root / "lookup.c"
        harness.write_text(r"""
#include <stdio.h>
#include "resources.h"
int main(void)
{
    GResource *resource = greeter_get_resource();
    if (!resource)
        return 2;
    g_resources_register(resource);
    GError *error = NULL;
    GBytes *bytes = g_resources_lookup_data("%s", G_RESOURCE_LOOKUP_FLAGS_NONE, &error);
    if (!bytes) {
        g_printerr("%%s\n", error ? error->message : "missing resource");
        return 3;
    }
    gsize len = 0;
    const char *data = g_bytes_get_data(bytes, &len);
    if (fwrite(data, 1, len, stdout) != len)
        return 4;
    g_bytes_unref(bytes);
    return 0;
}
""" % RESOURCE_PATH)
        cls.binary = root / "lookup"
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-I", str(GREETER), "-include", "resources.h",
             "-o", str(cls.binary), str(harness), str(generated), *flags],
            text=True, capture_output=True, timeout=30,
        )
        if result.returncode != 0:
            raise AssertionError("cannot compile the greeter resource fixture:\n" + result.stderr)

        cls.gtk_binary = None
        if subprocess.run(["pkg-config", "--exists", "gtk4"]).returncode == 0:
            gtk_harness = root / "parse-css.c"
            gtk_harness.write_text(r"""
#include <gtk/gtk.h>
#include <stdio.h>
static int errors;
static void on_parse_error(GtkCssProvider *provider, GtkCssSection *section,
                           const GError *error, gpointer data)
{
    (void)provider;
    (void)section;
    (void)data;
    fprintf(stderr, "%s\n", error->message);
    errors++;
}
int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    g_autofree char *css = NULL;
    if (!g_file_get_contents(argv[1], &css, NULL, NULL))
        return 3;
    g_autoptr(GtkCssProvider) provider = gtk_css_provider_new();
    g_signal_connect(provider, "parsing-error", G_CALLBACK(on_parse_error), NULL);
    gtk_css_provider_load_from_string(provider, css);
    return errors ? 1 : 0;
}
""")
            gtk_binary = root / "parse-css"
            gtk_flags = shlex.split(subprocess.check_output(
                ["pkg-config", "--cflags", "--libs", "gtk4"], text=True))
            result = subprocess.run(
                ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Werror",
                 "-o", str(gtk_binary), str(gtk_harness), *gtk_flags],
                text=True, capture_output=True, timeout=30,
            )
            if result.returncode != 0:
                raise AssertionError("cannot compile the GTK CSS fixture:\n" + result.stderr)
            cls.gtk_binary = gtk_binary

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_gresource_path_and_real_header(self):
        root = ET.parse(XML).getroot()
        self.assertEqual(root.tag, "gresources")
        resources = root.findall("gresource")
        self.assertEqual(len(resources), 1)
        resource = resources[0]
        self.assertEqual(resource.get("prefix"), PREFIX)
        self.assertEqual({item.text for item in resource.findall("file")}, {"greeter.css"})

        source = MAIN.read_text()
        self.assertIn(f'"{RESOURCE_PATH}"', source)
        self.assertIn("greeter_get_resource()", source)
        # The harness includes resources.h; compiling the generated resource
        # with -include resources.h also catches a mismatched prototype.
        result = subprocess.run([str(self.binary)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, CSS.read_text())

    def test_stylesheet_parses_and_defines_required_classes(self):
        selectors = parse_stylesheet(CSS)
        compounds = compound_selectors(selectors)
        for required, (element, classes) in REQUIRED_CLASSES.items():
            self.assertTrue(
                any((element is None or found_element == element) and classes <= found_classes
                    for found_element, found_classes in compounds),
                f"greeter.css does not define {required}",
            )

    def test_stylesheet_parses_with_gtk(self):
        if self.gtk_binary is None:
            self.skipTest("needs the GTK 4 development files")
        result = subprocess.run([str(self.gtk_binary), str(CSS)],
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)


if __name__ == "__main__":
    unittest.main()
