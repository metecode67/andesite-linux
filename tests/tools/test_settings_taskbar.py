"""Exercise Settings' Taskbar workspaces choice with the shipped GSettings schema."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-taskbar.c"
ROWS = TOP / "src/shell/settings/rows.c"
SCHEMA = TOP / "src/shell/data/org.andesite.desktop.gschema.xml"

# Minimal Headless GTK/Adw recorders around the real row_choice mapping and
# page_taskbar_new(), using real GSettings and the shipped schema.
STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GTK_INVALID_LIST_POSITION ((guint)-1)
#define GTK_WIDGET(w) ((GtkWidget *)(w))

typedef struct _TestComboRow TestComboRow;
typedef TestComboRow GtkWidget;
typedef TestComboRow AdwComboRow;
typedef GObject AdwPreferencesPage;
typedef GObject AdwPreferencesGroup;
typedef GObject AdwPreferencesRow;

typedef struct {
    GObject parent;
    char **labels;
} GtkStringList;
typedef struct { GObjectClass parent_class; } GtkStringListClass;
G_DEFINE_TYPE(GtkStringList, gtk_string_list, G_TYPE_OBJECT)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkStringList, g_object_unref)

static void gtk_string_list_finalize(GObject *o)
{
    g_strfreev(((GtkStringList *)o)->labels);
    G_OBJECT_CLASS(gtk_string_list_parent_class)->finalize(o);
}
static void gtk_string_list_class_init(GtkStringListClass *k)
{
    G_OBJECT_CLASS(k)->finalize = gtk_string_list_finalize;
}
static void gtk_string_list_init(GtkStringList *s) { (void)s; }
static GtkStringList *gtk_string_list_new(const char *const *labels)
{
    GtkStringList *s = g_object_new(gtk_string_list_get_type(), NULL);
    s->labels = g_strdupv((char **)labels);
    return s;
}

struct _TestComboRow {
    GObject parent;
    char *title;
    GtkStringList *model;
    guint selected;
};
typedef struct { GObjectClass parent_class; } TestComboRowClass;
G_DEFINE_TYPE(TestComboRow, test_combo_row, G_TYPE_OBJECT)

static void test_combo_row_finalize(GObject *o)
{
    TestComboRow *row = (TestComboRow *)o;
    g_free(row->title);
    g_clear_object(&row->model);
    G_OBJECT_CLASS(test_combo_row_parent_class)->finalize(o);
}
static void test_combo_row_set_property(GObject *o, guint id, const GValue *v, GParamSpec *ps)
{
    (void)ps;
    if (id == 1)
        ((TestComboRow *)o)->selected = g_value_get_uint(v);
}
static void test_combo_row_get_property(GObject *o, guint id, GValue *v, GParamSpec *ps)
{
    (void)ps;
    if (id == 1)
        g_value_set_uint(v, ((TestComboRow *)o)->selected);
}
static void test_combo_row_class_init(TestComboRowClass *k)
{
    GObjectClass *o = G_OBJECT_CLASS(k);
    o->finalize = test_combo_row_finalize;
    o->set_property = test_combo_row_set_property;
    o->get_property = test_combo_row_get_property;
    g_object_class_install_property(o, 1, g_param_spec_uint("selected", NULL, NULL, 0, G_MAXUINT, 0, G_PARAM_READWRITE));
}
static void test_combo_row_init(TestComboRow *row) { row->selected = GTK_INVALID_LIST_POSITION; }

static TestComboRow *combo_rows[32];
static guint n_combo_rows;

static GtkWidget *adw_combo_row_new(void)
{
    TestComboRow *row = g_object_new(test_combo_row_get_type(), NULL);
    if (n_combo_rows < G_N_ELEMENTS(combo_rows))
        combo_rows[n_combo_rows++] = row;
    return (GtkWidget *)row;
}
static void row_text(gpointer widget, const char *title, const char *subtitle)
{
    (void)subtitle;
    TestComboRow *row = widget;
    g_free(row->title);
    row->title = g_strdup(title);
}
static void adw_combo_row_set_model(AdwComboRow *row, GtkStringList *model)
{
    g_clear_object(&row->model);
    row->model = g_object_ref(model);
}
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    (void)group;
    (void)row;
}
static void adw_preferences_group_set_title(AdwPreferencesGroup *group, const char *title)
{
    (void)group;
    (void)title;
}
static void adw_preferences_group_set_description(AdwPreferencesGroup *group, const char *description)
{
    (void)group;
    (void)description;
}
static void gtk_widget_set_visible(gpointer widget, gboolean visible)
{
    (void)widget;
    (void)visible;
}
static AdwPreferencesPage *page_new(void) { return (AdwPreferencesPage *)g_object_new(G_TYPE_OBJECT, NULL); }
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page;
    (void)title;
    (void)description;
    return (AdwPreferencesGroup *)g_object_new(G_TYPE_OBJECT, NULL);
}
static GtkWidget *row_switch(AdwPreferencesGroup *g, const char *t, const char *s, const char *k)
{
    (void)g; (void)t; (void)s; (void)k;
    return (GtkWidget *)g_object_new(test_combo_row_get_type(), NULL);
}
static GtkWidget *row_slider(AdwPreferencesGroup *g, const char *t, const char *s, const char *k,
                             double a, double b, double c, const char *d, const char *e)
{
    (void)g; (void)t; (void)s; (void)k; (void)a; (void)b; (void)c; (void)d; (void)e;
    return (GtkWidget *)g_object_new(test_combo_row_get_type(), NULL);
}
static GtkWidget *row_button(AdwPreferencesGroup *g, const char *t, const char *s, GCallback cb, gpointer data)
{
    (void)g; (void)t; (void)s; (void)cb; (void)data;
    return (GtkWidget *)g_object_new(test_combo_row_get_type(), NULL);
}
static GSettings *settings;
static GSettings *andesite_settings(void)
{
    if (!settings)
        settings = g_settings_new("org.andesite.desktop");
    return settings;
}
static gboolean andesite_is_dock_style(void) { return FALSE; }
static void andesite_open_settings(const char *page) { (void)page; }
#undef g_signal_connect_object
#define g_signal_connect_object(instance, signal, callback, data, flags) ((void)0)
#define ADW_COMBO_ROW(w) ((TestComboRow *)(w))
#define G_LIST_MODEL(w) ((GtkStringList *)(w))
"""

MAIN = r"""
static TestComboRow *find_row(const char *title)
{
    for (guint i = 0; i < n_combo_rows; i++)
        if (g_strcmp0(combo_rows[i]->title, title) == 0)
            return combo_rows[i];
    return NULL;
}

static int label_index(TestComboRow *row, const char *want)
{
    if (!row || !row->model)
        return -1;
    for (guint i = 0; row->model->labels[i]; i++)
        if (g_strcmp0(row->model->labels[i], want) == 0)
            return (int)i;
    return -1;
}

int main(int argc, char **argv)
{
    if (argc < 2)
        return 2;
    TestComboRow *row = NULL;
    if (strcmp(argv[1], "check") == 0 && argc == 3) {
        g_settings_set_int(andesite_settings(), "workspaces", atoi(argv[2]));
        page_taskbar_new();
        row = find_row("Number of workspaces");
        if (!row || !row->model)
            return 3;
        printf("selected=%s\n", row->selected < G_MAXUINT && row->model->labels[row->selected]
               ? row->model->labels[row->selected] : "-");
        printf("labels=");
        for (guint i = 0; row->model->labels[i]; i++)
            printf("%s%s", i ? "," : "", row->model->labels[i]);
        printf("\n");
        return 0;
    }
    if (strcmp(argv[1], "emit") == 0 && argc == 4) {
        g_settings_set_int(andesite_settings(), "workspaces", atoi(argv[2]));
        page_taskbar_new();
        row = find_row("Number of workspaces");
        int index = label_index(row, argv[3]);
        if (index < 0)
            return 4;
        g_object_set(G_OBJECT(row), "selected", (guint)index, NULL);
        g_settings_sync();
        printf("written=%d\n", g_settings_get_int(andesite_settings(), "workspaces"));
        return 0;
    }
    return 2;
}
"""


class SettingsTaskbar(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config") and shutil.which("glib-compile-schemas")):
            raise unittest.SkipTest("needs cc, pkg-config and glib-compile-schemas")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-taskbar.")
        root = Path(cls.tmp.name)
        schemas = root / "schemas"
        schemas.mkdir()
        (schemas / SCHEMA.name).write_text(SCHEMA.read_text())
        subprocess.run(["glib-compile-schemas", str(schemas)], check=True, timeout=30)
        cls.env = dict(os.environ, GSETTINGS_SCHEMA_DIR=str(schemas), GSETTINGS_BACKEND="memory",
                       XDG_CONFIG_HOME=str(root / "config"), XDG_CACHE_HOME=str(root / "cache"))
        page = PAGE.read_text().replace('#include "settings.h"\n', "", 1)
        rows = ROWS.read_text()
        start = rows.index("typedef struct { char *key; char **values; gboolean is_int; } Choice;")
        choice = rows.index("GtkWidget *row_choice(", start)
        end = rows.index("\n}", choice) + 2
        harness = root / "taskbar.c"
        harness.write_text(STUBS + rows[start:end] + "\n" + page + "\n" + MAIN)
        cls.binary = root / "taskbar"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Taskbar settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_harness(self, *args):
        result = subprocess.run([str(self.binary), *args], env=self.env, text=True,
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return dict(line.split("=", 1) for line in result.stdout.splitlines())

    def test_workspace_choices_offer_every_schema_value(self):
        for value in ("1", "2", "3", "4", "5", "6", "7", "8", "9"):
            with self.subTest(workspaces=value):
                out = self.run_harness("check", value)
                self.assertEqual(out["selected"], value,
                                 f"workspaces={value} must select its matching label")
                self.assertEqual(out["labels"], "1,2,3,4,5,6,7,8,9")

    def test_emitting_selected_writes_the_workspace_count(self):
        for value in ("5", "7", "8"):
            with self.subTest(workspaces=value):
                out = self.run_harness("emit", "4", value)
                self.assertEqual(out["written"], value,
                                 f"selecting {value} workspaces must write {value} to GSettings")


if __name__ == "__main__":
    unittest.main()
