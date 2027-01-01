"""Exercise Settings' Default apps union and MIME association choices in GIO."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-apps.c"

# Minimal Adwaita/GTK recorders around the real Default apps section of
# page-apps.c, so the test only needs GIO and can run in the checks job.
STUBS = r"""
#include <gio/gdesktopappinfo.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GTK_INVALID_LIST_POSITION ((guint)-1)

typedef struct _Row Row;
typedef struct { GObjectClass parent_class; } RowClass;
typedef Row GtkWidget;
typedef Row AdwComboRow;
typedef Row AdwPreferencesPage;
typedef Row AdwPreferencesGroup;
typedef Row AdwPreferencesRow;
typedef Row AdwActionRow;

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define ADW_COMBO_ROW(w) ((AdwComboRow *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))

struct _Row {
    GObject parent;
    const char *title;
    GListModel *model;
    guint selected;
    GCallback changed;
    gpointer changed_data;
    gboolean sensitive;
};
G_DEFINE_TYPE(Row, row, G_TYPE_OBJECT)
static void row_finalize(GObject *object)
{
    Row *row = (Row *)object;
    g_clear_object(&row->model);
    G_OBJECT_CLASS(row_parent_class)->finalize(object);
}
static void row_class_init(RowClass *klass) { G_OBJECT_CLASS(klass)->finalize = row_finalize; }
static void row_init(Row *row) { row->sensitive = TRUE; }

static Row *rows[64];
static guint n_rows;
static Row *last_group;

static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page; (void)title; (void)description;
    last_group = (Row *)g_object_new(row_get_type(), NULL);
    return (AdwPreferencesGroup *)last_group;
}
static GtkWidget *adw_combo_row_new(void) { return (GtkWidget *)g_object_new(row_get_type(), NULL); }
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title) { row->title = title; }
static void adw_combo_row_set_expression(AdwComboRow *row, gpointer expression) { (void)row; (void)expression; }
static gpointer gtk_cclosure_expression_new(GType type, GClosure *marshal, guint n_params, gpointer *params,
                                            GCallback callback, gpointer data, GDestroyNotify destroy)
{
    (void)type; (void)marshal; (void)n_params; (void)params; (void)callback; (void)data; (void)destroy;
    return NULL;
}
static void adw_combo_row_set_model(AdwComboRow *row, GListModel *model)
{
    if (row->model)
        g_object_unref(row->model);
    row->model = model ? g_object_ref(model) : NULL;
}
#define adw_combo_row_get_model(row) ((row)->model)
#define adw_combo_row_get_selected(row) ((row)->selected)
static void adw_combo_row_set_selected(AdwComboRow *row, guint selected) { row->selected = selected; }
static GAppInfo *adw_combo_row_get_selected_item(AdwComboRow *row)
{
    if (!row->model || row->selected == GTK_INVALID_LIST_POSITION ||
        row->selected >= g_list_model_get_n_items(row->model))
        return NULL;
    return g_list_model_get_item(row->model, row->selected);
}
static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle) { (void)row; (void)subtitle; }
static void gtk_widget_set_sensitive(GtkWidget *row, gboolean sensitive) { row->sensitive = sensitive; }
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    (void)group;
    if (n_rows < G_N_ELEMENTS(rows))
        rows[n_rows++] = g_object_ref(row);
}
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list args;
    va_start(args, format);
    vfprintf(stderr, format, args);
    va_end(args);
    fputc('\n', stderr);
}
static gulong test_connect(Row *row, const char *signal, GCallback callback, gpointer data)
{
    (void)signal;
    row->changed = callback;
    row->changed_data = data;
    return 0;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    test_connect((Row *)(instance), (signal), (GCallback)(callback), (data))

/* Model an I/O failure after another type's genuine association write, or
 * after an external editor changes the associations from the initial view. */
static gboolean fixture_set_default(GAppInfo *info, const char *type, GError **error)
{
    if (g_strcmp0(g_getenv("ANDESITE_TEST_FAIL_DEFAULT_TYPE"), type) == 0) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED, "Fixture write failed");
        return FALSE;
    }
    return g_app_info_set_as_default_for_type(info, type, error);
}
static gboolean external_set_default(const char *id)
{
    g_autoptr(GDesktopAppInfo) app = g_desktop_app_info_new(id);
    return app && g_app_info_set_as_default_for_type(G_APP_INFO(app), "image/png", NULL);
}
#define g_app_info_set_as_default_for_type fixture_set_default
"""

MAIN = r"""
static Row *find_row(const char *title)
{
    for (guint i = 0; i < n_rows; i++)
        if (g_str_equal(rows[i]->title, title))
            return rows[i];
    return NULL;
}

static int find_item(Row *row, const char *id)
{
    guint n = g_list_model_get_n_items(row->model);
    for (guint i = 0; i < n; i++) {
        g_autoptr(GAppInfo) info = g_list_model_get_item(row->model, i);
        if (g_str_equal(g_app_info_get_id(info), id))
            return (int)i;
    }
    return -1;
}

static gboolean wait_rows(guint want)
{
    gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (n_rows < want && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return n_rows >= want;
}

static gboolean wait_ready(Row *row)
{
    gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!row->sensitive && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return row->sensitive;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && g_str_equal(argv[1], "query")) {
        for (int i = 2; i < argc; i++) {
            g_autoptr(GAppInfo) info = g_app_info_get_default_for_type(argv[i], FALSE);
            printf("%s\t%s\n", argv[i], info ? g_app_info_get_id(info) : "-");
        }
        return 0;
    }
    add_defaults(NULL);
    if (n_rows != 0) {
        fprintf(stderr, "add_defaults installed rows synchronously\n");
        return 1;
    }
    if (argc == 2 && g_str_equal(argv[1], "cancel")) {
        g_object_unref(last_group);
        gint64 end = g_get_monotonic_time() + 300 * 1000;
        while (g_get_monotonic_time() < end) {
            while (g_main_context_iteration(NULL, FALSE))
                ;
            g_usleep(1000);
        }
        return n_rows ? 1 : 0;
    }
    if (!wait_rows(G_N_ELEMENTS(kinds))) {
        fprintf(stderr, "default apps rows did not arrive\n");
        return 1;
    }
    if (argc == 1 || g_str_equal(argv[1], "list")) {
        for (guint i = 0; i < n_rows; i++) {
            Row *row = rows[i];
            g_autoptr(GAppInfo) selected = adw_combo_row_get_selected_item(row);
            printf("%s\t%s\t", row->title, selected ? g_app_info_get_id(selected) : "-");
            guint n = g_list_model_get_n_items(row->model);
            for (guint j = 0; j < n; j++) {
                g_autoptr(GAppInfo) info = g_list_model_get_item(row->model, j);
                printf("%s%s", j ? "," : "", g_app_info_get_id(info));
            }
            putchar('\n');
        }
        return 0;
    }
    if (argc == 4 && (g_str_equal(argv[1], "select") || g_str_equal(argv[1], "select-id"))) {
        Row *row = find_row(argv[2]);
        int index = row ? find_item(row, argv[3]) : -1;
        if (!row || index < 0) {
            fprintf(stderr, "no row or item: %s / %s\n", argv[2], argv[3]);
            return 1;
        }
        const char *external = g_getenv("ANDESITE_TEST_EXTERNAL_DEFAULT");
        if (external && !external_set_default(external)) {
            fprintf(stderr, "external writer failed\n");
            return 1;
        }
        row->selected = (guint)index;
        if (!row->changed) {
            fprintf(stderr, "row has no selected handler\n");
            return 1;
        }
        ((void (*)(AdwComboRow *, GParamSpec *, const Kind *))row->changed)((AdwComboRow *)row, NULL, row->changed_data);
        if (!wait_ready(row)) {
            fprintf(stderr, "default change did not finish\n");
            return 1;
        }
        if (g_str_equal(argv[1], "select-id")) {
            g_autoptr(GAppInfo) chosen = adw_combo_row_get_selected_item(row);
            printf("%s\n", chosen ? g_app_info_get_id(chosen) : "-");
        } else {
            printf("selected\t%u\n", row->selected);
        }
        return 0;
    }
    return 2;
}
"""


class DefaultApps(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        probe = subprocess.run(["pkg-config", "--exists", "gio-unix-2.0"])
        if probe.returncode:
            raise unittest.SkipTest("needs the GIO development files")
        source = PAGE.read_text()
        start = source.index("/* --- Default apps")
        end = source.index("/* --- Installed apps")
        cls.tmp = tempfile.TemporaryDirectory()
        harness = Path(cls.tmp.name) / "default-apps.c"
        cls.binary = Path(cls.tmp.name) / "default-apps"
        harness.write_text(STUBS + source[start:end] + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-unix-2.0", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror", "-o", str(cls.binary), str(harness), *flags],
                       check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        root = Path(scratch.name)
        data = root / "data"
        apps = data / "applications"
        apps.mkdir(parents=True)
        (apps / "png-only.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Png Only\nExec=true %f\nMimeType=image/png;\n")
        (apps / "jpeg-only.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=Jpeg Only\nExec=true %f\nMimeType=image/jpeg;\n")
        (apps / "mimeinfo.cache").write_text(
            "[MIME Cache]\nimage/jpeg=jpeg-only.desktop;\nimage/png=png-only.desktop;\n")
        home = root / "home"
        (home / ".local/share").mkdir(parents=True)
        (root / "config").mkdir()
        (root / "config-dirs").mkdir()
        (root / "cache").mkdir()
        self.env = dict(os.environ,
                        HOME=str(home),
                        XDG_DATA_HOME=str(home / ".local/share"),
                        XDG_DATA_DIRS=str(data),
                        XDG_CONFIG_HOME=str(root / "config"),
                        XDG_CONFIG_DIRS=str(root / "config-dirs"),
                        XDG_CACHE_HOME=str(root / "cache"))
        for key in ("XDG_CURRENT_DESKTOP", "XDG_DESKTOP_PORTAL_DIR", "GSETTINGS_BACKEND",
                    "ANDESITE_TEST_FAIL_DEFAULT_TYPE", "ANDESITE_TEST_EXTERNAL_DEFAULT"):
            self.env.pop(key, None)
        self.root = root

    def run_harness(self, *args):
        result = subprocess.run([str(self.binary), *args], env=self.env, capture_output=True,
                                text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return result.stdout

    def rows(self):
        rows = {}
        for line in self.run_harness("list").splitlines():
            title, selected, items = line.split("\t")
            rows[title] = (selected, items.split(",") if items else [])
        return rows

    def test_pictures_unions_all_mime_types(self):
        pictures = self.rows()["Pictures"]
        self.assertEqual(pictures[0], "png-only.desktop")
        self.assertEqual(set(pictures[1]), {"png-only.desktop", "jpeg-only.desktop"})

    def test_closing_page_before_rows_arrive_cancels(self):
        self.run_harness("cancel")

    def test_selecting_inherited_handler_updates_only_its_listed_type(self):
        # Supply a tiny shared-mime-info inheritance tree, not the host's.
        data = self.root / "data"
        mime = data / "mime"
        mime.mkdir()
        (mime / "subclasses").write_text("image/svg+xml application/xml\n")
        apps = data / "applications"
        (apps / "xml-only.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=XML Viewer\nExec=true %f\nMimeType=application/xml;\n")
        (apps / "svg-only.desktop").write_text(
            "[Desktop Entry]\nType=Application\nName=SVG Viewer\nExec=true %f\nMimeType=image/svg+xml;\n")
        with (apps / "mimeinfo.cache").open("a") as cache:
            cache.write("application/xml=xml-only.desktop;\nimage/svg+xml=svg-only.desktop;\n")
        self.assertIn("xml-only.desktop", self.rows()["Pictures"][1])
        self.assertEqual(self.run_harness("query", "image/svg+xml").strip(), "image/svg+xml\tsvg-only.desktop")
        self.run_harness("select", "Pictures", "xml-only.desktop")
        output = self.run_harness("query", "image/svg+xml", "image/png", "image/jpeg")
        self.assertEqual(dict(line.split("\t") for line in output.splitlines()),
                         {"image/svg+xml": "xml-only.desktop", "image/png": "png-only.desktop",
                          "image/jpeg": "jpeg-only.desktop"})

    def test_multiple_associations_for_the_same_app(self):
        # A user may also associate an app with a type absent from its desktop file.
        mimeapps = self.root / "config/mimeapps.list"
        mimeapps.write_text("[Added Associations]\nimage/jpeg=png-only.desktop;\n"
                            "[Default Applications]\nimage/jpeg=jpeg-only.desktop;\n")
        self.assertEqual(self.rows()["Pictures"][1].count("png-only.desktop"), 1)
        self.run_harness("select", "Pictures", "png-only.desktop")
        output = self.run_harness("query", "image/png", "image/jpeg")
        self.assertEqual(dict(line.split("\t") for line in output.splitlines()),
                         {"image/png": "png-only.desktop", "image/jpeg": "png-only.desktop"})

    def test_selecting_png_only_leaves_jpeg_default_alone(self):
        self.run_harness("select", "Pictures", "png-only.desktop")
        defaults = dict(line.split("\t") for line in self.run_harness("query", "image/png", "image/jpeg").splitlines())
        self.assertEqual(defaults["image/png"], "png-only.desktop")
        self.assertEqual(defaults["image/jpeg"], "jpeg-only.desktop")
        mimeapps = (self.root / "config/mimeapps.list").read_text()
        self.assertIn("image/png=png-only.desktop", mimeapps)
        self.assertNotIn("image/jpeg=png-only.desktop", mimeapps)

    def test_failed_change_restores_previous_choice(self):
        self.assertEqual(self.rows()["Pictures"][0], "png-only.desktop")
        config = self.root / "config"
        shutil.rmtree(config)
        config.write_text("not a directory")
        result = self.run_harness("select", "Pictures", "jpeg-only.desktop")
        self.assertEqual(result.strip(), "selected\t0")
        defaults = dict(line.split("\t") for line in self.run_harness("query", "image/png", "image/jpeg").splitlines())
        self.assertEqual(defaults["image/png"], "png-only.desktop")
        self.assertEqual(defaults["image/jpeg"], "jpeg-only.desktop")


    def add_picture_app(self, app, types):
        apps = self.root / "data/applications"
        (apps / app).write_text(
            f"[Desktop Entry]\nType=Application\nName={app}\nExec=true %f\nMimeType={';'.join(types)};\n")
        cache = apps / "mimeinfo.cache"
        lines = cache.read_text()
        for mime in types:
            lines = lines.replace(f"{mime}=", f"{mime}={app};")
        cache.write_text(lines)

    def test_failed_change_after_partial_write_shows_actual_default(self):
        self.add_picture_app("both.desktop", ("image/png", "image/jpeg"))
        # Explicit defaults ensure the added app is not already the default.
        (self.root / "config/mimeapps.list").write_text(
            "[Default Applications]\nimage/png=png-only.desktop;\nimage/jpeg=jpeg-only.desktop;\n")
        self.env["ANDESITE_TEST_FAIL_DEFAULT_TYPE"] = "image/jpeg"
        self.assertEqual(self.run_harness("select-id", "Pictures", "both.desktop").strip(), "both.desktop")
        defaults = dict(line.split("\t") for line in self.run_harness("query", "image/png", "image/jpeg").splitlines())
        self.assertEqual(defaults, {"image/png": "both.desktop", "image/jpeg": "jpeg-only.desktop"})

    def test_failed_change_after_external_write_shows_actual_default(self):
        self.add_picture_app("other.desktop", ("image/png",))
        (self.root / "config/mimeapps.list").write_text(
            "[Default Applications]\nimage/png=png-only.desktop;\nimage/jpeg=jpeg-only.desktop;\n")
        self.env["ANDESITE_TEST_EXTERNAL_DEFAULT"] = "other.desktop"
        self.env["ANDESITE_TEST_FAIL_DEFAULT_TYPE"] = "image/jpeg"
        self.assertEqual(self.run_harness("select-id", "Pictures", "jpeg-only.desktop").strip(), "other.desktop")
        defaults = dict(line.split("\t") for line in self.run_harness("query", "image/png", "image/jpeg").splitlines())
        self.assertEqual(defaults, {"image/png": "other.desktop", "image/jpeg": "jpeg-only.desktop"})


if __name__ == "__main__":
    unittest.main()
