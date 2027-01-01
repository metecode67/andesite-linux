"""Exercise Browser default-browser preference handlers without GTK."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest


TOP = Path(__file__).resolve().parents[2]
PREFS = TOP / "src/shell/browser/prefs.c"

STUBS = r"""
#include <gio/gdesktopappinfo.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef GObject GtkWidget;
typedef GObject GtkButton;
typedef GObject GtkStringList;
typedef GObject AdwDialog;
typedef GObject AdwPreferencesDialog;
typedef GObject AdwPreferencesPage;
typedef GObject AdwPreferencesGroup;
typedef GObject AdwActionRow;
typedef GObject AdwPreferencesRow;
typedef GObject AdwComboRow;
typedef GObject AdwSwitchRow;
typedef GObject BrowserWindow;
typedef GObject BrowserTab;
typedef GObject AdwTabView;
typedef GObject AdwTabPage;

#define GTK_ALIGN_CENTER 0
#define GTK_WIDGET(w) ((GtkWidget *)(w))
#undef G_OBJECT
#define G_OBJECT(w) ((GObject *)(w))
#define GTK_APPLICATION(w) ((GApplication *)(w))
#define ADW_PREFERENCES_DIALOG(w) ((AdwPreferencesDialog *)(w))
#define ADW_PREFERENCES_PAGE(w) ((AdwPreferencesPage *)(w))
#define ADW_PREFERENCES_GROUP(w) ((AdwPreferencesGroup *)(w))
#define ADW_PREFERENCES_ROW(w) ((AdwPreferencesRow *)(w))
#define ADW_ACTION_ROW(w) ((AdwActionRow *)(w))
#define ADW_COMBO_ROW(w) ((AdwComboRow *)(w))
#define ADW_SWITCH_ROW(w) ((AdwSwitchRow *)(w))
#define BROWSER_IS_WINDOW(w) ((w) != NULL && GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "is-window")))
#define BROWSER_WINDOW(w) ((BrowserWindow *)(w))
#define BROWSER_TAB(w) ((BrowserTab *)(w))
#define G_LIST_MODEL(w) ((GObject *)(w))
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkStringList, g_object_unref)
G_DEFINE_AUTOPTR_CLEANUP_FUNC(GtkWidget, g_object_unref)

struct SearchEngine { const char *id, *name, *url; };
const struct SearchEngine search_engines[] = {
    { "startpage", "Startpage", "https://example.invalid/?q=%s" },
    { NULL, NULL, NULL },
};

static GObject *action_rows[16];
static GObject *switch_rows[16];
static guint n_action_rows, n_switch_rows;
static char *last_toast, *last_pref_key, *last_pref_value;
static GThread *main_thread;
static gint fake_default = 1;
static gint delay_us;
static gint fail_writes;
static gint lookup_calls, write_calls, desktop_calls, sync_on_main;
static GList *fake_windows;
static AdwTabView *fake_tabs;
static guint blocking_refreshes;
static GString *blocking_refreshed;

static void record_row(GObject *row)
{
    if (n_action_rows < G_N_ELEMENTS(action_rows))
        action_rows[n_action_rows++] = row;
}

static GtkWidget *adw_action_row_new(void)
{
    GObject *row = g_object_new(G_TYPE_OBJECT, NULL);
    record_row(row);
    return (GtkWidget *)row;
}
static GtkWidget *adw_switch_row_new(void)
{
    GObject *row = g_object_new(G_TYPE_OBJECT, NULL);
    if (n_switch_rows < G_N_ELEMENTS(switch_rows))
        switch_rows[n_switch_rows++] = row;
    return (GtkWidget *)row;
}
static GtkWidget *adw_combo_row_new(void) { return (GtkWidget *)g_object_new(G_TYPE_OBJECT, NULL); }
static GtkWidget *gtk_button_new_with_label(const char *label)
{
    GObject *b = g_object_new(G_TYPE_OBJECT, NULL);
    g_object_set_data(G_OBJECT(b), "visible", GINT_TO_POINTER(1));
    g_object_set_data(G_OBJECT(b), "sensitive", GINT_TO_POINTER(1));
    g_object_set_data_full(G_OBJECT(b), "label", g_strdup(label), g_free);
    return (GtkWidget *)b;
}
static AdwDialog *adw_preferences_dialog_new(void) { return (AdwDialog *)g_object_new(G_TYPE_OBJECT, NULL); }
static AdwPreferencesPage *adw_preferences_page_new(void) { return (AdwPreferencesPage *)g_object_new(G_TYPE_OBJECT, NULL); }
static AdwPreferencesGroup *adw_preferences_group_new(void) { return (AdwPreferencesGroup *)g_object_new(G_TYPE_OBJECT, NULL); }
static void adw_preferences_group_set_title(AdwPreferencesGroup *g, const char *t) { (void)g; (void)t; }
static void adw_preferences_group_add(AdwPreferencesGroup *g, GtkWidget *r) { (void)g; (void)r; }
static void adw_preferences_page_add(AdwPreferencesPage *p, AdwPreferencesGroup *g) { (void)p; (void)g; }
static void adw_preferences_dialog_add(AdwPreferencesDialog *d, AdwPreferencesPage *p) { (void)d; (void)p; }
static void adw_dialog_set_title(AdwDialog *d, const char *t) { (void)d; (void)t; }
static void adw_dialog_present(AdwDialog *d, GtkWidget *parent) { (void)d; (void)parent; }
static void adw_preferences_row_set_title(AdwPreferencesRow *r, const char *t)
{
    g_object_set_data_full(G_OBJECT(r), "title", g_strdup(t), g_free);
}
static void adw_action_row_set_subtitle(AdwActionRow *r, const char *t)
{
    g_object_set_data_full(G_OBJECT(r), "subtitle", g_strdup(t), g_free);
}
static void adw_action_row_add_suffix(AdwActionRow *r, GtkWidget *w) { (void)r; (void)w; }
static void adw_switch_row_set_active(AdwSwitchRow *r, gboolean on) { g_object_set_data(G_OBJECT(r), "active", GINT_TO_POINTER(on)); }
static gboolean adw_switch_row_get_active(AdwSwitchRow *r) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(r), "active")); }
static void adw_combo_row_set_model(AdwComboRow *r, GObject *m) { (void)r; (void)m; }
static void adw_combo_row_set_selected(AdwComboRow *r, guint i) { (void)r; (void)i; }
static guint adw_combo_row_get_selected(AdwComboRow *r) { (void)r; return 0; }
static GtkStringList *gtk_string_list_new(const char *const *s) { (void)s; return (GtkStringList *)g_object_new(G_TYPE_OBJECT, NULL); }
static void gtk_string_list_append(GtkStringList *l, const char *s) { (void)l; (void)s; }
static void gtk_widget_set_valign(GtkWidget *w, int a) { (void)w; (void)a; }
static gboolean gtk_widget_get_visible(GtkWidget *w) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "visible")); }
static void gtk_widget_set_visible(GtkWidget *w, gboolean v) { g_object_set_data(G_OBJECT(w), "visible", GINT_TO_POINTER(v)); }
static void gtk_widget_set_sensitive(GtkWidget *w, gboolean v) G_GNUC_UNUSED;
static void gtk_widget_set_sensitive(GtkWidget *w, gboolean v) { g_object_set_data(G_OBJECT(w), "sensitive", GINT_TO_POINTER(v)); }
static char *pref_get(const char *key, const char *fallback) { (void)key; return g_strdup(fallback); }
static gboolean pref_bool(const char *key, gboolean fallback) { (void)key; return fallback; }
static void pref_set(const char *key, const char *value)
{
    g_free(last_pref_key);
    g_free(last_pref_value);
    last_pref_key = g_strdup(key);
    last_pref_value = g_strdup(value);
}
static void session_changed(void) {}
G_GNUC_UNUSED static GList *gtk_application_get_windows(GApplication *app) { (void)app; return fake_windows; }
G_GNUC_UNUSED static AdwTabView *browser_window_tabs(BrowserWindow *w)
{
    AdwTabView *tabs = g_object_get_data(G_OBJECT(w), "tabs");
    return tabs ? tabs : fake_tabs;
}
G_GNUC_UNUSED static int adw_tab_view_get_n_pages(AdwTabView *tabs)
{
    return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(tabs), "n-pages"));
}
G_GNUC_UNUSED static AdwTabPage *adw_tab_view_get_nth_page(AdwTabView *tabs, int i)
{
    g_autofree char *key = g_strdup_printf("page%d", i);
    return (AdwTabPage *)g_object_get_data(G_OBJECT(tabs), key);
}
G_GNUC_UNUSED static GtkWidget *adw_tab_page_get_child(AdwTabPage *page)
{
    return (GtkWidget *)g_object_get_data(G_OBJECT(page), "child");
}
G_GNUC_UNUSED static const char *browser_tab_uri(BrowserTab *tab) { return ""; }
G_GNUC_UNUSED static char *origin_of(const char *uri) { return NULL; }
G_GNUC_UNUSED static void browser_tab_refresh_filter(BrowserTab *tab)
{
    blocking_refreshes++;
    if (blocking_refreshed) {
        if (blocking_refreshed->len)
            g_string_append_c(blocking_refreshed, ',');
        const char *name = g_object_get_data(G_OBJECT(tab), "name");
        g_string_append(blocking_refreshed, name ? name : "?");
    }
}
static GApplication *browser_app(void)
{
    static GApplication *app;
    if (!app)
        app = g_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    return app;
}
static void browser_clear_website_data(GtkWidget *w) { (void)w; }
static void store_forget_sites(void) {}
static void andesite_toast(GtkWidget *w, const char *format, ...)
{
    (void)w;
    va_list ap;
    va_start(ap, format);
    g_free(last_toast);
    last_toast = g_strdup_vprintf(format, ap);
    va_end(ap);
}

static gpointer cb_ptr(GCallback cb)
{
    union { GCallback cb; gpointer p; } u = { cb };
    return u.p;
}
static GCallback ptr_cb(gpointer p)
{
    union { GCallback cb; gpointer p; } u = { .p = p };
    return u.cb;
}
static gulong test_connect(gpointer instance, const char *signal, GCallback callback, gpointer data)
{
    if (g_strcmp0(signal, "clicked") == 0) {
        g_object_set_data(G_OBJECT(instance), "click-cb", cb_ptr(callback));
        g_object_set_data(G_OBJECT(instance), "click-data", data);
    } else {
        g_object_set_data(G_OBJECT(instance), "signal-cb", cb_ptr(callback));
        g_object_set_data(G_OBJECT(instance), "signal-data", data);
    }
    return 0;
}
#undef g_signal_connect
#define g_signal_connect(instance, signal, callback, data) test_connect((instance), (signal), (callback), (data))
"""

WRAPPERS = r"""
static GAppInfo *fixture_app(void)
{
    GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(g_getenv("TEST_DESKTOP"));
    return info ? G_APP_INFO(info) : NULL;
}

static void note_call(gint *counter)
{
    g_atomic_int_inc(counter);
    if (g_thread_self() == main_thread)
        g_atomic_int_set(&sync_on_main, 1);
    if (delay_us)
        g_usleep((gulong)delay_us);
}

GAppInfo *__wrap_g_app_info_get_default_for_uri_scheme(const char *scheme)
{
    (void)scheme;
    note_call(&lookup_calls);
    return g_atomic_int_get(&fake_default) ? fixture_app() : NULL;
}

GAppInfo *__wrap_g_app_info_get_default_for_type(const char *type, gboolean must_support)
{
    (void)type; (void)must_support;
    note_call(&lookup_calls);
    return g_atomic_int_get(&fake_default) ? fixture_app() : NULL;
}

gboolean __wrap_g_app_info_set_as_default_for_type(GAppInfo *app, const char *type, GError **error)
{
    (void)app; (void)type;
    note_call(&write_calls);
    if (g_atomic_int_get(&fail_writes)) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "write refused");
        return FALSE;
    }
    g_atomic_int_set(&fake_default, 1);
    return TRUE;
}

GDesktopAppInfo *__wrap_g_desktop_app_info_new(const char *desktop_id)
{
    (void)desktop_id;
    note_call(&desktop_calls);
    return g_desktop_app_info_new_from_filename(g_getenv("TEST_DESKTOP"));
}
"""

MAIN = r"""
static const char *subtitle_of(gpointer row)
{
    const char *s = g_object_get_data(G_OBJECT(row), "subtitle");
    return s ? s : "";
}
static gboolean visible_of(gpointer w) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "visible")); }
static gboolean sensitive_of(gpointer w) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(w), "sensitive")); }

static GtkWidget *find_default_row(void)
{
    for (guint i = 0; i < n_action_rows; i++) {
        const char *title = g_object_get_data(action_rows[i], "title");
        if (g_strcmp0(title, "Default browser") == 0)
            return (GtkWidget *)action_rows[i];
    }
    return NULL;
}

static GtkWidget *find_switch_row(const char *wanted)
{
    for (guint i = 0; i < n_switch_rows; i++) {
        const char *title = g_object_get_data(switch_rows[i], "title");
        if (g_strcmp0(title, wanted) == 0)
            return (GtkWidget *)switch_rows[i];
    }
    return NULL;
}

static void add_fake_tab(AdwTabView *tabs, const char *name, int index)
{
    GObject *page = g_object_new(G_TYPE_OBJECT, NULL);
    GObject *tab = g_object_new(G_TYPE_OBJECT, NULL);
    g_object_set_data_full(G_OBJECT(tab), "name", g_strdup(name), g_free);
    g_object_set_data_full(G_OBJECT(page), "child", tab, g_object_unref);
    g_autofree char *key = g_strdup_printf("page%d", index);
    g_object_set_data_full(G_OBJECT(tabs), key, page, g_object_unref);
}

static AdwTabView *make_fake_tabs(int pages)
{
    GObject *tabs = g_object_new(G_TYPE_OBJECT, NULL);
    g_object_set_data(G_OBJECT(tabs), "n-pages", GINT_TO_POINTER(pages));
    return (AdwTabView *)tabs;
}

static GObject *make_fake_window(AdwTabView *tabs)
{
    GObject *window = g_object_new(G_TYPE_OBJECT, NULL);
    g_object_set_data(G_OBJECT(window), "is-window", GINT_TO_POINTER(1));
    g_object_set_data_full(G_OBJECT(window), "tabs", tabs, g_object_unref);
    return window;
}

static void setup_fake_windows(void)
{
    AdwTabView *first = make_fake_tabs(2);
    add_fake_tab(first, "w1t0", 0);
    add_fake_tab(first, "w1t1", 1);
    AdwTabView *second = make_fake_tabs(1);
    add_fake_tab(second, "w2t0", 0);
    fake_windows = g_list_append(fake_windows, make_fake_window(first));
    /* A window of the application that is not a browser window must be skipped. */
    fake_windows = g_list_append(fake_windows, g_object_new(G_TYPE_OBJECT, NULL));
    fake_windows = g_list_append(fake_windows, make_fake_window(second));
}

static void trigger_block_switch(GtkWidget *row, gboolean active, const char *prefix)
{
    GCallback cb = ptr_cb(g_object_get_data(G_OBJECT(row), "signal-cb"));
    gpointer data = g_object_get_data(G_OBJECT(row), "signal-data");
    blocking_refreshes = 0;
    g_string_truncate(blocking_refreshed, 0);
    adw_switch_row_set_active(ADW_SWITCH_ROW(row), active);
    ((void (*)(AdwSwitchRow *, GParamSpec *, gpointer))(void *)cb)(
        (AdwSwitchRow *)row, NULL, data);
    printf("%s_refreshes=%u\n", prefix, blocking_refreshes);
    printf("%s_order=%s\n", prefix, blocking_refreshed->str);
    printf("%s_key=%s\n", prefix, last_pref_key ? last_pref_key : "");
    printf("%s_value=%s\n", prefix, last_pref_value ? last_pref_value : "");
}

static gboolean wait_until(gboolean (*done)(GtkWidget *), GtkWidget *row, gint64 timeout_us)
{
    gint64 end = g_get_monotonic_time() + timeout_us;
    while (g_get_monotonic_time() < end) {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        if (done(row))
            return TRUE;
        g_usleep(1000);
    }
    return done(row);
}

static gboolean status_ready(GtkWidget *row)
{
    return g_strcmp0(subtitle_of(row), "Checking…") != 0;
}

static gboolean click_ready(GtkWidget *row)
{
    GtkWidget *b = g_object_get_data(G_OBJECT(row), "button");
    return g_atomic_int_get(&write_calls) >= 4 && g_strcmp0(subtitle_of(row), "Making default…") != 0 &&
           sensitive_of(b);
}

static void print_result(const char *prefix, GtkWidget *row, gint64 us)
{
    GtkWidget *b = g_object_get_data(G_OBJECT(row), "button");
    printf("%s_show_us=%lld\n", prefix, (long long)us);
    printf("%s_lookups=%d\n", prefix, g_atomic_int_get(&lookup_calls));
    printf("%s_desktop_calls=%d\n", prefix, g_atomic_int_get(&desktop_calls));
    printf("%s_writes=%d\n", prefix, g_atomic_int_get(&write_calls));
    printf("%s_sync_on_main=%d\n", prefix, g_atomic_int_get(&sync_on_main));
    printf("%s_subtitle=%s\n", prefix, subtitle_of(row));
    printf("%s_visible=%d\n", prefix, visible_of(b));
    printf("%s_sensitive=%d\n", prefix, sensitive_of(b));
    printf("%s_toast=%s\n", prefix, last_toast ? last_toast : "");
}

int main(int argc, char **argv)
{
    if (argc < 3)
        return 2;
    main_thread = g_thread_self();
    const char *mode = argv[1];
    g_atomic_int_set(&fake_default, atoi(argv[2]));
    delay_us = argc > 3 ? atoi(argv[3]) : 0;
    fail_writes = argc > 4 ? atoi(argv[4]) : 0;
    BrowserWindow *window = (BrowserWindow *)g_object_new(G_TYPE_OBJECT, NULL);
    if (g_str_equal(mode, "block"))
        setup_fake_windows();
    gint64 start = g_get_monotonic_time();
    prefs_show(window);
    gint64 show_us = g_get_monotonic_time() - start;
    GtkWidget *row = find_default_row();
    if (!row || !wait_until(status_ready, row, 5 * G_USEC_PER_SEC))
        return 3;
    if (g_str_equal(mode, "block")) {
        GtkWidget *block = find_switch_row("Block ads and trackers");
        if (!block)
            return 7;
        if (!ptr_cb(g_object_get_data(G_OBJECT(block), "signal-cb")))
            return 8;
        blocking_refreshed = g_string_new(NULL);
        trigger_block_switch(block, FALSE, "block_off");
        trigger_block_switch(block, TRUE, "block_on");
        return 0;
    }
    if (g_str_equal(mode, "check")) {
        print_result("check", row, show_us);
        return 0;
    }
    if (!g_str_equal(mode, "click"))
        return 2;
    GtkWidget *button = g_object_get_data(G_OBJECT(row), "button");
    if (!visible_of(button))
        return 4;

    /* Forget the opening status check when measuring the click handler. */
    g_atomic_int_set(&lookup_calls, 0);
    g_atomic_int_set(&desktop_calls, 0);
    g_atomic_int_set(&write_calls, 0);
    g_atomic_int_set(&sync_on_main, 0);
    start = g_get_monotonic_time();
    GCallback cb = ptr_cb(g_object_get_data(G_OBJECT(button), "click-cb"));
    if (!cb)
        return 5;
    ((void (*)(GtkButton *, gpointer))(void *)cb)((GtkButton *)button,
                                                g_object_get_data(G_OBJECT(button), "click-data"));
    gint64 click_us = g_get_monotonic_time() - start;
    if (!wait_until(click_ready, row, 5 * G_USEC_PER_SEC))
        return 6;
    print_result("click", row, click_us);
    return 0;
}
"""


class BrowserPrefs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if not (shutil.which("cc") and shutil.which("pkg-config")):
            raise unittest.SkipTest("needs cc and pkg-config")
        if subprocess.run(["pkg-config", "--exists", "gio-unix-2.0"]).returncode:
            raise unittest.SkipTest("needs the GIO unix development files")
        cls.tmp = tempfile.TemporaryDirectory(prefix="andesite-browser-prefs.")
        root = Path(cls.tmp.name)
        desktop = root / "org.andesite.Browser.desktop"
        desktop.write_text("[Desktop Entry]\nType=Application\nName=Andesite Browser\nExec=true\n")
        cls.env = dict(os.environ, TEST_DESKTOP=str(desktop))
        source = PREFS.read_text().replace('#include "browser.h"\n', "", 1)
        harness = root / "prefs.c"
        harness.write_text(STUBS + source + WRAPPERS + MAIN)
        cls.binary = root / "prefs"
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gio-unix-2.0", "gio-2.0"], text=True))
        wraps = [
            "-Wl,--wrap=g_app_info_get_default_for_uri_scheme",
            "-Wl,--wrap=g_app_info_get_default_for_type",
            "-Wl,--wrap=g_app_info_set_as_default_for_type",
            "-Wl,--wrap=g_desktop_app_info_new",
        ]
        result = subprocess.run(
            ["cc", "-O2", "-Wall", "-Wextra", "-Wno-unused-parameter", "-Werror",
             "-o", str(cls.binary), str(harness), *flags, *wraps],
            text=True, capture_output=True, timeout=30)
        if result.returncode != 0:
            raise AssertionError("cannot compile the Browser prefs harness:\n" + result.stderr)

    @classmethod
    def tearDownClass(cls):
        if hasattr(cls, "tmp"):
            cls.tmp.cleanup()

    def run_harness(self, *args):
        result = subprocess.run([str(self.binary), *args], env=self.env, text=True,
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        return dict(line.split("=", 1) for line in result.stdout.splitlines())

    def test_status_check_is_off_main_loop_and_updates_row(self):
        # GIO lookups are artificially slowed to make main-loop blocking obvious.
        out = self.run_harness("check", "1", "100000")
        self.assertEqual(out["check_sync_on_main"], "0",
                         "status check called synchronous GIO on the main thread")
        self.assertEqual(out["check_lookups"], "4")
        self.assertLess(int(out["check_show_us"]), 200000,
                        "prefs_show waited for the default-browser check")
        self.assertEqual(out["check_subtitle"], "Links open here")
        self.assertEqual(out["check_visible"], "0")

        other = self.run_harness("check", "0")
        self.assertEqual(other["check_sync_on_main"], "0")
        self.assertGreaterEqual(int(other["check_lookups"]), 1)
        self.assertEqual(other["check_subtitle"], "Another browser opens links")
        self.assertEqual(other["check_visible"], "1")

    def test_make_default_is_off_main_loop_and_updates_row(self):
        out = self.run_harness("click", "0", "100000", "0")
        self.assertEqual(out["click_sync_on_main"], "0",
                         "Make default called synchronous GIO on the main thread")
        self.assertEqual(out["click_writes"], "4")
        self.assertEqual(out["click_desktop_calls"], "1")
        self.assertEqual(out["click_lookups"], "4")
        self.assertLess(int(out["click_show_us"]), 200000,
                        "Make default blocked the main thread")
        self.assertEqual(out["click_subtitle"], "Links open here")
        self.assertEqual(out["click_visible"], "0")
        self.assertEqual(out["click_sensitive"], "1")

    def test_make_default_failure_is_reported_and_keeps_button(self):
        out = self.run_harness("click", "0", "0", "1")
        self.assertEqual(out["click_sync_on_main"], "0")
        self.assertEqual(out["click_writes"], "4")
        self.assertEqual(out["click_toast"], "write refused")
        self.assertEqual(out["click_subtitle"], "Another browser opens links")
        self.assertEqual(out["click_visible"], "1")
        self.assertEqual(out["click_sensitive"], "1")

    def test_block_switch_refreshes_open_tabs_in_every_window(self):
        out = self.run_harness("block", "1")
        for state, value in (("off", "false"), ("on", "true")):
            prefix = f"block_{state}"
            self.assertEqual(out[f"{prefix}_key"], "block")
            self.assertEqual(out[f"{prefix}_value"], value)
            self.assertEqual(out[f"{prefix}_refreshes"], "3")
            self.assertEqual(out[f"{prefix}_order"], "w1t0,w1t1,w2t0")


if __name__ == "__main__":
    unittest.main()
