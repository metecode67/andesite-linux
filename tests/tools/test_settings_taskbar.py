"""Exercise Settings' Taskbar choices and toggles with the shipped GSettings schema."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET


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
    gboolean visible;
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
static void test_combo_row_init(TestComboRow *row)
{
    row->selected = GTK_INVALID_LIST_POSITION;
    row->visible = TRUE;
}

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
    g_object_set_data_full(G_OBJECT(group), "title", g_strdup(title ? title : ""), g_free);
}
static void adw_preferences_group_set_description(AdwPreferencesGroup *group, const char *description)
{
    g_object_set_data_full(G_OBJECT(group), "description",
                           g_strdup(description ? description : ""), g_free);
}
static void gtk_widget_set_visible(gpointer widget, gboolean visible)
{
    ((TestComboRow *)widget)->visible = visible;
}
static AdwPreferencesPage *page_new(void) { return (AdwPreferencesPage *)g_object_new(G_TYPE_OBJECT, NULL); }
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page;
    AdwPreferencesGroup *group = (AdwPreferencesGroup *)g_object_new(G_TYPE_OBJECT, NULL);
    adw_preferences_group_set_title(group, title);
    adw_preferences_group_set_description(group, description);
    return group;
}
typedef struct { char *title, *subtitle, *key; } SwitchCall;
static SwitchCall switch_rows[16];
static guint n_switch_rows;
typedef struct { char *title, *subtitle, *key; double min, max, step; } SliderCall;
static SliderCall slider_rows[8];
static guint n_slider_rows;

static GtkWidget *row_switch(AdwPreferencesGroup *g, const char *t, const char *s, const char *k)
{
    (void)g;
    if (n_switch_rows < G_N_ELEMENTS(switch_rows)) {
        SwitchCall *r = &switch_rows[n_switch_rows++];
        r->title = g_strdup(t);
        r->subtitle = g_strdup(s ? s : "");
        r->key = g_strdup(k);
    }
    TestComboRow *row = g_object_new(test_combo_row_get_type(), NULL);
    row_text(row, t, s);
    return (GtkWidget *)row;
}
static GtkWidget *row_slider(AdwPreferencesGroup *g, const char *t, const char *s, const char *k,
                             double a, double b, double c, const char *d, const char *e)
{
    (void)g; (void)d; (void)e;
    if (n_slider_rows < G_N_ELEMENTS(slider_rows)) {
        SliderCall *r = &slider_rows[n_slider_rows++];
        r->title = g_strdup(t);
        r->subtitle = g_strdup(s ? s : "");
        r->key = g_strdup(k);
        r->min = a;
        r->max = b;
        r->step = c;
    }
    TestComboRow *row = g_object_new(test_combo_row_get_type(), NULL);
    row_text(row, t, s);
    return (GtkWidget *)row;
}
static GtkWidget *button_row;
static GCallback button_cb;
static gpointer button_data;
static char *button_title;
static char *button_subtitle;

static GtkWidget *row_button(AdwPreferencesGroup *g, const char *t, const char *s, GCallback cb, gpointer data)
{
    (void)g;
    button_row = (GtkWidget *)g_object_new(test_combo_row_get_type(), NULL);
    g_free(button_title);
    button_title = g_strdup(t);
    g_free(button_subtitle);
    button_subtitle = g_strdup(s);
    button_cb = cb;
    button_data = data;
    return button_row;
}
static GSettings *settings;
static GSettings *andesite_settings(void)
{
    if (!settings)
        settings = g_settings_new("org.andesite.desktop");
    return settings;
}
static gboolean andesite_is_dock_style(void)
{
    return g_settings_get_enum(andesite_settings(), "desktop-style") == 1;
}
static char *opened_page;
static void andesite_open_settings(const char *page)
{
    g_free(opened_page);
    opened_page = g_strdup(page);
}
static GCallback style_cb;
static gpointer style_data;
static guint record_connect(gpointer instance, const char *signal, GCallback callback,
                            gpointer data, guint flags)
{
    (void)instance;
    (void)flags;
    if (g_strcmp0(signal, "changed::desktop-style") == 0) {
        style_cb = callback;
        style_data = data;
    }
    return 1;
}
#undef g_signal_connect_object
#define g_signal_connect_object(instance, signal, callback, data, flags) \
    record_connect((instance), (signal), (GCallback)(callback), (data), (flags))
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

static const char *object_text(GObject *object, const char *key)
{
    const char *value = object ? g_object_get_data(object, key) : NULL;
    return value ? value : "";
}

static int row_visible(GObject *page, const char *key)
{
    TestComboRow *row = g_object_get_data(page, key);
    return row && row->visible;
}

static void print_style_state(const char *prefix, GObject *page)
{
    GObject *bar = g_object_get_data(page, "bar");
    printf("%s_title=%s\n", prefix, object_text(bar, "title"));
    printf("%s_description=%s\n", prefix, object_text(bar, "description"));
    printf("%s_align=%d\n", prefix, row_visible(page, "align"));
    printf("%s_size=%d\n", prefix, row_visible(page, "size"));
    printf("%s_magnify=%d\n", prefix, row_visible(page, "magnify"));
}

static void emit_style_change(void)
{
    void (*on_style)(GSettings *, const char *, GObject *) =
        (void (*)(GSettings *, const char *, GObject *))style_cb;
    on_style(andesite_settings(), "desktop-style", G_OBJECT(style_data));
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
    if (strcmp(argv[1], "align-check") == 0 && argc == 3) {
        g_settings_set_string(andesite_settings(), "taskbar-align", argv[2]);
        page_taskbar_new();
        row = find_row("Position of the icons");
        if (!row || !row->model)
            return 7;
        printf("selected=%s\n", row->selected < G_MAXUINT && row->model->labels[row->selected]
               ? row->model->labels[row->selected] : "-");
        printf("labels=");
        for (guint i = 0; row->model->labels[i]; i++)
            printf("%s%s", i ? "," : "", row->model->labels[i]);
        printf("\n");
        return 0;
    }
    if (strcmp(argv[1], "emit-align") == 0 && argc == 4) {
        g_settings_set_string(andesite_settings(), "taskbar-align", argv[2]);
        page_taskbar_new();
        row = find_row("Position of the icons");
        if (!row || !row->model)
            return 8;
        int index = label_index(row, argv[3]);
        if (index < 0)
            return 9;
        g_object_set(G_OBJECT(row), "selected", (guint)index, NULL);
        g_settings_sync();
        printf("written=%s\n", g_settings_get_string(andesite_settings(), "taskbar-align"));
        return 0;
    }
    if (strcmp(argv[1], "styles") == 0 && argc == 2) {
        GtkWidget *page = page_taskbar_new();
        if (!style_cb)
            return 5;
        print_style_state("initial", G_OBJECT(page));
        g_settings_set_enum(andesite_settings(), "desktop-style", 1);
        emit_style_change();
        print_style_state("dock", G_OBJECT(page));
        g_settings_set_enum(andesite_settings(), "desktop-style", 0);
        emit_style_change();
        print_style_state("restored", G_OBJECT(page));
        return 0;
    }
    if (strcmp(argv[1], "styles-dock") == 0 && argc == 2) {
        g_settings_set_enum(andesite_settings(), "desktop-style", 1);
        GtkWidget *page = page_taskbar_new();
        if (!style_cb)
            return 5;
        print_style_state("initial", G_OBJECT(page));
        return 0;
    }
    if (strcmp(argv[1], "rows") == 0 && argc == 2) {
        page_taskbar_new();
        printf("switches=%u\n", n_switch_rows);
        for (guint i = 0; i < n_switch_rows; i++)
            printf("switch_%u=%s|%s|%s\n", i, switch_rows[i].title, switch_rows[i].subtitle, switch_rows[i].key);
        printf("sliders=%u\n", n_slider_rows);
        for (guint i = 0; i < n_slider_rows; i++)
            printf("slider_%u=%s|%s|%s|%g|%g|%g\n", i, slider_rows[i].title, slider_rows[i].subtitle,
                   slider_rows[i].key, slider_rows[i].min, slider_rows[i].max, slider_rows[i].step);
        return 0;
    }
    if (strcmp(argv[1], "look") == 0 && argc == 2) {
        page_taskbar_new();
        if (!button_cb || g_strcmp0(button_title, "Desktop style") != 0)
            return 6;
        void (*on_look)(GtkWidget *, gpointer) = (void (*)(GtkWidget *, gpointer))button_cb;
        on_look(button_row, button_data);
        printf("button=%s\n", button_title);
        printf("subtitle=%s\n", button_subtitle ? button_subtitle : "");
        printf("opened=%s\n", opened_page ? opened_page : "");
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

    def test_emitting_selected_writes_every_workspace_count(self):
        for value in map(str, range(1, 10)):
            with self.subTest(workspaces=value):
                out = self.run_harness("emit", "4", value)
                self.assertEqual(out["written"], value,
                                 f"selecting {value} workspaces must write {value} to GSettings")

    def test_icon_position_choices_match_schema_enum(self):
        for value, label in (("center", "Center"), ("left", "Left")):
            with self.subTest(taskbar_align=value):
                out = self.run_harness("align-check", value)
                self.assertEqual(out["selected"], label,
                                 f"taskbar-align={value} must select its matching label")
                self.assertEqual(out["labels"], "Center,Left")

        schema = ET.parse(SCHEMA).getroot()
        enum = schema.find("./enum[@id='org.andesite.TaskbarAlign']")
        self.assertIsNotNone(enum, "TaskbarAlign enum is missing from the desktop schema")
        self.assertEqual([(value.get("nick"), value.get("value")) for value in enum.findall("value")],
                         [("center", "0"), ("left", "1")])
        key = schema.find(".//key[@name='taskbar-align']")
        self.assertIsNotNone(key, "taskbar-align is missing from the desktop schema")
        self.assertEqual(key.get("enum"), "org.andesite.TaskbarAlign")
        self.assertEqual(key.findtext("default"), "'center'")

    def test_emitting_icon_position_writes_taskbar_align(self):
        for initial, chosen, written in (("center", "Left", "left"), ("left", "Center", "center")):
            with self.subTest(initial=initial, chosen=chosen):
                out = self.run_harness("emit-align", initial, chosen)
                self.assertEqual(out["written"], written,
                                 f"choosing {chosen} must write {written} to taskbar-align")

    def test_rows_use_expected_labels_keys_and_bounds(self):
        out = self.run_harness("rows")
        self.assertEqual(out["switches"], "5")
        switches = [out[f"switch_{i}"].split("|") for i in range(int(out["switches"]))]
        self.assertEqual(switches, [
            ["Magnify", "Icons grow under the pointer", "dock-magnify"],
            ["Hide when a window needs the space", "Move the pointer to the bottom edge to show it", "taskbar-autohide"],
            ["Battery percentage", "", "show-battery-percent"],
            ["24-hour clock", "", "clock-24h"],
            ["Seconds", "", "clock-seconds"],
        ])
        self.assertEqual(out["sliders"], "1")
        slider = out["slider_0"].split("|")
        self.assertEqual(slider[:3], ["Size", "", "dock-size"])
        self.assertEqual([float(value) for value in slider[3:]], [32.0, 80.0, 4.0])

        schema = ET.parse(SCHEMA).getroot()
        def schema_key(name):
            return schema.find(f".//key[@name='{name}']")
        for _, _, key in switches:
            element = schema_key(key)
            self.assertIsNotNone(element, f"{key} is missing from the desktop schema")
            self.assertEqual(element.get("type"), "b", f"{key} must be a boolean key")
        element = schema_key("dock-size")
        self.assertIsNotNone(element)
        self.assertEqual(element.get("type"), "i")
        self.assertEqual(element.find("range").attrib, {"min": "32", "max": "80"})

    def assert_style_state(self, out, prefix, title, description, align, size, magnify):
        self.assertEqual(out[f"{prefix}_title"], title)
        self.assertEqual(out[f"{prefix}_description"], description)
        self.assertEqual(out[f"{prefix}_align"], align)
        self.assertEqual(out[f"{prefix}_size"], size)
        self.assertEqual(out[f"{prefix}_magnify"], magnify)

    def test_style_switch_updates_group_and_rows(self):
        taskbar_description = "Right click on an app in Start or on the taskbar to pin it."
        dock_description = ("Right click on an app in the launcher or in the dock to keep it there. "
                            "Drag the icons to sort them.")
        out = self.run_harness("styles")
        self.assert_style_state(out, "initial", "Taskbar", taskbar_description, "1", "0", "0")
        self.assert_style_state(out, "dock", "Dock", dock_description, "0", "1", "1")
        self.assert_style_state(out, "restored", "Taskbar", taskbar_description, "1", "0", "0")

    def test_desktop_style_row_opens_look_settings(self):
        out = self.run_harness("look")
        self.assertEqual(out["button"], "Desktop style")
        self.assertEqual(out["subtitle"], "Taskbar, or menu bar and dock")
        self.assertEqual(out["opened"], "look")

    def test_initial_dock_style_state(self):
        out = self.run_harness("styles-dock")
        dock_description = ("Right click on an app in the launcher or in the dock to keep it there. "
                            "Drag the icons to sort them.")
        self.assert_style_state(out, "initial", "Dock", dock_description, "0", "1", "1")


if __name__ == "__main__":
    unittest.main()
