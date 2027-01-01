"""Exercise the Display brightness slider without GTK: one call after a drag."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-display.c"

STUBS = r"""
#include <gio/gio.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct _Range Range;
typedef Range GtkWidget;
typedef Range GtkRange;
typedef struct { GObjectClass parent_class; } RangeClass;
struct _Range {
    GObject parent;
    double value;
    guint flags;
    gboolean visible;
};
G_DEFINE_TYPE(Range, range, G_TYPE_OBJECT)
static guint range_value_changed_signal;
static guint range_destroy_signal;
static void range_class_init(RangeClass *klass)
{
    range_value_changed_signal = g_signal_new("value-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                              0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    g_signal_new("unmap", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    range_destroy_signal = g_signal_new("destroy", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                        0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void range_init(Range *range)
{
    (void)range;
}

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_RANGE(w) ((GtkRange *)(w))
#define GTK_STATE_FLAG_ACTIVE (1u << 0)

#define ADW_TYPE_ACTION_ROW G_TYPE_OBJECT
static GtkWidget *gtk_widget_get_ancestor(GtkWidget *widget, GType type)
{
    return widget;
}

static guint gtk_widget_get_state_flags(GtkWidget *widget)
{
    return widget->flags;
}
static void gtk_widget_set_visible(GtkWidget *widget, gboolean visible)
{
    if (widget)
        widget->visible = visible;
}
static double gtk_range_get_value(GtkRange *range)
{
    return range->value;
}
static void gtk_range_set_value(GtkRange *range, double value)
{
    if (range->value != value) {
        range->value = value;
        g_signal_emit(range, range_value_changed_signal, 0);
    }
}

static gboolean backlight_available = TRUE;
static double backlight_value = 0.5;
static gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback)
{
    (void)iface;
    (void)prop;
    (void)fallback;
    return backlight_available;
}
static double andesite_get_double(const char *iface, const char *prop, double fallback)
{
    (void)iface;
    (void)prop;
    (void)fallback;
    return backlight_value;
}

static int run_calls;
static char last_iface[64];
static char last_method[64];
static double last_value;
static void andesite_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    (void)widget;
    (void)reason;
    double value = 0;
    g_variant_get(params, "(d)", &value);
    g_variant_unref(g_variant_ref_sink(params));
    run_calls++;
    g_strlcpy(last_iface, iface, sizeof last_iface);
    g_strlcpy(last_method, method, sizeof last_method);
    last_value = value;
}
"""

MAIN = r"""
static void pump(int milliseconds)
{
    gint64 end = g_get_monotonic_time() + (gint64)milliseconds * 1000;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    }
}

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s\n", message); \
        return 1; \
    } \
} while (0)

int main(void)
{
    Range *range = g_object_new(range_get_type(), NULL);
    range->value = 0.10;
    range->flags = GTK_STATE_FLAG_ACTIVE;
    brightness_bind(range);

    for (int i = 0; i < 50; i++)
        gtk_range_set_value(range, 0.10 + i * 0.01);
    CHECK(run_calls == 0, "brightness drag sent SetBrightness before the coalescing timer");
    pump(300);
    if (run_calls != 1) {
        fprintf(stderr, "a 50-step brightness drag sent %d SetBrightness calls, expected 1\n", run_calls);
        return 1;
    }
    CHECK(g_str_equal(last_iface, "Backlight") && g_str_equal(last_method, "SetBrightness"),
          "brightness slider called the wrong D-Bus method");
    CHECK(fabs(last_value - 0.59) < 1e-9, "brightness slider did not send its final value");

    int before = run_calls;
    gtk_range_set_value(range, 0.77);
    CHECK(run_calls == before, "brightness slider sent before the timer after a fresh change");
    g_signal_emit(range, range_destroy_signal, 0);
    CHECK(run_calls == before + 1, "a pending brightness value was not flushed on destroy");
    CHECK(fabs(last_value - 0.77) < 1e-9, "brightness destroy flushed the wrong value");
    pump(200);
    CHECK(run_calls == before + 1, "a destroyed brightness slider sent extra calls");
    g_object_unref(range);

    before = run_calls;
    range = g_object_new(range_get_type(), NULL);
    range->value = 0.20;
    range->flags = GTK_STATE_FLAG_ACTIVE;
    brightness_bind(range);
    gtk_range_set_value(range, 0.88);
    range->flags = 0;
    backlight_value = 0.42;
    update_brightness(range);
    CHECK(fabs(gtk_range_get_value(range) - 0.42) < 1e-9, "external brightness did not move the slider");
    pump(300);
    CHECK(run_calls == before, "an external brightness change did not cancel the pending drag");
    CHECK(fabs(last_value - 0.77) < 1e-9, "external brightness cancellation sent a value");
    g_signal_emit(range, range_destroy_signal, 0);
    g_object_unref(range);
    pump(100);
    CHECK(run_calls == before, "destroying an idle brightness slider sent a call");

    puts("brightness commits: ok");
    return 0;
}
"""


class BrightnessCommit(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        probe = subprocess.run(["pkg-config", "--exists", "gio-2.0"])
        if probe.returncode:
            raise unittest.SkipTest("needs the GIO development files")
        source = PAGE.read_text()
        start = source.index("#define BRIGHTNESS_COMMIT_MS")
        end = source.index("static void on_schedule")
        cls.tmp = tempfile.TemporaryDirectory()
        root = Path(cls.tmp.name)
        harness = root / "brightness-commit.c"
        cls.binary = root / "brightness-commit"
        harness.write_text(STUBS + source[start:end] + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
                        "-o", str(cls.binary), str(harness), *flags, "-lm"], check=True, timeout=30)
        cls.env = dict(os.environ, GSETTINGS_BACKEND="memory")

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_brightness_drag_coalesces_and_flushes_on_destroy(self):
        result = subprocess.run([str(self.binary)], env=self.env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
