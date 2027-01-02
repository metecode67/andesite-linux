"""Compile libandesite's app.c against small Adwaita/init stubs and check startup."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
LIB = TOP / "src/shell/lib"
SCHEMA = TOP / "src/shell/data/org.andesite.desktop.gschema.xml"

ADWAITA_H = """#pragma once
#include <gio/gio.h>
typedef struct _AdwApplication AdwApplication;
typedef struct _GtkWidget GtkWidget;
AdwApplication *adw_application_new(const char *id, GApplicationFlags flags);
"""

HARNESS = r"""
#include <stdio.h>
#include <string.h>
#include "private.h"

struct _AdwApplication {
    GObject parent_instance;
};
typedef struct {
    GObjectClass parent_class;
} AdwApplicationClass;

G_DEFINE_TYPE(AdwApplication, adw_application, G_TYPE_OBJECT)

static char last_id[128];
static GApplicationFlags last_flags;
static unsigned init_calls;

static void adw_application_class_init(AdwApplicationClass *klass)
{
    g_signal_new("startup", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                 G_TYPE_NONE, 0);
}

static void adw_application_init(AdwApplication *self) { (void)self; }

AdwApplication *adw_application_new(const char *id, GApplicationFlags flags)
{
    g_strlcpy(last_id, id, sizeof last_id);
    last_flags = flags;
    return (AdwApplication *)g_object_new(adw_application_get_type(), NULL);
}

void andesite_init(void) { init_calls++; }

static const char *backend(void)
{
    const char *value = g_getenv("GSETTINGS_BACKEND");
    return value ? value : "<unset>";
}

int main(int argc, char **argv)
{
    if (argc != 2)
        return 2;
    if (!strcmp(argv[1], "application")) {
        AdwApplication *app = andesite_application_new("org.andesite.TestApp", G_APPLICATION_NON_UNIQUE);
        printf("backend=%s\n", backend());
        printf("id=%s\n", last_id);
        printf("flags_ok=%d\n", last_flags == G_APPLICATION_NON_UNIQUE);
        printf("init_before=%u\n", init_calls);
        g_signal_emit_by_name((gpointer)app, "startup");
        printf("init_after=%u\n", init_calls);
        g_object_unref(app);
        return 0;
    }
    if (!strcmp(argv[1], "early-init")) {
        andesite_early_init();
        printf("backend=%s\n", backend());
        return 0;
    }
    if (!strcmp(argv[1], "settings")) {
        GSettings *first = andesite_settings(), *second = andesite_settings();
        g_autofree char *accent = g_settings_get_string(first, "accent");
        printf("is_settings=%d\n", G_IS_SETTINGS(first));
        printf("same=%d\n", first == second);
        printf("accent=%s\n", accent);
        return 0;
    }
    return 2;
}
"""


class LibandesiteApp(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-libapp.")
        cls.root = Path(cls.tmp.name)
        (cls.root / "adwaita.h").write_text(ADWAITA_H)
        harness = cls.root / "harness.c"
        harness.write_text(HARNESS)
        cls.binary = cls.root / "libapp-harness"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-I", str(cls.root), "-I", str(LIB),
             str(LIB / "app.c"), str(harness), "-o", str(cls.binary), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode:
            raise AssertionError("cannot compile libandesite app harness:\n" + result.stderr)

        cls.schemas = cls.root / "schemas"
        cls.schemas.mkdir()
        shutil.copyfile(SCHEMA, cls.schemas / SCHEMA.name)
        compiler = shutil.which("glib-compile-schemas")
        if compiler:
            subprocess.run([compiler, "--strict", str(cls.schemas)], check=True, timeout=30)
        cls.schema_available = compiler is not None
        cls.env = dict(os.environ,
                       GSETTINGS_SCHEMA_DIR=str(cls.schemas),
                       XDG_CONFIG_HOME=str(cls.root / "config"))
        cls.env.pop("GSETTINGS_BACKEND", None)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_harness(self, *args, **env):
        run_env = dict(self.env, **env)
        result = subprocess.run([str(self.binary), *args], env=run_env,
                                text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return dict(line.split("=", 1) for line in result.stdout.splitlines() if "=" in line)

    def test_application_uses_keyfile_backend_and_runs_startup_init_once(self):
        out = self.run_harness("application")
        self.assertEqual(out["backend"], "keyfile")
        self.assertEqual(out["id"], "org.andesite.TestApp")
        self.assertEqual(out["flags_ok"], "1")
        self.assertEqual(out["init_before"], "0")
        self.assertEqual(out["init_after"], "1")

    def test_explicit_settings_backend_is_not_overridden(self):
        out = self.run_harness("application", GSETTINGS_BACKEND="memory")
        self.assertEqual(out["backend"], "memory")
        self.assertEqual(out["init_before"], "0")
        self.assertEqual(out["init_after"], "1")

        out = self.run_harness("early-init", GSETTINGS_BACKEND="memory")
        self.assertEqual(out["backend"], "memory")

    def test_early_init_defaults_to_keyfile(self):
        out = self.run_harness("early-init")
        self.assertEqual(out["backend"], "keyfile")

    def test_repeated_settings_returns_the_same_object(self):
        if not self.schema_available:
            self.skipTest("needs glib-compile-schemas")
        out = self.run_harness("settings", GSETTINGS_BACKEND="memory")
        self.assertEqual(out["is_settings"], "1")
        self.assertEqual(out["same"], "1")
        self.assertEqual(out["accent"], "ember")


if __name__ == "__main__":
    unittest.main()
