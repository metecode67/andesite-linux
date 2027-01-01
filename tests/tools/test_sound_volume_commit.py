"""Exercise Settings Sound volume commits and delayed mixer echoes without GTK."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-sound.c"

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
typedef Widget GtkRange;
typedef Widget GtkToggleButton;
typedef Widget GtkCheckButton;
typedef Widget GtkButton;
typedef Widget GtkImage;
typedef Widget GtkAccessible;
typedef Widget AdwPreferencesRow;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwPreferencesPage;

struct _Widget {
    GObject parent;
    double value;
    gboolean active;
    gboolean visible;
    gboolean state_active;
    char *icon_name;
};
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)
static guint value_changed_sig, toggled_sig, unmap_sig, destroy_sig;

static void widget_finalize(GObject *object)
{
    Widget *widget = (Widget *)object;
    g_free(widget->icon_name);
    G_OBJECT_CLASS(widget_parent_class)->finalize(object);
}
static void widget_class_init(WidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = widget_finalize;
    value_changed_sig = g_signal_new("value-changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                                     0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    toggled_sig = g_signal_new("toggled", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                               0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    unmap_sig = g_signal_new("unmap", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                             0, NULL, NULL, NULL, G_TYPE_NONE, 0);
    destroy_sig = g_signal_new("destroy", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                               0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void widget_init(Widget *widget)
{
    widget->visible = TRUE;
}
static Widget *widget_new(void)
{
    return g_object_new(widget_get_type(), NULL);
}

#define GTK_WIDGET(w) ((Widget *)(w))
#define GTK_RANGE(w) ((Widget *)(w))
#define GTK_TOGGLE_BUTTON(w) ((Widget *)(w))
#define GTK_CHECK_BUTTON(w) ((Widget *)(w))
#define GTK_BUTTON(w) ((Widget *)(w))
#define GTK_ACCESSIBLE(w) ((Widget *)(w))
#define ADW_PREFERENCES_ROW(w) ((Widget *)(w))
#define ADW_ACTION_ROW(w) ((Widget *)(w))
#define GTK_ORIENTATION_HORIZONTAL 0
#define GTK_ALIGN_CENTER 0
#define GTK_ACCESSIBLE_PROPERTY_LABEL 0
#define GTK_STATE_FLAG_ACTIVE (1u << 0)

static Widget *last_scale, *last_mute, *last_check;

static GtkWidget *gtk_scale_new_with_range(int orientation, double min, double max, double step)
{
    (void)orientation; (void)min; (void)max; (void)step;
    last_scale = widget_new();
    return last_scale;
}
static GtkWidget *gtk_toggle_button_new(void)
{
    last_mute = widget_new();
    return last_mute;
}
static GtkWidget *gtk_check_button_new(void)
{
    last_check = widget_new();
    return last_check;
}
static GtkWidget *adw_action_row_new(void) { return widget_new(); }
static GtkWidget *gtk_image_new_from_icon_name(const char *name) { (void)name; return widget_new(); }
static double gtk_range_get_value(GtkRange *range) { return range->value; }
static void gtk_range_set_value(GtkRange *range, double value)
{
    if (range->value != value) {
        range->value = value;
        g_signal_emit(range, value_changed_sig, 0);
    }
}
static void gtk_toggle_button_set_active(GtkToggleButton *button, gboolean active)
{
    if (button->active != active) {
        button->active = active;
        g_signal_emit(button, toggled_sig, 0);
    } else {
        button->active = active;
    }
}
static gboolean gtk_toggle_button_get_active(GtkToggleButton *button) { return button->active; }
static void gtk_check_button_set_active(GtkCheckButton *check, gboolean active)
{
    if (check->active != active) {
        check->active = active;
        g_signal_emit(check, toggled_sig, 0);
    } else {
        check->active = active;
    }
}
static gboolean gtk_check_button_get_active(GtkCheckButton *check) { return check->active; }
static void gtk_check_button_set_group(GtkCheckButton *check, GtkCheckButton *group)
{
    (void)check; (void)group;
}
static void gtk_button_set_icon_name(GtkButton *button, const char *name)
{
    g_free(button->icon_name);
    button->icon_name = g_strdup(name);
}
static guint gtk_widget_get_state_flags(GtkWidget *widget)
{
    return widget->state_active ? GTK_STATE_FLAG_ACTIVE : 0;
}
static void gtk_widget_set_visible(GtkWidget *widget, gboolean visible) { widget->visible = visible; }
static void gtk_widget_set_valign(GtkWidget *widget, int align) { (void)widget; (void)align; }
static void gtk_widget_set_size_request(GtkWidget *widget, int width, int height)
{
    (void)widget; (void)width; (void)height;
}
static void gtk_widget_set_tooltip_text(GtkWidget *widget, const char *text)
{
    (void)widget; (void)text;
}
static void gtk_widget_add_css_class(GtkWidget *widget, const char *name)
{
    (void)widget; (void)name;
}
static void gtk_accessible_update_property(GtkAccessible *accessible, int property, ...)
{
    (void)accessible; (void)property;
}
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean markup)
{
    (void)row; (void)markup;
}
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title)
{
    (void)row; (void)title;
}
static void adw_action_row_add_prefix(AdwActionRow *row, GtkWidget *widget)
{
    (void)row; (void)widget;
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *widget)
{
    (void)row; (void)widget;
}
static void adw_action_row_set_activatable_widget(AdwActionRow *row, GtkWidget *widget)
{
    (void)row; (void)widget;
}
static AdwPreferencesPage *page_new(void) { return widget_new(); }
static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page; (void)title; (void)description;
    return widget_new();
}
static GtkWidget *row_switch(AdwPreferencesGroup *group, const char *title, const char *subtitle, const char *key)
{
    (void)group; (void)title; (void)subtitle; (void)key;
    return widget_new();
}
static void group_track(AdwPreferencesGroup *group, GtkWidget *row)
{
    GPtrArray *rows = g_object_get_data(G_OBJECT(group), "rows");
    if (!rows) {
        rows = g_ptr_array_new();
        g_object_set_data_full(G_OBJECT(group), "rows", rows, (GDestroyNotify)g_ptr_array_unref);
    }
    g_ptr_array_add(rows, row);
}
static void group_clear(AdwPreferencesGroup *group)
{
    GPtrArray *rows = g_object_get_data(G_OBJECT(group), "rows");
    if (rows)
        g_ptr_array_set_size(rows, 0);
}

typedef GObject AndesiteAudio;
typedef enum { ANDESITE_AUDIO_OUTPUT, ANDESITE_AUDIO_INPUT, ANDESITE_AUDIO_STREAM } AndesiteAudioKind;
typedef struct {
    guint id;
    char *name;
    char *icon;
    double volume;
    gboolean muted;
    gboolean is_default;
} AndesiteAudioNode;

typedef struct { GObject parent; } FakeAudio;
typedef struct { GObjectClass parent_class; } FakeAudioClass;
G_DEFINE_TYPE(FakeAudio, fake_audio, G_TYPE_OBJECT)
static void fake_audio_class_init(FakeAudioClass *klass)
{
    g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST,
                 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}
static void fake_audio_init(FakeAudio *audio) { (void)audio; }

static FakeAudio *fake;
static double fake_volume = 0.2;
static gboolean fake_muted, fake_default = TRUE;
static int set_volume_calls, set_muted_calls, set_default_calls;
static guint last_volume_id;
static double last_volume;

static AndesiteAudio *andesite_audio_get(void)
{
    if (!fake)
        fake = g_object_new(fake_audio_get_type(), NULL);
    return (AndesiteAudio *)fake;
}
static void node_free(gpointer data)
{
    AndesiteAudioNode *node = data;
    g_free(node->name);
    g_free(node->icon);
    g_free(node);
}
static GPtrArray *andesite_audio_list(AndesiteAudio *audio, AndesiteAudioKind kind)
{
    (void)audio;
    GPtrArray *list = g_ptr_array_new_with_free_func(node_free);
    if (kind == ANDESITE_AUDIO_OUTPUT) {
        AndesiteAudioNode *node = g_new0(AndesiteAudioNode, 1);
        node->id = 1;
        node->name = g_strdup("Built-in Speakers");
        node->icon = g_strdup("audio-speakers-symbolic");
        node->volume = fake_volume;
        node->muted = fake_muted;
        node->is_default = fake_default;
        g_ptr_array_add(list, node);
    }
    return list;
}
static void andesite_audio_set_volume(AndesiteAudio *audio, guint id, double volume)
{
    (void)audio;
    set_volume_calls++;
    last_volume_id = id;
    last_volume = volume;
}
static void andesite_audio_set_muted(AndesiteAudio *audio, guint id, gboolean muted)
{
    (void)audio; (void)id; (void)muted;
    set_muted_calls++;
}
static void andesite_audio_set_default(AndesiteAudio *audio, guint id)
{
    (void)audio; (void)id;
    set_default_calls++;
}
static const char *andesite_volume_icon(double volume, gboolean muted)
{
    return muted || volume <= 0 ? "audio-volume-muted-symbolic" : volume < 0.34 ? "audio-volume-low-symbolic" :
           volume < 0.67 ? "audio-volume-medium-symbolic" : "audio-volume-high-symbolic";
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
static void emit_changed(void)
{
    g_signal_emit_by_name(andesite_audio_get(), "changed");
}
#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s\n", message); \
        return 1; \
    } \
} while (0)

int main(void)
{
    fake_volume = 0.20;
    page_sound_new();
    CHECK(last_scale != NULL && last_mute != NULL, "Sound page did not create a volume slider");
    CHECK(fabs(last_scale->value - 0.20) < 1e-9, "initial volume did not reach the slider");

    int before = set_volume_calls;
    for (int i = 0; i < 20; i++)
        gtk_range_set_value(last_scale, 0.25 + i * 0.03);
    CHECK(set_volume_calls == before, "a volume change was sent before its commit window");
    pump(150);
    CHECK(set_volume_calls == before + 1, "20 immediate changes did not coalesce to one set_volume");
    CHECK(last_volume_id == 1 && fabs(last_volume - (0.25 + 19 * 0.03)) < 1e-6,
          "coalesced set_volume did not carry the last slider value");

    /* A delayed mixer echo must not move an active drag or erase its pending edit. */
    last_scale->state_active = TRUE;
    before = set_volume_calls;
    fake_volume = 0.20;
    fake_muted = TRUE;
    emit_changed();
    pump(20);
    CHECK(fabs(last_scale->value - 0.82) < 1e-6, "an old mixer echo overwrote an active drag");
    CHECK(last_mute->active, "mute state did not refresh during an active drag");
    CHECK(g_strcmp0(last_mute->icon_name, "audio-volume-muted-symbolic") == 0,
          "mute icon did not refresh during an active drag");
    CHECK(set_volume_calls == before, "handling a mixer echo sent a volume command");

    last_scale->state_active = FALSE;
    fake_volume = 0.82;
    fake_muted = FALSE;
    emit_changed();
    pump(20);
    CHECK(fabs(last_scale->value - 0.82) < 1e-6, "slider did not keep the accepted volume");

    fake_volume = 0.55;
    emit_changed();
    pump(20);
    CHECK(fabs(last_scale->value - 0.55) < 1e-6, "an external volume change did not reach the slider");

    /* A pending value is flushed once on unmap and once on destroy. */
    before = set_volume_calls;
    gtk_range_set_value(last_scale, 0.33);
    CHECK(set_volume_calls == before, "pending volume was sent immediately");
    g_signal_emit_by_name(last_scale, "unmap");
    CHECK(set_volume_calls == before + 1 && fabs(last_volume - 0.33) < 1e-6,
          "unmap did not flush the pending volume");
    pump(150);
    CHECK(set_volume_calls == before + 1, "the commit timer fired after the unmap flush");

    gtk_range_set_value(last_scale, 0.44);
    CHECK(set_volume_calls == before + 1, "pending volume was sent immediately after unmap");
    g_signal_emit_by_name(last_scale, "destroy");
    CHECK(set_volume_calls == before + 2 && fabs(last_volume - 0.44) < 1e-6,
          "destroy did not flush the pending volume");
    pump(150);
    CHECK(set_volume_calls == before + 2, "the commit timer fired after the destroy flush");

    puts("sound volume commit: ok");
    return 0;
}
"""


class SoundVolumeCommit(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-sound-volume.")
        root = Path(cls.tmp.name)
        page = PAGE.read_text()
        page = page.replace('#include "settings.h"\n', "", 1).replace("#include <audio.h>\n", "", 1)
        harness = root / "sound-volume.c"
        cls.binary = root / "sound-volume"
        harness.write_text(STUBS + page + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
             "-o", str(cls.binary), str(harness), *flags, "-lm"],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Sound settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_volume_commits_once_and_keeps_active_drag(self):
        result = subprocess.run([str(self.binary)], capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn("sound volume commit: ok", result.stdout)


if __name__ == "__main__":
    unittest.main()
