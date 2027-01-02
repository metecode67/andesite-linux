"""Exercise the Software Installed tab's package rows without GTK or a bus."""
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/software/installed.c"

STUBS = r"""
#include <glib.h>
#include <glib-object.h>
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

typedef struct _Widget Widget;
typedef Widget GtkWidget;
typedef Widget GtkDropDown;
typedef Widget GtkButton;
typedef Widget GtkLabel;
typedef Widget GtkImage;
typedef Widget GtkListBoxRow;
typedef Widget GtkAccessible;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwPreferencesRow;
typedef Widget AdwExpanderRow;

G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_BOX(w) ((GtkWidget *)(w))
#define GTK_DROP_DOWN(w) ((GtkDropDown *)(w))
#define GTK_BUTTON(w) ((GtkButton *)(w))
#define GTK_LABEL(w) ((GtkLabel *)(w))
#define GTK_LIST_BOX_ROW(w) ((GtkListBoxRow *)(w))
#define GTK_ACCESSIBLE(w) ((GtkAccessible *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_EXPANDER_ROW(w) ((AdwExpanderRow *)(w))
#define GTK_ORIENTATION_VERTICAL 1
#define GTK_ALIGN_END 2
#define GTK_ALIGN_CENTER 3
#define GTK_ACCESSIBLE_PROPERTY_LABEL 1

enum {
    WIDGET_BOX,
    WIDGET_GROUP,
    WIDGET_EXPANDER,
    WIDGET_ACTION,
    WIDGET_LABEL,
    WIDGET_BUTTON,
    WIDGET_IMAGE,
    WIDGET_DROPDOWN,
};

struct _Widget {
    GObject parent;
    int kind;
    GPtrArray *children;
    char *title;
    char *subtitle;
    char *text;
    gboolean expanded;
    guint selected;
    char signal[32];
    GCallback callback;
    gpointer callback_data;
};
typedef struct { GObjectClass parent_class; } WidgetClass;
G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)
static void widget_finalize(GObject *object)
{
    Widget *w = (Widget *)object;
    g_clear_pointer(&w->children, g_ptr_array_unref);
    g_free(w->title);
    g_free(w->subtitle);
    g_free(w->text);
    G_OBJECT_CLASS(widget_parent_class)->finalize(object);
}
static void widget_class_init(WidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = widget_finalize;
}
static void widget_init(Widget *w)
{
    w->children = g_ptr_array_new_with_free_func(g_object_unref);
}
static Widget *widget_new(int kind)
{
    Widget *w = g_object_new(widget_get_type(), NULL);
    w->kind = kind;
    return w;
}
static void add_child(Widget *parent, Widget *child)
{
    g_ptr_array_add(parent->children, child);
}
static void set_text(char **slot, const char *text)
{
    g_free(*slot);
    *slot = g_strdup(text ? text : "");
}

static GtkWidget *gtk_box_new(int orientation, int spacing)
{
    (void)orientation;
    (void)spacing;
    return (GtkWidget *)widget_new(WIDGET_BOX);
}
static void gtk_box_append(GtkWidget *box, GtkWidget *child)
{
    add_child((Widget *)box, (Widget *)child);
}
static GtkWidget *gtk_drop_down_new_from_strings(const char *const *strings)
{
    (void)strings;
    return (GtkWidget *)widget_new(WIDGET_DROPDOWN);
}
static guint gtk_drop_down_get_selected(GtkDropDown *dropdown)
{
    return ((Widget *)dropdown)->selected;
}
static void gtk_widget_set_halign(GtkWidget *widget, int align)
{
    (void)widget;
    (void)align;
}
static void gtk_accessible_update_property(GtkAccessible *accessible, int property, ...)
{
    (void)accessible;
    (void)property;
}
static GtkWidget *gtk_label_new(const char *text)
{
    Widget *w = widget_new(WIDGET_LABEL);
    w->text = g_strdup(text ? text : "");
    return (GtkWidget *)w;
}
static void gtk_widget_add_css_class(GtkWidget *widget, const char *css)
{
    (void)widget;
    (void)css;
}
static GtkWidget *gtk_button_new_with_label(const char *label)
{
    Widget *w = widget_new(WIDGET_BUTTON);
    w->text = g_strdup(label ? label : "");
    return (GtkWidget *)w;
}
static void gtk_widget_set_valign(GtkWidget *widget, int align)
{
    (void)widget;
    (void)align;
}
static GtkWidget *gtk_image_new_from_icon_name(const char *name)
{
    (void)name;
    return (GtkWidget *)widget_new(WIDGET_IMAGE);
}
static void gtk_list_box_row_set_activatable(GtkListBoxRow *row, gboolean activatable)
{
    (void)row;
    (void)activatable;
}
static GtkWidget *adw_action_row_new(void)
{
    return (GtkWidget *)widget_new(WIDGET_ACTION);
}
static GtkWidget *adw_preferences_group_new(void)
{
    return (GtkWidget *)widget_new(WIDGET_GROUP);
}
static GtkWidget *adw_expander_row_new(void)
{
    return (GtkWidget *)widget_new(WIDGET_EXPANDER);
}
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean use_markup)
{
    (void)row;
    (void)use_markup;
}
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title)
{
    set_text(&((Widget *)row)->title, title);
}
static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle)
{
    set_text(&((Widget *)row)->subtitle, subtitle);
}
static void adw_action_row_set_subtitle_lines(AdwActionRow *row, int lines)
{
    (void)row;
    (void)lines;
}
static void adw_expander_row_set_subtitle(AdwExpanderRow *row, const char *subtitle)
{
    set_text(&((Widget *)row)->subtitle, subtitle);
}
static void adw_action_row_add_prefix(AdwActionRow *row, GtkWidget *child)
{
    add_child((Widget *)row, (Widget *)child);
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *child)
{
    add_child((Widget *)row, (Widget *)child);
}
static void adw_expander_row_add_row(AdwExpanderRow *row, GtkWidget *child)
{
    add_child((Widget *)row, (Widget *)child);
}
static gboolean adw_expander_row_get_expanded(AdwExpanderRow *row)
{
    return ((Widget *)row)->expanded;
}
static void adw_expander_row_set_expanded(AdwExpanderRow *row, gboolean expanded)
{
    ((Widget *)row)->expanded = expanded;
}
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    add_child((Widget *)group, (Widget *)row);
}
static void adw_preferences_group_set_title(AdwPreferencesGroup *group, const char *title)
{
    set_text(&((Widget *)group)->title, title);
}
static void adw_preferences_group_set_description(AdwPreferencesGroup *group, const char *description)
{
    (void)group;
    (void)description;
}

static gulong widget_connect(void *instance, const char *signal, GCallback callback, gpointer data)
{
    Widget *w = instance;
    g_strlcpy(w->signal, signal, sizeof w->signal);
    w->callback = callback;
    w->callback_data = data;
    return 1;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    widget_connect((void *)(instance), (signal), (GCallback)(callback), (data))

static void widget_clear(GtkWidget *box)
{
    g_ptr_array_set_size(((Widget *)box)->children, 0);
}
static GtkWidget *page_scroller(GtkWidget *child, int width)
{
    (void)width;
    return child;
}

static void andesite_label(gpointer widget, const char *text)
{
    (void)widget;
    (void)text;
}
static void andesite_describe(gpointer widget, const char *text)
{
    (void)widget;
    (void)text;
}
static GtkWidget *app_icon(const char *icon, int size)
{
    (void)icon;
    (void)size;
    return (GtkWidget *)widget_new(WIDGET_IMAGE);
}
static void show_details(const char *package)
{
    (void)package;
}
static gboolean andesite_launch(const char *desktop_id, const char *uri)
{
    (void)desktop_id;
    (void)uri;
    return TRUE;
}
static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    (void)format;
}

typedef struct {
    char *package, *id, *name, *summary, *icon, *version;
    char **categories;
    gboolean installed, foreign;
    guint64 size;
} App;

static GPtrArray *test_apps;
static GPtrArray *store_apps(void)
{
    return test_apps;
}
static App *store_app_of(const char *package)
{
    for (guint i = 0; test_apps && i < test_apps->len; i++) {
        App *app = g_ptr_array_index(test_apps, i);
        if (g_str_equal(app->package, package))
            return app;
    }
    return NULL;
}
static const char *foreign_title(void)
{
    return "Debian 13";
}
static gboolean foreign_package(const char *package)
{
    return g_str_has_prefix(package, "debian-");
}

static const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *s = NULL;
    return g_variant_lookup(dict, key, "&s", &s) ? s : "";
}
static guint64 andesite_dict_uint(GVariant *dict, const char *key)
{
    g_autoptr(GVariant) v = g_variant_lookup_value(dict, key, NULL);
    if (!v)
        return 0;
    switch (g_variant_classify(v)) {
    case G_VARIANT_CLASS_UINT64:
        return g_variant_get_uint64(v);
    case G_VARIANT_CLASS_UINT32:
        return g_variant_get_uint32(v);
    case G_VARIANT_CLASS_INT64:
        return MAX(0, g_variant_get_int64(v));
    case G_VARIANT_CLASS_INT32:
        return MAX(0, g_variant_get_int32(v));
    default:
        return 0;
    }
}

typedef void (*AndesiteFunc)(gpointer);
static AndesiteFunc watch_fn;
static gpointer watch_data;
static void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    (void)lifetime;
    watch_fn = fn;
    watch_data = data;
    fn(data);
}

static GAsyncReadyCallback pending_callback;
static gpointer pending_data;
static GVariant *test_reply;
static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancellable, GAsyncReadyCallback callback, gpointer data)
{
    g_assert_cmpstr(iface, ==, "Packages");
    g_assert_cmpstr(method, ==, "ListInstalled");
    g_assert_null(params);
    g_assert_null(reason);
    g_assert_null(cancellable);
    pending_callback = callback;
    pending_data = data;
}
static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result;
    (void)error;
    return test_reply ? g_variant_ref(test_reply) : NULL;
}
static void deliver_list_installed(void)
{
    g_assert_nonnull(pending_callback);
    pending_callback(NULL, NULL, pending_data);
}
"""

MAIN = r"""
#define CHECK(condition, ...) do { \
    if (!(condition)) { \
        fprintf(stderr, __VA_ARGS__); \
        fputc('\n', stderr); \
        return 1; \
    } \
} while (0)

static Widget *child_at(GtkWidget *parent, guint index)
{
    return g_ptr_array_index(((Widget *)parent)->children, index);
}
static guint child_count(GtkWidget *parent)
{
    return ((Widget *)parent)->children->len;
}

static GVariant *make_reply(guint other, guint parts)
{
    GVariantBuilder top;
    g_variant_builder_init(&top, G_VARIANT_TYPE("(aa{sv})"));
    g_variant_builder_open(&top, G_VARIANT_TYPE("aa{sv}"));
    for (guint i = 0; i < other + parts; i++) {
        gboolean part = i >= other;
        guint n = part ? i - other : i;
        g_autofree char *name = part ? g_strdup_printf("debian-pkg-%03u", n)
                                     : g_strdup_printf("pkg-%03u", n);
        g_variant_builder_open(&top, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&top, "{sv}", "name", g_variant_new_string(name));
        g_variant_builder_add(&top, "{sv}", "summary", g_variant_new_string("Package summary"));
        g_variant_builder_add(&top, "{sv}", "size",
                              g_variant_new_uint64(((guint64)n + 1) * 1000000));
        g_variant_builder_close(&top);
    }
    g_variant_builder_close(&top);
    return g_variant_ref_sink(g_variant_builder_end(&top));
}

static GPtrArray *current_expanders(GtkWidget *holder)
{
    GPtrArray *expanders = g_ptr_array_new();
    for (guint i = 0; i < child_count(holder); i++) {
        Widget *group = child_at(holder, i);
        if (group->kind != WIDGET_GROUP)
            continue;
        for (guint j = 0; j < child_count((GtkWidget *)group); j++) {
            Widget *child = child_at((GtkWidget *)group, j);
            if (child->kind == WIDGET_EXPANDER)
                g_ptr_array_add(expanders, child);
        }
    }
    return expanders;
}

static void trigger_notify(Widget *widget)
{
    g_assert_nonnull(widget->callback);
    ((void (*)(Widget *, GParamSpec *, gpointer))widget->callback)(widget, NULL, widget->callback_data);
}

static gboolean expand(Widget *expander)
{
    if (!g_str_equal(expander->signal, "notify::expanded"))
        return FALSE;
    expander->expanded = TRUE;
    trigger_notify(expander);
    return TRUE;
}

static int check_rows(Widget *expander, guint count, const char *prefix)
{
    CHECK(child_count((GtkWidget *)expander) == count,
          "%s expander has %u rows, expected %u", prefix,
          child_count((GtkWidget *)expander), count);
    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    for (guint i = 0; i < count; i++) {
        Widget *row = child_at((GtkWidget *)expander, i);
        CHECK(row->kind == WIDGET_ACTION, "%s row %u is not an action row", prefix, i);
        CHECK(row->title && *row->title, "%s row %u has no title", prefix, i);
        CHECK(g_hash_table_add(seen, g_strdup(row->title)),
              "%s expander shows duplicate row %s", prefix, row->title);
    }
    for (guint i = 0; i < count; i++) {
        g_autofree char *name = g_strdup_printf("%s%03u", prefix, i);
        CHECK(g_hash_table_contains(seen, name), "%s expander is missing row %s", prefix, name);
    }
    g_autofree char *last = g_strdup_printf("%s%03u", prefix, count - 1);
    Widget *row = child_at((GtkWidget *)expander, count - 1);
    CHECK(g_str_equal(row->title, last), "%s expander is not sorted by name", prefix);
    return 0;
}

static void init_apps(void)
{
    test_apps = g_ptr_array_new();
    static App app = {
        .package = "fixture-app",
        .id = "fixture.desktop",
        .name = "Fixture App",
        .summary = "An installed app",
        .icon = "package-x-generic",
        .installed = TRUE,
        .size = 7,
    };
    g_ptr_array_add(test_apps, &app);
}

static gboolean start_installed(GtkWidget **page_out)
{
    test_reply = make_reply(300, 200);
    *page_out = installed_new();
    return TRUE;
}

int main(void)
{
    init_apps();
    GtkWidget *page = NULL;
    start_installed(&page);
    Installed *w = g_object_get_data(G_OBJECT(page), "installed");
    CHECK(w != NULL, "installed page was not created");

    gint64 before = g_get_monotonic_time();
    deliver_list_installed();
    gint64 after = g_get_monotonic_time();
    double fill_ms = (double)(after - before) / 1000.0;
    printf("fill_ms=%.3f\n", fill_ms);
    fflush(stdout);

    GPtrArray *expanders = current_expanders(w->holder);
    CHECK(expanders->len == 2, "expected 2 package expanders, got %u", expanders->len);
    Widget *other = g_ptr_array_index(expanders, 0);
    Widget *parts = g_ptr_array_index(expanders, 1);
    CHECK(g_str_equal(other->title, "System and Command Line"), "wrong first expander title: %s", other->title);
    CHECK(g_str_equal(parts->title, "Command Line and Libraries from Debian 13"),
          "wrong second expander title: %s", parts->title);
    CHECK(child_count((GtkWidget *)other) == 0,
          "collapsed expander built %u package rows before expanding",
          child_count((GtkWidget *)other));
    CHECK(child_count((GtkWidget *)parts) == 0,
          "collapsed Debian expander built %u package rows before expanding",
          child_count((GtkWidget *)parts));

    before = g_get_monotonic_time();
    CHECK(expand(other), "System and Command Line expander has no notify::expanded handler");
    CHECK(expand(parts), "Debian expander has no notify::expanded handler");
    after = g_get_monotonic_time();
    double expand_ms = (double)(after - before) / 1000.0;
    printf("expand_ms=%.3f\n", expand_ms);
    fflush(stdout);
    if (check_rows(other, 300, "pkg-") || check_rows(parts, 200, "debian-pkg-"))
        return 1;

    /* Collapsing and expanding again must not append the rows twice. */
    other->expanded = FALSE;
    trigger_notify(other);
    CHECK(expand(other) && child_count((GtkWidget *)other) == 300,
          "re-expanding changed the row count to %u", child_count((GtkWidget *)other));
    g_ptr_array_unref(expanders);

    /* A sort change rebuilds the expanders, still without package rows. */
    Widget *sort = (Widget *)w->sort;
    sort->selected = 1;
    trigger_notify(sort);
    expanders = current_expanders(w->holder);
    CHECK(expanders->len == 2, "sort change did not rebuild both expanders");
    other = g_ptr_array_index(expanders, 0);
    parts = g_ptr_array_index(expanders, 1);
    CHECK(child_count((GtkWidget *)other) == 0 && child_count((GtkWidget *)parts) == 0,
          "sort change built package rows while expanders were collapsed");
    before = g_get_monotonic_time();
    CHECK(expand(other), "sorted System and Command Line expander has no handler");
    after = g_get_monotonic_time();
    CHECK(child_count((GtkWidget *)other) == 300, "sorted expander has %u rows",
          child_count((GtkWidget *)other));
    Widget *first = child_at((GtkWidget *)other, 0);
    CHECK(g_str_equal(first->title, "pkg-299"), "size sort did not put pkg-299 first: %s", first->title);
    g_ptr_array_unref(expanders);

    /* Another ListInstalled reply rebuilds it collapsed as well. */
    g_assert_nonnull(watch_fn);
    watch_fn(watch_data);
    deliver_list_installed();
    expanders = current_expanders(w->holder);
    CHECK(expanders->len == 2, "ListInstalled reply did not rebuild both expanders");
    CHECK(child_count((GtkWidget *)g_ptr_array_index(expanders, 0)) == 0 &&
          child_count((GtkWidget *)g_ptr_array_index(expanders, 1)) == 0,
          "ListInstalled reply built package rows while expanders were collapsed");
    g_ptr_array_unref(expanders);

    g_object_unref(page);
    g_ptr_array_unref(test_apps);
    g_variant_unref(test_reply);
    return 0;
}
"""


class SoftwareInstalled(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "glib-2.0", "gobject-2.0", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs GLib, GObject and GIO development files")
        source = PAGE.read_text()
        if not source.startswith('#include "software.h"\n'):
            raise AssertionError("installed.c has an unexpected header")
        source = source.split("\n", 1)[1]
        cls.tmp = tempfile.TemporaryDirectory()
        root = Path(cls.tmp.name)
        harness = root / "software-installed.c"
        cls.binary = root / "software-installed"
        harness.write_text(STUBS + source + MAIN)
        flags = shlex.split(subprocess.check_output(
            ["pkg-config", "--cflags", "--libs", "glib-2.0", "gobject-2.0", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function",
                        "-Werror", "-o", str(cls.binary), str(harness), *flags],
                       check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def test_package_rows_are_lazy_and_expandable(self):
        result = subprocess.run([str(self.binary)], capture_output=True, text=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        timing = re.search(r"fill_ms=([0-9.]+)", result.stdout)
        expand = re.search(r"expand_ms=([0-9.]+)", result.stdout)
        self.assertIsNotNone(timing, result.stdout)
        self.assertIsNotNone(expand, result.stdout)
        self.assertGreater(float(timing.group(1)), 0)
        self.assertGreater(float(expand.group(1)), 0)


if __name__ == "__main__":
    unittest.main()
