"""Exercise Settings row_slider() GSettings commits without GTK."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/rows.c"

SCHEMA = """<?xml version="1.0" encoding="UTF-8"?>
<schemalist>
  <schema id="org.andesite.slider-test" path="/org/andesite/slider-test/">
    <key name="int-key" type="i">
      <range min="0" max="100"/>
      <default>10</default>
    </key>
    <key name="double-key" type="d">
      <range min="0.0" max="2.0"/>
      <default>1.0</default>
    </key>
  </schema>
</schemalist>
"""

STUBS = r"""
#include <gio/gio.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _Widget Widget;
typedef struct { GObjectClass parent_class; } WidgetClass;
typedef Widget GtkWidget;
typedef Widget GtkImage;
typedef Widget GtkScale;
typedef Widget GtkAccessible;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesRow;
typedef Widget AdwPreferencesGroup;

struct _Widget {
    GObject parent;
};
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)
static void widget_finalize(GObject *object)
{
    G_OBJECT_CLASS(widget_parent_class)->finalize(object);
}
static void widget_class_init(WidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = widget_finalize;
}
static void widget_init(Widget *widget)
{
    (void)widget;
}
static Widget *widget_new(void)
{
    return g_object_new(widget_get_type(), NULL);
}

typedef struct _Adjustment Adjustment;
typedef struct { GObjectClass parent_class; } AdjustmentClass;
typedef Adjustment GtkAdjustment;

enum {
    ADJ_PROP_0,
    ADJ_PROP_VALUE,
    ADJ_PROP_SENSITIVE,
};
static GParamSpec *adj_props[ADJ_PROP_SENSITIVE + 1];
static guint adj_value_changed_signal;

struct _Adjustment {
    GObject parent;
    double value;
    double lower;
    double upper;
    gboolean sensitive;
};
G_DEFINE_TYPE(Adjustment, adjustment, G_TYPE_OBJECT)
static void adjustment_set_property(GObject *object, guint prop_id, const GValue *value, GParamSpec *pspec)
{
    Adjustment *adj = (Adjustment *)object;
    switch (prop_id) {
    case ADJ_PROP_VALUE: {
        double v = g_value_get_double(value);
        if (v != adj->value) {
            adj->value = v;
            g_signal_emit(adj, adj_value_changed_signal, 0);
        } else {
            adj->value = v;
        }
        break;
    }
    case ADJ_PROP_SENSITIVE:
        adj->sensitive = g_value_get_boolean(value);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    }
}
static void adjustment_get_property(GObject *object, guint prop_id, GValue *value, GParamSpec *pspec)
{
    Adjustment *adj = (Adjustment *)object;
    switch (prop_id) {
    case ADJ_PROP_VALUE:
        g_value_set_double(value, adj->value);
        break;
    case ADJ_PROP_SENSITIVE:
        g_value_set_boolean(value, adj->sensitive);
        break;
    default:
        G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
    }
}
static void adjustment_class_init(AdjustmentClass *klass)
{
    GObjectClass *oc = G_OBJECT_CLASS(klass);
    oc->set_property = adjustment_set_property;
    oc->get_property = adjustment_get_property;
    adj_props[ADJ_PROP_VALUE] = g_param_spec_double("value", NULL, NULL, -1e9, 1e9, 0, G_PARAM_READWRITE);
    adj_props[ADJ_PROP_SENSITIVE] = g_param_spec_boolean("sensitive", NULL, NULL, TRUE, G_PARAM_READWRITE);
    g_object_class_install_properties(oc, ADJ_PROP_SENSITIVE + 1, adj_props);
    adj_value_changed_signal = g_signal_new("value-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                            0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void adjustment_init(Adjustment *adj)
{
    adj->value = 0;
    adj->sensitive = TRUE;
}

static GSettings *test_settings;
static GtkAdjustment *last_adjustment;
static GSettings *andesite_settings(void)
{
    return test_settings;
}
static GtkAdjustment *gtk_adjustment_new(double value, double lower, double upper,
                                         double step, double page, double page_size)
{
    (void)step;
    (void)page;
    (void)page_size;
    Adjustment *adj = g_object_new(adjustment_get_type(), "value", value, "sensitive", TRUE, NULL);
    adj->lower = lower;
    adj->upper = upper;
    last_adjustment = adj;
    return adj;
}
static double gtk_adjustment_get_value(GtkAdjustment *adjustment)
{
    return adjustment->value;
}
static void gtk_adjustment_set_value(GtkAdjustment *adjustment, double value)
{
    g_object_set(G_OBJECT(adjustment), "value", value, NULL);
}
static GtkWidget *adw_action_row_new(void)
{
    return widget_new();
}
static GtkWidget *gtk_scale_new(int orientation, GtkAdjustment *adjustment)
{
    (void)orientation;
    (void)adjustment;
    return widget_new();
}
static void row_text(gpointer row, const char *title, const char *subtitle)
{
    (void)row;
    (void)title;
    (void)subtitle;
}
static void gtk_widget_set_size_request(GtkWidget *widget, int width, int height)
{
    (void)widget;
    (void)width;
    (void)height;
}
static void gtk_widget_set_valign(GtkWidget *widget, int align)
{
    (void)widget;
    (void)align;
}
static void gtk_accessible_update_property(GtkAccessible *accessible, int property, ...)
{
    (void)accessible;
    (void)property;
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *widget)
{
    (void)row;
    (void)widget;
}
static GtkWidget *gtk_image_new_from_icon_name(const char *name)
{
    (void)name;
    return widget_new();
}
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    (void)group;
    (void)row;
}

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_ACCESSIBLE(w) ((GtkAccessible *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define GTK_ORIENTATION_HORIZONTAL 0
#define GTK_ALIGN_CENTER 3
#define GTK_ACCESSIBLE_PROPERTY_LABEL 1

/* Capture the debounce interval actually requested by the extracted slider
 * implementation, not wall-clock delivery on a busy test runner. */
static guint timer_requests, max_requested_delay;
static guint slider_test_timeout_add(guint milliseconds, GSourceFunc function, gpointer data)
{
    timer_requests++;
    max_requested_delay = MAX(max_requested_delay, milliseconds);
    return g_timeout_add(milliseconds, function, data);
}
#define g_timeout_add slider_test_timeout_add
"""

MAIN = r"""
#undef g_timeout_add
#define MAX_SLIDER_DELAY_MS 400
static int changes_int;
static int changes_double;

static void changed_int(GSettings *settings, const char *key, gpointer data)
{
    (void)settings;
    (void)key;
    (*(int *)data)++;
}
static void changed_double(GSettings *settings, const char *key, gpointer data)
{
    (void)settings;
    (void)key;
    (*(int *)data)++;
}
static void pump(int milliseconds)
{
    gint64 end = g_get_monotonic_time() + (gint64)milliseconds * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}
static gboolean wait_change(int *changes, int before, int timeout_ms)
{
    gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
    while (*changes == before && g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
    return *changes != before;
}
#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s\n", message); \
        return 1; \
    } \
} while (0)

int main(void)
{
    test_settings = g_settings_new("org.andesite.slider-test");
    g_signal_connect(test_settings, "changed::int-key", G_CALLBACK(changed_int), &changes_int);
    g_signal_connect(test_settings, "changed::double-key", G_CALLBACK(changed_double), &changes_double);
    AdwPreferencesGroup *group = (AdwPreferencesGroup *)widget_new();
    g_settings_reset(test_settings, "int-key");
    g_settings_reset(test_settings, "double-key");

    GtkWidget *row = row_slider(group, "Int", NULL, "int-key", 0, 100, 1, NULL, NULL);
    GtkAdjustment *adjustment = last_adjustment;
    CHECK(fabs(gtk_adjustment_get_value(adjustment) - 10.0) < 1e-9,
          "initial int setting did not reach the slider");
    int before = changes_int;
    timer_requests = max_requested_delay = 0;
    for (int i = 0; i < 20; i++)
        gtk_adjustment_set_value(adjustment, (double)(20 + i));
    CHECK(timer_requests > 0 && max_requested_delay > 0 && max_requested_delay < MAX_SLIDER_DELAY_MS,
          "int slider requested an excessive or missing debounce interval");
    CHECK(wait_change(&changes_int, before, 1000),
          "int slider did not commit within the event wait");
    pump(20);
    if (changes_int - before != 1) {
        fprintf(stderr, "an int slider burst committed %d times, expected 1\n", changes_int - before);
        return 1;
    }
    CHECK(g_settings_get_int(test_settings, "int-key") == 39, "int slider did not commit its final value");

    before = changes_int;
    gtk_adjustment_set_value(adjustment, 77);
    g_object_unref(row);
    CHECK(g_settings_get_int(test_settings, "int-key") == 77, "a pending slider value was not flushed on destroy");
    pump(150);
    CHECK(changes_int - before == 1, "flushing on destroy wrote extra commits");

    before = changes_int;
    row = row_slider(group, "Int 2", NULL, "int-key", 0, 100, 1, NULL, NULL);
    adjustment = last_adjustment;
    CHECK(fabs(gtk_adjustment_get_value(adjustment) - 77.0) < 1e-9,
          "slider did not pick up the existing setting");
    g_settings_set_int(test_settings, "int-key", 42);
    pump(10);
    CHECK(fabs(gtk_adjustment_get_value(adjustment) - 42.0) < 1e-9,
          "an external int setting change did not move the slider");
    pump(150);
    CHECK(changes_int - before == 1, "external int sync caused an extra GSettings commit");
    g_object_unref(row);

    before = changes_int;
    row = row_slider(group, "Int pending", NULL, "int-key", 0, 100, 1, NULL, NULL);
    adjustment = last_adjustment;
    gtk_adjustment_set_value(adjustment, 88);
    g_settings_set_int(test_settings, "int-key", 55);
    pump(150);
    CHECK(g_settings_get_int(test_settings, "int-key") == 55,
          "a pending slider commit overwrote an external setting change");
    CHECK(fabs(gtk_adjustment_get_value(adjustment) - 55.0) < 1e-9,
          "an external change did not cancel the pending slider value");
    CHECK(changes_int - before == 1, "cancelling a pending commit caused extra writes");
    g_object_unref(row);

    row = row_slider(group, "Double", NULL, "double-key", 0.0, 2.0, 0.01, NULL, NULL);
    adjustment = last_adjustment;
    CHECK(fabs(gtk_adjustment_get_value(adjustment) - 1.0) < 1e-9,
          "initial double setting did not reach the slider");
    before = changes_double;
    timer_requests = max_requested_delay = 0;
    for (int i = 0; i < 20; i++)
        gtk_adjustment_set_value(adjustment, 0.80 + i * 0.01);
    CHECK(timer_requests > 0 && max_requested_delay > 0 && max_requested_delay < MAX_SLIDER_DELAY_MS,
          "double slider requested an excessive or missing debounce interval");
    CHECK(wait_change(&changes_double, before, 1000),
          "double slider did not commit within the event wait");
    pump(20);
    if (changes_double - before != 1) {
        fprintf(stderr, "a double slider burst committed %d times, expected 1\n", changes_double - before);
        return 1;
    }
    CHECK(fabs(g_settings_get_double(test_settings, "double-key") - (0.80 + 19 * 0.01)) < 1e-9,
          "double slider did not commit its final value");
    g_object_unref(row);

    g_settings_set_double(test_settings, "double-key", 1.75);
    pump(10);
    before = changes_double;
    row = row_slider(group, "Double 2", NULL, "double-key", 0.0, 2.0, 0.01, NULL, NULL);
    adjustment = last_adjustment;
    CHECK(fabs(gtk_adjustment_get_value(adjustment) - 1.75) < 1e-9,
          "a later slider did not pick up the external double setting");
    pump(150);
    CHECK(changes_double - before == 0, "initial sync of an external setting wrote back");
    g_object_unref(row);

    g_object_unref(group);
    g_object_unref(test_settings);
    puts("slider commits: ok");
    return 0;
}
"""


class SliderCommit(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config") and shutil.which("glib-compile-schemas")):
            raise unittest.SkipTest("needs cc, pkg-config and glib-compile-schemas")
        probe = subprocess.run(["pkg-config", "--exists", "gio-2.0"])
        if probe.returncode:
            raise unittest.SkipTest("needs the GIO development files")
        source = PAGE.read_text()
        start = source.index("#define SLIDER_COMMIT_MS") if "#define SLIDER_COMMIT_MS" in source else source.index("static gboolean int_get")
        end = source.index("/* --- Bound to andesited")
        cls.tmp = tempfile.TemporaryDirectory()
        root = Path(cls.tmp.name)
        schema = root / "org.andesite.slider-test.gschema.xml"
        schema.write_text(SCHEMA)
        subprocess.run(["glib-compile-schemas", "--strict", "--targetdir", str(root), str(root)],
                       check=True, timeout=30)
        harness = root / "slider-commit.c"
        cls.binary = root / "slider-commit"
        harness.write_text(STUBS + source[start:end] + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
                        "-o", str(cls.binary), str(harness), *flags, "-lm"], check=True, timeout=30)
        cls.env = dict(os.environ, GSETTINGS_SCHEMA_DIR=str(root), GSETTINGS_BACKEND="memory",
                       HOME=str(root), XDG_CONFIG_HOME=str(root / "config"))

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_burst_commits_once_and_external_changes_sync(self):
        result = subprocess.run([str(self.binary)], env=self.env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
