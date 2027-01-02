"""Compile the greeter resource bundle and check the CSS lookup path main.c uses."""
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
GREETER = TOP / "src/shell/greeter"
XML = GREETER / "greeter.gresource.xml"
CSS = GREETER / "greeter.css"
RESOURCE_PATH = "/org/andesite/greeter/greeter.css"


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
#include <gio/gio.h>
#include <stdio.h>
GResource *greeter_get_resource(void);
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
            ["cc", "-std=gnu11", "-Wall", "-Wextra", "-Wno-unused-parameter",
             "-o", str(cls.binary), str(harness), str(generated), *flags],
            text=True, capture_output=True, timeout=30,
        )
        if result.returncode != 0:
            raise AssertionError("cannot compile the greeter resource fixture:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_css_resource_matches_main_lookup_path(self):
        main = (GREETER / "main.c").read_text()
        self.assertIn(f'"{RESOURCE_PATH}"', main)
        self.assertIn("greeter_get_resource()", main)
        result = subprocess.run([str(self.binary)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, CSS.read_text())


if __name__ == "__main__":
    unittest.main()
