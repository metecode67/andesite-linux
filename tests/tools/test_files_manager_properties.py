"""Exercise FileManager1.ShowItemProperties dispatch in Files' main.c with stubs."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
MAIN = TOP / "src/shell/files/main.c"

ANDESITE_H = r"""
#pragma once
#include <gio/gio.h>
typedef GApplication AdwApplication;
typedef GApplication GtkApplication;
typedef struct _GtkWindow GtkWindow;
typedef struct _GtkWidget GtkWidget;
typedef struct _GtkCssProvider { GObject parent; } GtkCssProvider;
typedef struct _GdkDisplay GdkDisplay;
#define GTK_APPLICATION(x) ((GtkApplication *)(x))
#define GTK_WINDOW(x) ((GtkWindow *)(x))
#define GTK_WIDGET(x) ((GtkWidget *)(x))
#define GTK_STYLE_PROVIDER(x) ((gpointer)(x))
#define GTK_STYLE_PROVIDER_PRIORITY_APPLICATION 600
#define G_APPLICATION_HANDLES_OPEN G_APPLICATION_HANDLES_OPEN
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkCssProvider, g_object_unref)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(AdwApplication, g_object_unref)
void andesite_early_init(void);
AdwApplication *andesite_application_new(const char *id, GApplicationFlags flags);
void andesite_toast(GtkWidget *widget, const char *format, ...);
void gtk_window_present(GtkWindow *w);
void gtk_application_set_accels_for_action(GtkApplication *app, const char *action, const char * const *accels);
GtkCssProvider *gtk_css_provider_new(void);
void gtk_css_provider_load_from_string(GtkCssProvider *provider, const char *css);
GdkDisplay *gdk_display_get_default(void);
void gtk_style_context_add_provider_for_display(GdkDisplay *display, gpointer provider, guint priority);
"""

VIEW_H = r"""
#pragma once
#define FILES_TRASH "trash:"
"""

WINDOW_H = r"""
#pragma once
typedef struct _FilesWindow FilesWindow;
FilesWindow *files_window_new(GtkApplication *app);
void files_window_open(FilesWindow *w, const char *location, const char *select);
"""

PROPERTIES_H = r"""
#pragma once
typedef struct _GtkWidget GtkWidget;
void files_properties(GtkWidget *parent, const char *const *paths);
"""

HARNESS = r"""
#include <gio/gio.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "andesite.h"
#include "window.h"
#include "properties.h"
#define g_dbus_method_invocation_return_value(inv, val) ((void)(inv), (void)(val))
#define main files_app_unused_main
#include "main.c"
#undef main

static int windows, opens, presents, props;
static char *last_location, *last_select;
static char **last_props;
static guint last_nprops;

FilesWindow *files_window_new(GtkApplication *app) { (void)app; windows++; return (FilesWindow *)g_new0(char, 1); }
void files_window_open(FilesWindow *w, const char *location, const char *select)
{
    (void)w; opens++; g_free(last_location); g_free(last_select);
    last_location = g_strdup(location); last_select = g_strdup(select);
}
void gtk_window_present(GtkWindow *w) { (void)w; presents++; }
void files_properties(GtkWidget *parent, const char *const *paths)
{
    (void)parent; props++;
    g_strfreev(last_props); last_props = g_strdupv((char **)paths);
    last_nprops = g_strv_length(last_props);
}
void andesite_toast(GtkWidget *w, const char *fmt, ...) { (void)w; (void)fmt; }
void andesite_early_init(void) {}
AdwApplication *andesite_application_new(const char *id, GApplicationFlags flags) { (void)id; (void)flags; return NULL; }

static void reset(void)
{
    windows = opens = presents = props = 0; last_nprops = 0;
    g_clear_pointer(&last_location, g_free); g_clear_pointer(&last_select, g_free);
    g_strfreev(last_props); last_props = NULL;
}

static GVariant *make_params(const char *const *uris)
{
    GVariantBuilder b;
    g_variant_builder_init(&b, G_VARIANT_TYPE("(ass)"));
    g_variant_builder_add(&b, "^as", uris);
    g_variant_builder_add(&b, "s", "");
    return g_variant_ref_sink(g_variant_builder_end(&b));
}

int main(int argc, char **argv)
{
    if (argc != 2) return 2;
    g_autofree char *dir = g_build_filename(argv[1], "one", NULL);
    g_autofree char *dir2 = g_build_filename(argv[1], "two", NULL);
    g_mkdir_with_parents(dir, 0700); g_mkdir_with_parents(dir2, 0700);
    g_autofree char *a = g_build_filename(dir, "a.txt", NULL);
    g_autofree char *b = g_build_filename(dir, "b.txt", NULL);
    g_autofree char *c = g_build_filename(dir2, "c.txt", NULL);
    g_file_set_contents(a, "a", 1, NULL); g_file_set_contents(b, "b", 1, NULL); g_file_set_contents(c, "c", 1, NULL);
    g_autofree char *ua = g_filename_to_uri(a, NULL, NULL), *ub = g_filename_to_uri(b, NULL, NULL), *uc = g_filename_to_uri(c, NULL, NULL);

    const char *uris1[] = {ua, ub, NULL};
    GVariant *params = make_params(uris1);
    reset(); on_manager_call(NULL, NULL, NULL, NULL, "ShowItemProperties", params, NULL, (gpointer)1);
    g_variant_unref(params);
    if (windows != 1 || opens != 1 || presents != 1 || props != 1 || last_nprops != 2) {
        fprintf(stderr, "properties same dir: w=%d o=%d p=%d props=%d n=%u\n", windows, opens, presents, props, last_nprops); return 10;
    }
    if (!last_props || strcmp(last_props[0], a) || strcmp(last_props[1], b)) { fprintf(stderr, "paths wrong\n"); return 11; }
    if (g_strcmp0(last_location, dir) || g_strcmp0(last_select, a)) { fprintf(stderr, "location/select wrong: %s %s\n", last_location, last_select); return 12; }

    const char *uris2[] = {ua, uc, NULL};
    params = make_params(uris2);
    reset(); on_manager_call(NULL, NULL, NULL, NULL, "ShowItemProperties", params, NULL, (gpointer)1);
    g_variant_unref(params);
    if (windows != 2 || opens != 2 || presents != 2 || props != 2 || last_nprops != 1) {
        fprintf(stderr, "properties two dirs wrong: w=%d props=%d n=%u\n", windows, props, last_nprops); return 13;
    }

    const char *uris3[] = {ua, ub, NULL};
    params = make_params(uris3);
    reset(); on_manager_call(NULL, NULL, NULL, NULL, "ShowItems", params, NULL, (gpointer)1);
    g_variant_unref(params);
    if (windows != 1 || opens != 1 || presents != 1 || props != 0) { fprintf(stderr, "showitems wrong\n"); return 14; }

    puts("ok");
    return 0;
}
"""


class FilesManagerProperties(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-files-manager.")
        root = Path(cls.tmp.name)
        shutil.copy2(MAIN, root / "main.c")
        (root / "andesite.h").write_text(ANDESITE_H)
        (root / "view.h").write_text(VIEW_H)
        (root / "window.h").write_text(WINDOW_H)
        (root / "properties.h").write_text(PROPERTIES_H)
        harness = root / "harness.c"
        harness.write_text(HARNESS)
        cls.binary = root / "harness"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-std=gnu11", "-D_GNU_SOURCE", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-I" + str(root), "-ffunction-sections", "-fdata-sections", "-Wl,--gc-sections",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the FileManager1 harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_show_item_properties_opens_window_and_dialog(self):
        result = subprocess.run([str(self.binary), self.tmp.name], text=True, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertEqual(result.stdout.strip(), "ok")


if __name__ == "__main__":
    unittest.main()
