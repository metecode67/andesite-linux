#!/usr/bin/env python3
"""Software search ignores blank words and matches all non-empty words.

usage: test_search_text.py [BUILD]

Compiles Software's search code with small GIO/GTK stand-ins, so the test needs
only a C compiler and the GIO development files. The optional BUILD argument is
accepted for consistency with the other Software tests.
"""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile


HERE = Path(__file__).resolve().parent
TOP = HERE.parents[1]
PAGE = TOP / "src/shell/software/explore.c"

STUBS = r"""
#include <gio/gio.h>
#include <stdio.h>
#include <string.h>

typedef struct _Widget Widget;
typedef struct { GInitiallyUnownedClass parent_class; } WidgetClass;
struct _Widget {
    GInitiallyUnowned parent;
    GPtrArray *children;
    Widget *widget_parent;
    char *title;
};
G_DEFINE_TYPE(Widget, widget, G_TYPE_INITIALLY_UNOWNED)
static void widget_finalize(GObject *object)
{
    Widget *w = (Widget *)object;
    g_free(w->title);
    g_clear_pointer(&w->children, g_ptr_array_unref);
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
static Widget *widget_new(void) { return g_object_new(widget_get_type(), NULL); }
static void widget_set_title(Widget *w, const char *title)
{
    g_free(w->title);
    w->title = g_strdup(title ? title : "");
}

typedef Widget GtkWidget;
typedef Widget GtkBox;
typedef Widget GtkListBoxRow;
typedef Widget AdwPreferencesGroup;
typedef Widget AdwPreferencesRow;
typedef Widget AdwActionRow;
typedef Widget AdwStatusPage;

#define GTK_BOX(w) ((GtkBox *)(w))
#define GTK_LIST_BOX_ROW(w) ((GtkListBoxRow *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_STATUS_PAGE(w) ((AdwStatusPage *)(w))
#define GTK_WIDGET(w) ((GtkWidget *)(w))
#define GTK_ORIENTATION_VERTICAL 1
#undef G_SUBPROCESS
#define G_SUBPROCESS(x) ((GSubprocess *)(x))
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) ((void)0)
#undef g_subprocess_communicate_utf8_finish
#define g_subprocess_communicate_utf8_finish test_subprocess_finish

static GtkWidget *gtk_box_new(int orientation, int spacing)
{
    (void)orientation;
    (void)spacing;
    return widget_new();
}
static void gtk_box_append(GtkBox *box, GtkWidget *child)
{
    if (child->widget_parent)
        g_ptr_array_remove(box->children, child);
    child->widget_parent = box;
    g_object_ref_sink(child);
    g_ptr_array_add(box->children, child);
}
static GtkWidget *gtk_widget_get_first_child(GtkWidget *widget)
{
    return widget->children->len ? g_ptr_array_index(widget->children, 0) : NULL;
}
static void widget_clear(GtkWidget *box)
{
    while (box->children->len)
        g_ptr_array_remove_index(box->children, box->children->len - 1);
}
static GtkWidget *page_scroller(GtkWidget *child, int width)
{
    (void)width;
    GtkWidget *scroll = widget_new();
    gtk_box_append(GTK_BOX(scroll), child);
    return scroll;
}
static GtkWidget *adw_preferences_group_new(void) { return widget_new(); }
static void adw_preferences_group_set_title(AdwPreferencesGroup *group, const char *title) { widget_set_title(group, title); }
static void adw_preferences_group_add(AdwPreferencesGroup *group, GtkWidget *row) { gtk_box_append(GTK_BOX(group), row); }
static GtkWidget *adw_action_row_new(void) { return widget_new(); }
static void adw_preferences_row_set_use_markup(AdwPreferencesRow *row, gboolean use_markup)
{
    (void)row;
    (void)use_markup;
}
static void adw_preferences_row_set_title(AdwPreferencesRow *row, const char *title) { widget_set_title(row, title); }
static void adw_action_row_set_subtitle(AdwActionRow *row, const char *subtitle)
{
    (void)row;
    (void)subtitle;
}
static void adw_action_row_add_suffix(AdwActionRow *row, GtkWidget *child)
{
    (void)row;
    g_object_ref_sink(child);
    g_object_unref(child);
}
static GtkWidget *gtk_image_new_from_icon_name(const char *name) { (void)name; return widget_new(); }
static void gtk_widget_add_css_class(GtkWidget *widget, const char *css)
{
    (void)widget;
    (void)css;
}
static void gtk_widget_set_tooltip_text(GtkWidget *widget, const char *text)
{
    (void)widget;
    (void)text;
}
static void gtk_list_box_row_set_activatable(GtkListBoxRow *row, gboolean activatable)
{
    (void)row;
    (void)activatable;
}
static GtkWidget *adw_status_page_new(void) { return widget_new(); }
static void adw_status_page_set_icon_name(AdwStatusPage *page, const char *icon)
{
    (void)page;
    (void)icon;
}
static void adw_status_page_set_title(AdwStatusPage *page, const char *title) { widget_set_title(page, title); }
static void adw_status_page_set_description(AdwStatusPage *page, const char *text)
{
    (void)page;
    (void)text;
}

typedef struct { const char *name, *summary, *package; } App;
static const char *andesite_dict_string(GVariant *dict, const char *key)
{
    const char *value = NULL;
    g_autoptr(GVariant) found = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_STRING);
    if (found)
        value = g_variant_get_string(found, NULL);
    return value ? value : "";
}
static gboolean andesite_dict_bool(GVariant *dict, const char *key)
{
    gboolean value = FALSE;
    g_autoptr(GVariant) found = g_variant_lookup_value(dict, key, G_VARIANT_TYPE_BOOLEAN);
    if (found)
        value = g_variant_get_boolean(found);
    return value;
}
static App *store_app_of(const char *package) { (void)package; return NULL; }
static const char *foreign_title(void) { return "Debian"; }
static int foreign_marker;
static GPtrArray *foreign_apps(void) { return (GPtrArray *)&foreign_marker; }
static void show_details(const char *package) { (void)package; }

typedef struct { const char *name, *summary, *package; } TestApp;
static const TestApp test_apps[] = {
    { "Foo Tool", "A foo application", "foo-app" },
    { "Bar Tool", "A bar application", "bar-app" },
    { "Foo Bar", "A foo and bar application", "foo-bar-app" },
};

static void fill_grids(GtkWidget *box, const char *heading, gboolean (*want)(const App *a, gconstpointer data), gconstpointer data)
{
    (void)heading;
    for (size_t i = 0; i < G_N_ELEMENTS(test_apps); i++) {
        App a = { test_apps[i].name, test_apps[i].summary, test_apps[i].package };
        if (want(&a, data)) {
            GtkWidget *row = widget_new();
            widget_set_title(row, a.name);
            gtk_box_append(GTK_BOX(box), row);
        }
    }
}

typedef struct {
    GAsyncReadyCallback callback;
    gpointer data;
    char *text;
    char **words;
    GCancellable *cancel;
} Pending;
static Pending calls[32], foreign_calls[32];
static int n_calls, n_foreign;

static void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                          GCancellable *cancel, GAsyncReadyCallback callback, gpointer data)
{
    (void)iface;
    (void)method;
    (void)reason;
    g_autofree char *text = NULL;
    g_variant_get(params, "(s)", &text);
    g_variant_unref(g_variant_ref_sink(params));
    Pending *p = &calls[n_calls++];
    *p = (Pending){ callback, data, g_strdup(text), NULL, cancel ? g_object_ref(cancel) : NULL };
}

static gboolean foreign_run(const char *program, const char *action, const char *const *words,
                            GCancellable *cancel, GAsyncReadyCallback done, gpointer data, GError **error)
{
    (void)program;
    (void)action;
    (void)error;
    Pending *p = &foreign_calls[n_foreign++];
    *p = (Pending){ done, data, NULL, g_strdupv((char **)words), cancel ? g_object_ref(cancel) : NULL };
    return TRUE;
}

static GVariant *deliver_reply;
static GError *deliver_error;
static char *deliver_out;
static gboolean deliver_success;

static GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    (void)result;
    if (deliver_error) {
        g_propagate_error(error, deliver_error);
        deliver_error = NULL;
        return NULL;
    }
    return deliver_reply ? g_steal_pointer(&deliver_reply) : NULL;
}

static gboolean test_subprocess_finish(GSubprocess *subprocess, GAsyncResult *result,
                                       char **out, char **errout, GError **error)
{
    (void)subprocess;
    (void)result;
    if (errout)
        *errout = NULL;
    if (deliver_error) {
        g_propagate_error(error, deliver_error);
        deliver_error = NULL;
        return FALSE;
    }
    if (!deliver_success)
        return FALSE;
    if (out)
        *out = g_steal_pointer(&deliver_out);
    return TRUE;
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

static gboolean tree_has_title(GtkWidget *widget, const char *title)
{
    if (widget->title && g_str_equal(widget->title, title))
        return TRUE;
    for (guint i = 0; i < widget->children->len; i++)
        if (tree_has_title(g_ptr_array_index(widget->children, i), title))
            return TRUE;
    return FALSE;
}

static void pending_free(Pending *p)
{
    g_clear_object(&p->cancel);
    g_free(p->text);
    g_strfreev(p->words);
}

typedef struct { const char *name, *summary; } FakePackage;
static const FakePackage fake_packages[] = {
    { "foo-pkg", "Foo package" },
    { "bar-pkg", "Bar package" },
    { "foo-bar-pkg", "Foo and bar package" },
    { "mpv", "Media player" },
};
typedef struct { const char *package, *summary; } FakeDebian;
static const FakeDebian fake_debian[] = {
    { "debian-foo", "foo from Debian" },
    { "debian-bar", "bar from Debian" },
    { "debian-foobar", "foo and bar from Debian" },
};

static gboolean words_match(const char *name, const char *summary, const char *const *words)
{
    g_autofree char *all = g_strjoin(" ", name, summary, NULL), *hay = g_utf8_casefold(all, -1);
    for (const char *const *w = words; *w; w++) {
        g_autofree char *word = g_utf8_casefold(*w, -1);
        if (!strstr(hay, word))
            return FALSE;
    }
    return TRUE;
}

static GVariant *packages_reply(const char *const *words)
{
    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
    for (size_t i = 0; i < G_N_ELEMENTS(fake_packages); i++) {
        if (!words_match(fake_packages[i].name, fake_packages[i].summary, words))
            continue;
        g_variant_builder_open(&list, G_VARIANT_TYPE("a{sv}"));
        g_variant_builder_add(&list, "{sv}", "name", g_variant_new_string(fake_packages[i].name));
        g_variant_builder_add(&list, "{sv}", "summary", g_variant_new_string(fake_packages[i].summary));
        g_variant_builder_add(&list, "{sv}", "installed", g_variant_new_boolean(FALSE));
        g_variant_builder_close(&list);
    }
    return g_variant_ref_sink(g_variant_new("(@aa{sv})", g_variant_builder_end(&list)));
}

static char *foreign_output(const char *const *words)
{
    GString *out = g_string_new(NULL);
    for (size_t i = 0; i < G_N_ELEMENTS(fake_debian); i++) {
        if (words_match(fake_debian[i].package, fake_debian[i].summary, words))
            g_string_append_printf(out, "%s\t%s\t1.0\t\tutils\t%s\n",
                                   fake_debian[i].package, fake_debian[i].package, fake_debian[i].summary);
    }
    return g_string_free(out, FALSE);
}

static void deliver_call(int index, GVariant *reply)
{
    Pending p = calls[index];
    calls[index].callback = NULL;
    deliver_reply = g_variant_ref(reply);
    p.callback(NULL, NULL, p.data);
    g_clear_pointer(&deliver_reply, g_variant_unref);
    pending_free(&p);
}

static void deliver_foreign(int index, const char *out)
{
    Pending p = foreign_calls[index];
    foreign_calls[index].callback = NULL;
    deliver_out = g_strdup(out);
    deliver_success = out != NULL;
    p.callback(NULL, NULL, p.data);
    g_clear_pointer(&deliver_out, g_free);
    pending_free(&p);
}

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "%s\n", message); \
        return 1; \
    } \
} while (0)

int main(void)
{
    GtkWidget *page = GTK_WIDGET(g_object_ref_sink(search_new()));

    search_set_text(page, "   ");
    pump(180);
    CHECK(n_calls == 0 && n_foreign == 0, "a blank query started package or foreign search");
    CHECK(tree_has_title(page, "Nothing Found"), "a blank query did not show Nothing Found");
    CHECK(!tree_has_title(page, "Foo Tool") && !tree_has_title(page, "Foo Bar") && !tree_has_title(page, "mpv"),
          "a blank query showed apps");

    search_set_text(page, " foo ");
    pump(180);
    CHECK(n_calls == 1 && n_foreign == 1, "a padded query did not start both searches once");
    CHECK(calls[0].text && g_str_equal(calls[0].text, "foo"), "the package query was not trimmed or folded");
    CHECK(foreign_calls[0].words && g_strv_length(foreign_calls[0].words) == 1 &&
          g_str_equal(foreign_calls[0].words[0], "foo"), "the foreign search received empty words");
    g_autoptr(GVariant) foo_reply = packages_reply((const char *const *)(const char *[]){ "foo", NULL });
    g_autofree char *foo_foreign = foreign_output((const char *const *)(const char *[]){ "foo", NULL });
    deliver_call(0, foo_reply);
    deliver_foreign(0, foo_foreign);
    CHECK(tree_has_title(page, "Foo Tool") && tree_has_title(page, "Foo Bar"), "single-word app matching failed");
    CHECK(tree_has_title(page, "foo-pkg") && tree_has_title(page, "debian-foo"), "single-word package results missing");
    CHECK(!tree_has_title(page, "Bar Tool") && !tree_has_title(page, "bar-pkg") &&
          !tree_has_title(page, "debian-bar"), "single-word search returned unrelated results");

    search_set_text(page, "foo  bar");
    pump(180);
    CHECK(n_calls == 2 && n_foreign == 2, "a multi-word query did not start both searches once");
    CHECK(calls[1].text && g_str_equal(calls[1].text, "foo bar"), "the package query kept repeated spaces");
    CHECK(foreign_calls[1].words && g_strv_length(foreign_calls[1].words) == 2 &&
          g_str_equal(foreign_calls[1].words[0], "foo") && g_str_equal(foreign_calls[1].words[1], "bar"),
          "the foreign search did not drop empty words");
    g_autoptr(GVariant) both_reply = packages_reply((const char *const *)(const char *[]){ "foo", "bar", NULL });
    g_autofree char *both_foreign = foreign_output((const char *const *)(const char *[]){ "foo", "bar", NULL });
    deliver_call(1, both_reply);
    deliver_foreign(1, both_foreign);
    CHECK(tree_has_title(page, "Foo Bar") && tree_has_title(page, "foo-bar-pkg") &&
          tree_has_title(page, "debian-foobar"), "multi-word AND results missing");
    CHECK(!tree_has_title(page, "Foo Tool") && !tree_has_title(page, "Bar Tool") &&
          !tree_has_title(page, "foo-pkg") && !tree_has_title(page, "bar-pkg") &&
          !tree_has_title(page, "debian-foo") && !tree_has_title(page, "debian-bar"),
          "multi-word search matched a partial result");

    g_object_unref(page);
    puts("software search text: ok");
    return 0;
}
"""


def main():
    if len(sys.argv) > 2 or (len(sys.argv) == 2 and not Path(sys.argv[1]).is_dir()):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    if not (shutil.which("cc") and shutil.which("pkg-config")):
        print("test_search_text.py: needs cc and pkg-config", file=sys.stderr)
        return 2
    if subprocess.run(["pkg-config", "--exists", "gio-2.0"]).returncode:
        print("test_search_text.py: needs the GIO development files", file=sys.stderr)
        return 2
    source = PAGE.read_text()
    start = source.index("/* --- search --- */")
    with tempfile.TemporaryDirectory(prefix="andesite-search-test.") as temp:
        root = Path(temp)
        harness = root / "software-search-text.c"
        binary = root / "software-search-text"
        harness.write_text(STUBS + source[start:] + MAIN)
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-2.0"], text=True))
        subprocess.run(["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Wno-unused-function", "-Werror",
                        "-o", str(binary), str(harness), *flags], check=True, timeout=30)
        result = subprocess.run([str(binary)], env=dict(os.environ, GSETTINGS_BACKEND="memory"),
                                capture_output=True, text=True, timeout=10)
        if result.returncode:
            print(result.stdout + result.stderr, file=sys.stderr, end="")
            return result.returncode
    print(result.stdout.strip() or "software search text: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
