"""Exercise the Settings Input fallback row for system keyboard layouts.

When keyboard-layouts is empty, page-input.c shows a "Same as the login screen"
row. The daemon stores Locale.KeyboardLayout and Locale.KeyboardVariant as
parallel comma-separated lists, so the row must decode and name each pair and
must follow Locale changes while the page exists.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PAGE = TOP / "src/shell/settings/page-input.c"
SCHEMA = TOP / "src/shell/data/org.andesite.desktop.gschema.xml"
XKB_RULES = Path("/usr/share/X11/xkb/rules/evdev.lst")

STUBS = r"""
#include <gio/gio.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PANGO_ELLIPSIZE_END 3
#define GTK_FILTER_CHANGE_DIFFERENT 1
#define G_LIST_MODEL(w) ((GListModel *)(w))

typedef struct _Widget Widget;
typedef struct { GObjectClass parent_class; } WidgetClass;

struct _Widget {
    GObject parent;
    char *title;
    char *subtitle;
    Widget *children[64];
    guint n_children;
};

G_DEFINE_TYPE(Widget, widget, G_TYPE_OBJECT)

static void widget_finalize(GObject *object)
{
    Widget *w = (Widget *)object;
    for (guint i = 0; i < w->n_children; i++)
        g_object_unref(w->children[i]);
    g_free(w->title);
    g_free(w->subtitle);
    G_OBJECT_CLASS(widget_parent_class)->finalize(object);
}

static void widget_class_init(WidgetClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = widget_finalize;
}

static void widget_init(Widget *w) { (void)w; }
static Widget *widget_new(void) { return g_object_new(widget_get_type(), NULL); }

typedef Widget GtkWidget;
typedef Widget GtkButton;
typedef Widget GtkLabel;
typedef Widget GtkEditable;
typedef Widget GtkSearchEntry;
typedef Widget GtkScrolledWindow;
typedef Widget GtkListView;
typedef Widget GtkSelectionModel;
typedef Widget GtkListItem;
typedef Widget GtkListItemFactory;
typedef Widget GtkSignalListItemFactory;
typedef Widget GtkFilter;
typedef Widget GtkFilterListModel;
typedef Widget GtkSingleSelection;
typedef Widget AdwDialog;
typedef Widget AdwPreferencesPage;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwActionRow;
typedef Widget AdwPreferencesRow;
typedef Widget AdwToolbarView;
typedef Widget AdwHeaderBar;
typedef int PangoEllipsizeMode;

G_DEFINE_AUTOPTR_CLEANUP_FUNC(AdwDialog, g_object_unref)

#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_LABEL(w) ((GtkLabel *)(w))
#define GTK_EDITABLE(w) ((GtkEditable *)(w))
#define GTK_SEARCH_ENTRY(w) ((GtkSearchEntry *)(w))
#define GTK_SCROLLED_WINDOW(w) ((GtkScrolledWindow *)(w))
#define GTK_LIST_VIEW(w) ((GtkListView *)(w))
#define GTK_SELECTION_MODEL(w) ((GtkSelectionModel *)(w))
#define GTK_FILTER(w) ((GtkFilter *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_HEADER_BAR(w) ((AdwHeaderBar *)(w))
#define ADW_TOOLBAR_VIEW(w) ((AdwToolbarView *)(w))

static Widget *groups[32];
static guint n_groups;

static AdwPreferencesPage *page_new(void)
{
    return (AdwPreferencesPage *)widget_new();
}

static AdwPreferencesGroup *group_new(AdwPreferencesPage *page, const char *title, const char *description)
{
    (void)page;
    Widget *group = widget_new();
    group->title = g_strdup(title ? title : "");
    group->subtitle = g_strdup(description);
    if (n_groups < G_N_ELEMENTS(groups))
        groups[n_groups++] = group;
    return (AdwPreferencesGroup *)group;
}

static void adw_preferences_group_set_header_suffix(AdwPreferencesGroup *group, GtkWidget *suffix)
{
    (void)group;
    (void)suffix;
}

static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row)
{
    (void)group;
    (void)row;
}

static void gtk_widget_add_css_class(GtkWidget *widget, const char *name)
{
    (void)widget;
    (void)name;
}

static void group_track(AdwPreferencesGroup *group, GtkWidget *row)
{
    Widget *g = (Widget *)group;
    if (g->n_children < G_N_ELEMENTS(g->children))
        g->children[g->n_children++] = g_object_ref(row);
}

static void group_clear(AdwPreferencesGroup *group)
{
    Widget *g = (Widget *)group;
    for (guint i = 0; i < g->n_children; i++)
        g_object_unref(g->children[i]);
    g->n_children = 0;
}

static GtkWidget *adw_action_row_new(void)
{
    return (GtkWidget *)widget_new();
}

static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title)
{
    Widget *w = (Widget *)row;
    g_free(w->title);
    w->title = g_strdup(title);
}

static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean markup)
{
    (void)row;
    (void)markup;
}

static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle)
{
    Widget *w = (Widget *)row;
    g_free(w->subtitle);
    w->subtitle = g_strdup(subtitle);
}

static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *suffix)
{
    (void)row;
    (void)suffix;
}

static GtkWidget *flat_button(const char *what, const char *tooltip, gboolean is_icon)
{
    (void)what;
    (void)tooltip;
    (void)is_icon;
    return (GtkWidget *)widget_new();
}

static GtkWidget *row_switch(AdwPreferencesGroup *group, const char *title,
                             const char *subtitle, const char *key)
{
    (void)group;
    (void)title;
    (void)subtitle;
    (void)key;
    return (GtkWidget *)widget_new();
}

static GtkWidget *row_slider(AdwPreferencesGroup *group, const char *title, const char *subtitle,
                             const char *key, double min, double max, double step,
                             const char *low_icon, const char *high_icon)
{
    (void)group;
    (void)title;
    (void)subtitle;
    (void)key;
    (void)min;
    (void)max;
    (void)step;
    (void)low_icon;
    (void)high_icon;
    return (GtkWidget *)widget_new();
}

static GtkWidget *row_button(AdwPreferencesGroup *group, const char *title, const char *subtitle,
                             GCallback clicked, gpointer data)
{
    (void)group;
    (void)title;
    (void)subtitle;
    (void)clicked;
    (void)data;
    return (GtkWidget *)widget_new();
}

static GSettings *settings;

static GSettings *andesite_settings(void)
{
    if (!settings)
        settings = g_settings_new("org.andesite.desktop");
    return settings;
}

static char *system_layout;
static char *system_variant;

static char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    (void)iface;
    if (g_strcmp0(prop, "KeyboardLayout") == 0)
        return g_strdup(system_layout ? system_layout : fallback);
    if (g_strcmp0(prop, "KeyboardVariant") == 0)
        return g_strdup(system_variant ? system_variant : fallback);
    return g_strdup(fallback);
}

typedef void (*AndesiteFunc)(gpointer user_data);
typedef struct { char *iface; AndesiteFunc fn; gpointer data; } Watch;
static Watch watches[16];
static guint n_watches;

static void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    (void)lifetime;
    if (n_watches < G_N_ELEMENTS(watches)) {
        watches[n_watches].iface = g_strdup(iface);
        watches[n_watches].fn = fn;
        watches[n_watches].data = data;
        n_watches++;
    }
    fn(data);
}

static guint count_watch(const char *iface)
{
    guint count = 0;
    for (guint i = 0; i < n_watches; i++)
        if (g_strcmp0(watches[i].iface, iface) == 0)
            count++;
    return count;
}

static guint fire_watch(const char *iface)
{
    guint fired = 0;
    for (guint i = 0; i < n_watches; i++)
        if (g_strcmp0(watches[i].iface, iface) == 0) {
            watches[i].fn(watches[i].data);
            fired++;
        }
    return fired;
}

static gulong record_connect(gpointer instance, const char *signal, GCallback callback,
                             gpointer data, guint flags)
{
    (void)instance;
    (void)signal;
    (void)callback;
    (void)data;
    (void)flags;
    return 1;
}

static gulong record_connect_plain(gpointer instance, const char *signal, GCallback callback,
                                   gpointer data)
{
    return record_connect(instance, signal, callback, data, 0);
}

#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) \
    record_connect_plain((instance), (signal), (GCallback)(callback), (data))
#undef g_signal_connect_object
#define g_signal_connect_object(instance, signal, callback, data, flags) \
    record_connect((instance), (signal), (GCallback)(callback), (data), (flags))

static AdwDialog *adw_dialog_new(void)
{
    return (AdwDialog *)widget_new();
}

static void adw_dialog_set_child(AdwDialog *dialog, GtkWidget *child)
{
    (void)dialog;
    (void)child;
}

static void adw_dialog_set_title(AdwDialog *dialog, const char *title)
{
    (void)dialog;
    (void)title;
}

static void adw_dialog_set_content_width(AdwDialog *dialog, int width)
{
    (void)dialog;
    (void)width;
}

static void adw_dialog_set_content_height(AdwDialog *dialog, int height)
{
    (void)dialog;
    (void)height;
}

static void adw_dialog_present(AdwDialog *dialog, GtkWidget *parent)
{
    (void)dialog;
    (void)parent;
}

static void adw_dialog_close(AdwDialog *dialog)
{
    (void)dialog;
}

static GtkWidget *adw_toolbar_view_new(void)
{
    return (GtkWidget *)widget_new();
}

static void adw_toolbar_view_add_top_bar(AdwToolbarView *view, GtkWidget *bar)
{
    (void)view;
    (void)bar;
}

static void adw_toolbar_view_set_content(AdwToolbarView *view, GtkWidget *content)
{
    (void)view;
    (void)content;
}

static GtkWidget *adw_header_bar_new(void)
{
    return (GtkWidget *)widget_new();
}

static void adw_header_bar_set_title_widget(AdwHeaderBar *bar, GtkWidget *widget)
{
    (void)bar;
    (void)widget;
}

static GtkWidget *gtk_search_entry_new(void)
{
    return (GtkWidget *)widget_new();
}

static void gtk_search_entry_set_placeholder_text(GtkSearchEntry *entry, const char *text)
{
    (void)entry;
    (void)text;
}

static const char *gtk_editable_get_text(GtkEditable *editable)
{
    (void)editable;
    return "";
}

static GtkWidget *gtk_scrolled_window_new(void)
{
    return (GtkWidget *)widget_new();
}

static void gtk_scrolled_window_set_child(GtkScrolledWindow *window, GtkWidget *child)
{
    (void)window;
    (void)child;
}

static GtkWidget *gtk_list_view_new(GtkSelectionModel *model, GtkListItemFactory *factory)
{
    (void)model;
    (void)factory;
    return (GtkWidget *)widget_new();
}

static void gtk_list_view_set_single_click_activate(GtkListView *view, gboolean activate)
{
    (void)view;
    (void)activate;
}

static GtkListItemFactory *gtk_signal_list_item_factory_new(void)
{
    return (GtkListItemFactory *)widget_new();
}

static GtkFilter *gtk_custom_filter_new(gboolean (*match)(gpointer, gpointer), gpointer data,
                                        GDestroyNotify destroy)
{
    (void)match;
    (void)data;
    (void)destroy;
    return (GtkFilter *)widget_new();
}

static GtkFilterListModel *gtk_filter_list_model_new(GListModel *model, GtkFilter *filter)
{
    (void)model;
    (void)filter;
    return (GtkFilterListModel *)widget_new();
}

static GtkSingleSelection *gtk_single_selection_new(GListModel *model)
{
    (void)model;
    return (GtkSingleSelection *)widget_new();
}

static void gtk_single_selection_set_autoselect(GtkSingleSelection *selection, gboolean autoselect)
{
    (void)selection;
    (void)autoselect;
}

static void gtk_single_selection_set_can_unselect(GtkSingleSelection *selection, gboolean can_unselect)
{
    (void)selection;
    (void)can_unselect;
}

static void gtk_filter_changed(GtkFilter *filter, int change)
{
    (void)filter;
    (void)change;
}

static GtkWidget *gtk_label_new(const char *text)
{
    Widget *label = widget_new();
    label->title = g_strdup(text);
    return (GtkWidget *)label;
}

static void gtk_label_set_xalign(GtkLabel *label, float xalign)
{
    (void)label;
    (void)xalign;
}

static void gtk_label_set_ellipsize(GtkLabel *label, PangoEllipsizeMode mode)
{
    (void)label;
    (void)mode;
}

static void gtk_label_set_text(GtkLabel *label, const char *text)
{
    Widget *w = (Widget *)label;
    g_free(w->title);
    w->title = g_strdup(text);
}

static void gtk_widget_set_margin_top(GtkWidget *widget, int margin)
{
    (void)widget;
    (void)margin;
}

static void gtk_widget_set_margin_bottom(GtkWidget *widget, int margin)
{
    (void)widget;
    (void)margin;
}

static void gtk_widget_set_margin_start(GtkWidget *widget, int margin)
{
    (void)widget;
    (void)margin;
}

static void gtk_widget_set_margin_end(GtkWidget *widget, int margin)
{
    (void)widget;
    (void)margin;
}

static void gtk_widget_set_hexpand(GtkWidget *widget, gboolean expand)
{
    (void)widget;
    (void)expand;
}

static gboolean gtk_widget_grab_focus(GtkWidget *widget)
{
    (void)widget;
    return TRUE;
}

static void gtk_list_item_set_child(GtkListItem *item, GtkWidget *child)
{
    (void)item;
    (void)child;
}

static GtkWidget *gtk_list_item_get_child(GtkListItem *item)
{
    (void)item;
    return (GtkWidget *)widget_new();
}

static gpointer gtk_list_item_get_item(GtkListItem *item)
{
    (void)item;
    return NULL;
}

static void gtk_list_item_set_accessible_label(GtkListItem *item, const char *label)
{
    (void)item;
    (void)label;
}

static void andesite_label(GtkWidget *widget, const char *label)
{
    (void)widget;
    (void)label;
}

static void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    (void)format;
}
"""

MAIN = r"""
static Widget *find_group(const char *title)
{
    for (guint i = 0; i < n_groups; i++)
        if (g_strcmp0(groups[i]->title, title) == 0)
            return groups[i];
    return NULL;
}

static const char *first_row_text(Widget *group, gboolean subtitle)
{
    if (!group || !group->n_children)
        return "";
    Widget *row = group->children[0];
    const char *text = subtitle ? row->subtitle : row->title;
    return text ? text : "";
}

int main(void)
{
    const char *none[] = { NULL };
    g_settings_set_strv(andesite_settings(), "keyboard-layouts", none);
    system_layout = g_strdup("us,de");
    system_variant = g_strdup("intl,");
    page_input_new();
    Widget *group = find_group("Keyboard layouts");
    printf("initial_rows=%u\n", group ? group->n_children : 0);
    printf("initial_title=%s\n", first_row_text(group, FALSE));
    printf("initial_subtitle=%s\n", first_row_text(group, TRUE));
    printf("locale_watches=%u\n", count_watch("Locale"));
    g_free(system_layout);
    system_layout = g_strdup("gb,fr");
    g_free(system_variant);
    system_variant = g_strdup(",nodeadkeys");
    printf("locale_fired=%u\n", fire_watch("Locale"));
    printf("updated_rows=%u\n", group ? group->n_children : 0);
    printf("updated_title=%s\n", first_row_text(group, FALSE));
    printf("updated_subtitle=%s\n", first_row_text(group, TRUE));
    return 0;
}
"""


class SettingsInputLayouts(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config") and shutil.which("glib-compile-schemas")):
            raise unittest.SkipTest("needs cc, pkg-config and glib-compile-schemas")
        if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO development files")
        if not XKB_RULES.is_file():
            raise unittest.SkipTest("needs the XKB rules list")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-settings-input.")
        root = Path(cls.tmp.name)
        schemas = root / "schemas"
        schemas.mkdir()
        shutil.copyfile(SCHEMA, schemas / SCHEMA.name)
        subprocess.run(["glib-compile-schemas", str(schemas)], check=True, timeout=30)
        cls.env = dict(os.environ, GSETTINGS_SCHEMA_DIR=str(schemas), GSETTINGS_BACKEND="memory",
                       XDG_CONFIG_HOME=str(root / "config"), XDG_CACHE_HOME=str(root / "cache"))
        source = PAGE.read_text().replace('#include "settings.h"\n', "", 1)
        harness = root / "input.c"
        harness.write_text(STUBS + source + MAIN)
        cls.binary = root / "input"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
             "-o", str(cls.binary), str(harness), *flags],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Input settings harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_harness(self):
        result = subprocess.run([str(self.binary)], env=self.env, text=True,
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return dict(line.split("=", 1) for line in result.stdout.splitlines())

    def test_fallback_row_uses_layout_and_variant_names(self):
        out = self.run_harness()
        self.assertEqual(out["initial_rows"], "1")
        self.assertEqual(out["initial_subtitle"], "Same as the login screen")
        self.assertEqual(out["initial_title"],
                         "English (US, intl., with dead keys), German")

    def test_fallback_row_follows_locale_changes(self):
        out = self.run_harness()
        self.assertEqual(out["locale_watches"], "1")
        self.assertEqual(out["locale_fired"], "1")
        self.assertEqual(out["updated_rows"], "1")
        self.assertEqual(out["updated_subtitle"], "Same as the login screen")
        self.assertEqual(out["updated_title"], "English (UK), French (no dead keys)")


if __name__ == "__main__":
    unittest.main()
