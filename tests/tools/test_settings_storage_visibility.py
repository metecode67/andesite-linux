"""Check that the Settings Storage page only reads while mapped and refreshes on return."""
import shlex
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-storage.c"

STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct _TestWidget TestWidget;
typedef TestWidget GtkWidget;
typedef TestWidget AdwPreferencesPage;
typedef TestWidget AdwPreferencesGroup;
typedef TestWidget AdwPreferencesRow;
typedef TestWidget AdwActionRow;
typedef TestWidget GtkButton;
typedef TestWidget GtkBox;
typedef TestWidget GtkLabel;
typedef TestWidget GtkImage;
typedef TestWidget GtkLevelBar;

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define ADW_PREFERENCES_PAGE(w) ((AdwPreferencesPage *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define GTK_BOX(w) ((GtkBox *)(w))
#define GTK_LEVEL_BAR(w) ((GtkLevelBar *)(w))
#define ADW_TYPE_PREFERENCES_PAGE (test_widget_get_type())
#define GTK_ORIENTATION_VERTICAL 1
#define GTK_ALIGN_CENTER 0

typedef void (*AndesiteSignalFunc)(GVariant *params, gpointer user_data);

struct _TestWidget {
    GObject parent_instance;
    const char *kind;
    char *title;
    char *subtitle;
    char *label;
    TestWidget *parent_widget;
    GPtrArray *groups;
    GPtrArray *rows;
    GPtrArray *prefixes;
    GPtrArray *suffixes;
    GPtrArray *children;
    gboolean sensitive;
};
typedef struct { GObjectClass parent_class; } TestWidgetClass;
G_DEFINE_TYPE(TestWidget, test_widget, G_TYPE_OBJECT)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

static void test_widget_finalize(GObject *object)
{
    TestWidget *w = (TestWidget *)object;
    g_free(w->title);
    g_free(w->subtitle);
    g_free(w->label);
    g_ptr_array_unref(w->groups);
    g_ptr_array_unref(w->rows);
    g_ptr_array_unref(w->prefixes);
    g_ptr_array_unref(w->suffixes);
    g_ptr_array_unref(w->children);
    G_OBJECT_CLASS(test_widget_parent_class)->finalize(object);
}

static void test_widget_class_init(TestWidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = test_widget_finalize;
    g_signal_new("map", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                 NULL, NULL, NULL, G_TYPE_NONE, 0);
    g_signal_new("unmap", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                 NULL, NULL, NULL, G_TYPE_NONE, 0);
    g_signal_new("clicked", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                 NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void test_widget_init(TestWidget *w)
{
    w->kind = "widget";
    w->sensitive = TRUE;
    w->groups = g_ptr_array_new_with_free_func(g_object_unref);
    w->rows = g_ptr_array_new_with_free_func(g_object_unref);
    w->prefixes = g_ptr_array_new_with_free_func(g_object_unref);
    w->suffixes = g_ptr_array_new_with_free_func(g_object_unref);
    w->children = g_ptr_array_new_with_free_func(g_object_unref);
}

static TestWidget *widget_new(const char *kind)
{
    TestWidget *w = g_object_new(test_widget_get_type(), NULL);
    w->kind = kind;
    return w;
}

static AdwPreferencesPage *page_new(void) { return (AdwPreferencesPage *)widget_new("page"); }
static GtkWidget *flat_button(const char *what, const char *tooltip, gboolean is_icon)
{
    (void)tooltip;
    (void)is_icon;
    TestWidget *b = widget_new("button");
    b->label = g_strdup(what);
    return (GtkWidget *)b;
}
static char *format_size(guint64 bytes) { return g_format_size_full(bytes, G_FORMAT_SIZE_IEC_UNITS); }

static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)description;
    TestWidget *group = widget_new("group");
    group->title = g_strdup(title ? title : "");
    group->parent_widget = (TestWidget *)page;
    g_ptr_array_add(((TestWidget *)page)->groups, group);
    return (AdwPreferencesGroup *)group;
}

static void adw_preferences_page_remove(AdwPreferencesPage *page, AdwPreferencesGroup *group)
{
    TestWidget *p = (TestWidget *)page;
    for (guint i = 0; i < p->groups->len; i++)
        if (p->groups->pdata[i] == group) {
            g_ptr_array_remove_index(p->groups, i);
            return;
        }
}

static GtkWidget *adw_action_row_new(void) { return (GtkWidget *)widget_new("row"); }
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean use_markup)
{
    (void)row;
    (void)use_markup;
}
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title)
{
    TestWidget *w = (TestWidget *)row;
    g_free(w->title);
    w->title = g_strdup(title);
}
static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle)
{
    TestWidget *w = (TestWidget *)row;
    g_free(w->subtitle);
    w->subtitle = g_strdup(subtitle);
}
static void adw_action_row_add_prefix(AdwActionRow *row, GtkWidget *child)
{
    TestWidget *w = (TestWidget *)row;
    ((TestWidget *)child)->parent_widget = w;
    g_ptr_array_add(w->prefixes, child);
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *child)
{
    TestWidget *w = (TestWidget *)row;
    ((TestWidget *)child)->parent_widget = w;
    g_ptr_array_add(w->suffixes, child);
}
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    TestWidget *g = (TestWidget *)group;
    ((TestWidget *)row)->parent_widget = g;
    g_ptr_array_add(g->rows, row);
}

static GtkWidget *gtk_box_new(int orientation, int spacing)
{
    (void)orientation;
    (void)spacing;
    return (GtkWidget *)widget_new("box");
}
static void gtk_box_append(GtkBox *box, GtkWidget *child)
{
    TestWidget *b = (TestWidget *)box;
    ((TestWidget *)child)->parent_widget = b;
    g_ptr_array_add(b->children, child);
}
static GtkWidget *gtk_label_new(const char *text)
{
    TestWidget *w = widget_new("label");
    w->label = g_strdup(text);
    return (GtkWidget *)w;
}
static GtkWidget *gtk_image_new_from_icon_name(const char *icon)
{
    TestWidget *w = widget_new("image");
    w->label = g_strdup(icon);
    return (GtkWidget *)w;
}
static GtkWidget *gtk_level_bar_new(void) { return (GtkWidget *)widget_new("levelbar"); }
static void gtk_level_bar_set_value(GtkLevelBar *bar, double value)
{
    (void)bar;
    (void)value;
}
static void gtk_widget_add_css_class(GtkWidget *widget, const char *name)
{
    (void)widget;
    (void)name;
}
static void gtk_widget_set_valign(GtkWidget *widget, int align)
{
    (void)widget;
    (void)align;
}
static void gtk_widget_set_size_request(GtkWidget *widget, int width, int height)
{
    (void)widget;
    (void)width;
    (void)height;
}
static void gtk_widget_set_sensitive(GtkWidget *widget, gboolean sensitive)
{
    ((TestWidget *)widget)->sensitive = sensitive;
}
static GtkWidget *gtk_widget_get_ancestor(GtkWidget *widget, GType type)
{
    (void)type;
    for (TestWidget *p = widget ? ((TestWidget *)widget)->parent_widget : NULL; p; p = p->parent_widget)
        if (g_str_equal(p->kind, "page"))
            return (GtkWidget *)p;
    return NULL;
}

static const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *s = NULL;
    return g_variant_lookup(dict, key, "&s", &s) ? s : "";
}
static gboolean andesite_dict_bool(GVariant *dict, const char *key)
{
    gboolean b = FALSE;
    g_variant_lookup(dict, key, "b", &b);
    return b;
}
static guint64 andesite_dict_uint(GVariant *dict, const char *key)
{
    g_autoptr(GVariant) v = g_variant_lookup_value(dict, key, NULL);
    if (!v)
        return 0;
    switch (g_variant_classify(v)) {
    case G_VARIANT_CLASS_BYTE:   return g_variant_get_byte(v);
    case G_VARIANT_CLASS_UINT16: return g_variant_get_uint16(v);
    case G_VARIANT_CLASS_UINT32: return g_variant_get_uint32(v);
    case G_VARIANT_CLASS_UINT64: return g_variant_get_uint64(v);
    case G_VARIANT_CLASS_INT16:  return MAX(0, g_variant_get_int16(v));
    case G_VARIANT_CLASS_INT32:  return MAX(0, g_variant_get_int32(v));
    case G_VARIANT_CLASS_INT64:  return MAX(0, g_variant_get_int64(v));
    default: return 0;
    }
}

typedef struct {
    char *method;
    GCancellable *cancellable;
    GAsyncReadyCallback callback;
    gpointer user_data;
    gboolean completed;
} Pending;

typedef struct { GVariant *reply; GError *error; } TestResult;
typedef struct {
    char *signal;
    AndesiteSignalFunc fn;
    gpointer data;
    GWeakRef lifetime;
} Subscription;

static GPtrArray *calls;
static GPtrArray *subscriptions;

static void pending_free(gpointer p)
{
    Pending *call = p;
    g_free(call->method);
    g_clear_object(&call->cancellable);
    g_free(call);
}
static void subscription_free(gpointer p)
{
    Subscription *sub = p;
    g_free(sub->signal);
    g_weak_ref_clear(&sub->lifetime);
    g_free(sub);
}

static void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime,
                               AndesiteSignalFunc fn, gpointer user_data)
{
    (void)iface;
    Subscription *sub = g_new0(Subscription, 1);
    sub->signal = g_strdup(signal);
    sub->fn = fn;
    sub->data = user_data;
    g_weak_ref_init(&sub->lifetime, lifetime);
    g_ptr_array_add(subscriptions, sub);
}

static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    (void)iface;
    (void)reason;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    Pending *call = g_new0(Pending, 1);
    call->method = g_strdup(method);
    call->cancellable = cancellable ? g_object_ref(cancellable) : NULL;
    call->callback = callback;
    call->user_data = user_data;
    g_ptr_array_add(calls, call);
}

static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    TestResult *r = (TestResult *)result;
    if (r->error) {
        if (error)
            *error = g_error_copy(r->error);
        return NULL;
    }
    return r->reply ? g_variant_ref(r->reply) : NULL;
}

static char *andesite_error_text(const GError *error)
{
    if (!error || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return NULL;
    return g_strdup(error->message);
}
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    (void)format;
}
static gboolean andesite_launch(const char *desktop_id, const char *uri)
{
    (void)desktop_id;
    (void)uri;
    return TRUE;
}

static void emit_volume_signal(const char *signal)
{
    for (guint i = 0; i < subscriptions->len; i++) {
        Subscription *sub = subscriptions->pdata[i];
        if (!g_str_equal(sub->signal, signal))
            continue;
        g_autoptr(GObject) object = g_weak_ref_get(&sub->lifetime);
        if (object)
            sub->fn(NULL, sub->data);
    }
}

static void emit_widget_signal(GtkWidget *widget, const char *name)
{
    guint id = g_signal_lookup(name, G_OBJECT_TYPE(widget));
    g_signal_emit(widget, id, 0);
}

static void complete_call(guint index, GVariant *reply, const char *error_message)
{
    g_assert(index < calls->len);
    Pending *call = calls->pdata[index];
    if (call->completed)
        return;
    call->completed = TRUE;
    TestResult result = {0};
    if (reply)
        result.reply = g_variant_ref_sink(reply);
    if (error_message)
        result.error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, error_message);
    call->callback(NULL, (GAsyncResult *)&result, call->user_data);
    g_clear_pointer(&result.reply, g_variant_unref);
    g_clear_error(&result.error);
}

static gboolean complete_last_pending(GVariant *reply)
{
    for (guint i = calls->len; i > 0; i--) {
        Pending *call = calls->pdata[i - 1];
        if (!call->completed) {
            complete_call(i - 1, reply, NULL);
            return TRUE;
        }
    }
    return FALSE;
}

static GVariant *volume_reply(const char *label, const char *device, const char *mount, guint64 used)
{
    GVariantBuilder dict;
    g_variant_builder_init(&dict, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&dict, "{sv}", "drive", g_variant_new_string("USB Drive"));
    g_variant_builder_add(&dict, "{sv}", "device", g_variant_new_string(device));
    g_variant_builder_add(&dict, "{sv}", "label", g_variant_new_string(label));
    g_variant_builder_add(&dict, "{sv}", "mount_point", g_variant_new_string(mount));
    g_variant_builder_add(&dict, "{sv}", "fstype", g_variant_new_string("vfat"));
    g_variant_builder_add(&dict, "{sv}", "size", g_variant_new_uint64(G_GUINT64_CONSTANT(8000000000)));
    g_variant_builder_add(&dict, "{sv}", "used", g_variant_new_uint64(used));
    g_variant_builder_add(&dict, "{sv}", "removable", g_variant_new_boolean(TRUE));
    GVariant *volume = g_variant_ref_sink(g_variant_builder_end(&dict));

    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    g_variant_builder_add_value(&list, volume);
    GVariant *volumes = g_variant_builder_end(&list);
    GVariant *children[1] = { volumes };
    return g_variant_ref_sink(g_variant_new_tuple(children, 1));
}

static void print_rows(TestWidget *page, const char *prefix)
{
    guint n = 0;
    for (guint gi = 0; gi < page->groups->len; gi++) {
        TestWidget *group = page->groups->pdata[gi];
        for (guint ri = 0; ri < group->rows->len; ri++) {
            TestWidget *row = group->rows->pdata[ri];
            GString *text = g_string_new("");
            g_string_append_printf(text, "%s|%s|%s|",
                                   group->title ? group->title : "",
                                   row->title ? row->title : "",
                                   row->subtitle ? row->subtitle : "");
            gboolean first = TRUE;
            for (guint si = 0; si < row->suffixes->len; si++) {
                TestWidget *suffix = row->suffixes->pdata[si];
                if (!g_str_equal(suffix->kind, "button"))
                    continue;
                if (!first)
                    g_string_append_c(text, ',');
                g_string_append(text, suffix->label ? suffix->label : "");
                first = FALSE;
            }
            printf("%s%u=%s\n", prefix, n, text->str);
            g_string_free(text, TRUE);
            n++;
        }
    }
    printf("%snrows=%u\n", prefix, n);
}
"""

MAIN = r"""
static int scenario_initial(void)
{
    TestWidget *page = (TestWidget *)page_storage_new();
    printf("calls_new=%u\n", calls->len);
    emit_widget_signal((GtkWidget *)page, "map");
    printf("calls_first_map=%u\n", calls->len);
    complete_call(0, volume_reply("Old stick", "/dev/sdb1", "", 0), NULL);
    printf("calls_after_reply=%u\n", calls->len);
    print_rows(page, "row");
    return 0;
}

static int scenario_unmap_remap(void)
{
    TestWidget *page = (TestWidget *)page_storage_new();
    emit_widget_signal((GtkWidget *)page, "map");
    complete_call(0, volume_reply("Old stick", "/dev/sdb1", "", 0), NULL);
    emit_volume_signal("VolumeAdded");
    printf("calls_before_unmap=%u\n", calls->len);
    emit_widget_signal((GtkWidget *)page, "unmap");
    Pending *active = calls->pdata[1];
    printf("cancelled_at_unmap=%d\n", active->cancellable && g_cancellable_is_cancelled(active->cancellable) ? 1 : 0);
    complete_call(1, volume_reply("Stale stick", "/dev/sdc1", "/run/media/stale", 100), NULL);
    printf("calls_after_stale=%u\n", calls->len);
    print_rows(page, "stale");
    emit_widget_signal((GtkWidget *)page, "map");
    printf("calls_after_remap=%u\n", calls->len);
    complete_last_pending(volume_reply("New stick", "/dev/sdd1", "/run/media/new", 4096));
    printf("calls_after_new=%u\n", calls->len);
    print_rows(page, "row");
    return 0;
}

static int scenario_hidden_signals(void)
{
    TestWidget *page = (TestWidget *)page_storage_new();
    emit_widget_signal((GtkWidget *)page, "map");
    complete_call(0, volume_reply("Old stick", "/dev/sdb1", "", 0), NULL);
    emit_widget_signal((GtkWidget *)page, "unmap");
    emit_volume_signal("VolumeAdded");
    emit_volume_signal("VolumeRemoved");
    printf("calls_after_hidden_signals=%u\n", calls->len);
    print_rows(page, "hidden");
    emit_widget_signal((GtkWidget *)page, "map");
    printf("calls_after_remap=%u\n", calls->len);
    complete_last_pending(volume_reply("New stick", "/dev/sdd1", "/run/media/new", 4096));
    printf("calls_after_new=%u\n", calls->len);
    print_rows(page, "row");
    return 0;
}

int main(int argc, char **argv)
{
    calls = g_ptr_array_new_with_free_func(pending_free);
    subscriptions = g_ptr_array_new_with_free_func(subscription_free);
    if (argc != 2)
        return 2;
    if (g_str_equal(argv[1], "initial"))
        return scenario_initial();
    if (g_str_equal(argv[1], "unmap-remap"))
        return scenario_unmap_remap();
    if (g_str_equal(argv[1], "hidden-signals"))
        return scenario_hidden_signals();
    return 2;
}
"""


class SettingsStorageVisibility(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-storage.")
        root = Path(cls.tmp.name)
        page = PAGE.read_text().replace('#include "settings.h"\n', "", 1)
        harness = root / "storage.c"
        harness.write_text(STUBS + "\n" + page + "\n" + MAIN)
        cls.binary = root / "storage"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Storage settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_harness(self, *args):
        result = subprocess.run([str(self.binary), *args], text=True,
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return dict(line.split("=", 1) for line in result.stdout.splitlines())

    def test_initial_map_loads_once(self):
        out = self.run_harness("initial")
        self.assertEqual(out["calls_new"], "1")
        self.assertEqual(out["calls_first_map"], "1")
        self.assertEqual(out["calls_after_reply"], "1")
        self.assertEqual(out["rownrows"], "1")
        row = out["row0"].split("|")
        self.assertEqual(row[1], "Old stick")
        self.assertIn("/dev/sdb1", row[2])
        self.assertEqual(row[3], "Connect")

    def test_unmap_cancels_read_and_suppresses_stale_answer(self):
        out = self.run_harness("unmap-remap")
        self.assertEqual(out["calls_before_unmap"], "2")
        self.assertEqual(out["cancelled_at_unmap"], "1")
        self.assertEqual(out["calls_after_stale"], "2")
        self.assertEqual(out["stalenrows"], "1")
        stale = out["stale0"].split("|")
        self.assertEqual(stale[1], "Old stick")
        self.assertNotIn("Stale stick", out["stale0"])
        self.assertEqual(out["calls_after_remap"], "3")
        self.assertEqual(out["calls_after_new"], "3")
        self.assertEqual(out["rownrows"], "1")
        row = out["row0"].split("|")
        self.assertEqual(row[1], "New stick")
        self.assertIn("/run/media/new", row[2])
        self.assertIn("media-eject-symbolic", row[3])

    def test_hidden_signals_wait_for_one_fresh_read_on_remap(self):
        out = self.run_harness("hidden-signals")
        self.assertEqual(out["calls_after_hidden_signals"], "1")
        self.assertEqual(out["hiddennrows"], "1")
        hidden = out["hidden0"].split("|")
        self.assertEqual(hidden[1], "Old stick")
        self.assertEqual(out["calls_after_remap"], "2")
        self.assertEqual(out["calls_after_new"], "2")
        self.assertEqual(out["rownrows"], "1")
        row = out["row0"].split("|")
        self.assertEqual(row[1], "New stick")
        self.assertIn("/run/media/new", row[2])
        self.assertIn("folder-open-symbolic", row[3])
        self.assertIn("media-eject-symbolic", row[3])


if __name__ == "__main__":
    unittest.main()
