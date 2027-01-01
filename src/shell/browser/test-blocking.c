/* Use real Settings dialogs, Browser windows/tabs, the on-disk store, and
 * WebKit's rule compiler and filter managers. Fixture URLs are never loaded:
 * each window shows its start page and its web tabs stay in the background. */
#include "browser.h"
#include <glib/gstdio.h>
#include <ftw.h>

static AdwApplication *app;
static WebKitUserContentFilter *filter;
static WebKitUserContentManager *new_manager;
static GThread *ui;
static int ui_writes, worker_writes, disk_delay_ms;
static GMutex lock;
static GCond disk;
static gboolean pause_writer;

const struct SearchEngine search_engines[] = {{"fixture", "Fixture", "https://example.invalid/"}, {NULL, NULL, NULL}};
GtkApplication *browser_app(void) { return GTK_APPLICATION(app); }
WebKitUserContentFilter *browser_filter(void) { return filter; }
const char *browser_search_url(void) { return search_engines[0].url; }
WebKitNetworkSession *browser_session(gboolean priv) { return NULL; }
WebKitWebContext *browser_context(void) { g_assert_not_reached(); } /* no WebView */
WebKitSettings *browser_settings(void) { g_assert_not_reached(); }
void session_changed(void) {}
void session_flush(void) {}
void downloads_bind(GtkMenuButton *button, WebKitNetworkSession *session) {}
void library_show(BrowserWindow *window, const char *page) { g_assert_not_reached(); }
void browser_clear_website_data(GtkWidget *widget) { g_assert_not_reached(); }
/* Do not inspect the real desktop's default browser. */
GAppInfo *__wrap_g_app_info_get_default_for_uri_scheme(const char *scheme) { return NULL; }

extern WebKitUserContentManager *__real_webkit_user_content_manager_new(void);
extern void __real_webkit_user_content_manager_add_filter(WebKitUserContentManager *, WebKitUserContentFilter *);
extern void __real_webkit_user_content_manager_remove_filter(WebKitUserContentManager *, WebKitUserContentFilter *);
WebKitUserContentManager *__wrap_webkit_user_content_manager_new(void)
{
    return new_manager = __real_webkit_user_content_manager_new();
}
void __wrap_webkit_user_content_manager_add_filter(WebKitUserContentManager *manager, WebKitUserContentFilter *rule)
{
    g_assert_null(g_object_get_data(G_OBJECT(manager), "fixture-filter"));
    __real_webkit_user_content_manager_add_filter(manager, rule);
    g_object_set_data(G_OBJECT(manager), "fixture-filter", rule);
}
void __wrap_webkit_user_content_manager_remove_filter(WebKitUserContentManager *manager, WebKitUserContentFilter *rule)
{
    g_assert_true(g_object_get_data(G_OBJECT(manager), "fixture-filter") == rule);
    __real_webkit_user_content_manager_remove_filter(manager, rule);
    g_object_set_data(G_OBJECT(manager), "fixture-filter", NULL);
}

static void config_write(const char *path)
{
    if (!g_str_has_suffix(path, "/browser.ini"))
        return;
    if (g_thread_self() == ui) {
        ui_writes++;
    } else {
        g_mutex_lock(&lock);
        worker_writes++;
        g_cond_signal(&disk);
        while (pause_writer)
            g_cond_wait(&disk, &lock);
        g_mutex_unlock(&lock);
    }
    if (disk_delay_ms)
        g_usleep(disk_delay_ms * 1000);
}
extern gboolean __real_g_key_file_save_to_file(GKeyFile *, const char *, GError **);
extern gboolean __real_g_file_set_contents_full(const char *, const char *, gssize, GFileSetContentsFlags, int, GError **);
gboolean __wrap_g_key_file_save_to_file(GKeyFile *key, const char *path, GError **error)
{
    config_write(path);
    return __real_g_key_file_save_to_file(key, path, error);
}
gboolean __wrap_g_file_set_contents_full(const char *path, const char *data, gssize len, GFileSetContentsFlags flags, int mode, GError **error)
{
    config_write(path);
    return __real_g_file_set_contents_full(path, data, len, flags, mode, error);
}

static void compiled(GObject *store, GAsyncResult *result, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    filter = webkit_user_content_filter_store_save_finish(WEBKIT_USER_CONTENT_FILTER_STORE(store), result, &error);
    g_assert_no_error(error);
    g_assert_nonnull(filter);
}
static void compile_fixture(void)
{
    const char rule[] = "[{\"trigger\":{\"url-filter\":\"fixture-rule\"},\"action\":{\"type\":\"block\"}}]";
    g_autoptr(GBytes) bytes = g_bytes_new_static(rule, sizeof rule - 1);
    g_autoptr(WebKitUserContentFilterStore) store = webkit_user_content_filter_store_new(g_get_user_cache_dir());
    webkit_user_content_filter_store_save(store, "fixture", bytes, NULL, compiled, NULL);
    while (!filter)
        g_main_context_iteration(NULL, TRUE);
}
static BrowserWindow *window(gboolean priv)
{
    BrowserWindow *w = browser_window_new(priv);
    browser_window_open(w, NULL, TRUE);
    gtk_window_present(GTK_WINDOW(w));
    return w;
}
static BrowserTab *background(BrowserWindow *w, const char *uri)
{
    new_manager = NULL;
    BrowserTab *tab = browser_window_add(w, browser_tab_new(browser_window_is_private(w), NULL), FALSE, FALSE);
    browser_tab_open(tab, uri);
    g_assert_nonnull(new_manager);
    g_object_set_data(G_OBJECT(tab), "fixture-manager", new_manager); /* owned by tab */
    g_assert_null(browser_tab_view(tab));
    return tab;
}
static GtkWidget *find_row(GtkWidget *w, const char *title)
{
    if (ADW_IS_ACTION_ROW(w) && g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(w)), title) == 0)
        return w;
    for (GtkWidget *child = gtk_widget_get_first_child(w); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_row(child, title);
        if (found)
            return found;
    }
    return NULL;
}
static GtkWidget *row(BrowserWindow *w, const char *title)
{
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w));
    if (!dialog) {
        g_assert_true(gtk_widget_activate_action(GTK_WIDGET(w), "win.preferences", NULL));
        dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w));
    }
    g_assert_nonnull(dialog);
    GtkWidget *r = find_row(GTK_WIDGET(dialog), title);
    g_assert_nonnull(r);
    return r;
}
static void state(BrowserTab *tab, gboolean want)
{
    GObject *manager = g_object_get_data(G_OBJECT(tab), "fixture-manager");
    g_assert_cmpint(browser_tab_blocking(tab), ==, want);
    g_assert_true(g_object_get_data(manager, "fixture-filter") == (want ? filter : NULL));
    g_assert_null(browser_tab_view(tab));
}

static gint64 previous, longest;
static gboolean tick(gpointer unused)
{
    gint64 now = g_get_monotonic_time();
    if (previous)
        longest = MAX(longest, now - previous);
    previous = now;
    return G_SOURCE_CONTINUE;
}
static void run_for(guint ms)
{
    gint64 until = g_get_monotonic_time() + ms * 1000;
    while (g_get_monotonic_time() < until)
        g_main_context_iteration(NULL, TRUE);
}
static void run(gconstpointer arg)
{
    const char *mode = arg, *same = "https://same.invalid", *other = "https://other.invalid";
    gboolean global = g_str_equal(mode, "global"), forget = g_str_equal(mode, "forget");
    gboolean persist = g_str_equal(mode, "persist"), measure = g_str_equal(mode, "measure");
    ui = g_thread_self();
    adw_init();
    g_object_set(gtk_settings_get_default(), "gtk-enable-animations", FALSE, NULL);
    app = adw_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
    store_init();
    compile_fixture();
    if (forget) store_set_site(same, "block", "off");
    if (global) store_set_site(other, "block", "off");
    BrowserWindow *w1 = window(FALSE), *w2 = window(TRUE);
    GtkWidget *unrelated = gtk_application_window_new(GTK_APPLICATION(app));
    BrowserTab *a = background(w1, "https://same.invalid/one"), *b = background(w2, "https://SAME.invalid:443/two");
    BrowserTab *c = background(w2, "https://other.invalid/three");
    AdwSwitchRow *r1 = ADW_SWITCH_ROW(row(w1, "Block ads and trackers")), *r2 = ADW_SWITCH_ROW(row(w2, "Block ads and trackers"));
    state(a, !forget); state(b, !forget); state(c, !global);
    if (global) {
        adw_switch_row_set_active(r1, FALSE);
        state(a, FALSE); state(b, FALSE); state(c, FALSE);
        g_assert_false(adw_switch_row_get_active(r2));
        browser_tab_set_blocking(b, FALSE); /* late activation while globally disabled */
        gpointer gone_tab = a, gone_row = r1;
        g_object_add_weak_pointer(G_OBJECT(a), &gone_tab);
        g_object_add_weak_pointer(G_OBJECT(r1), &gone_row);
        gtk_window_destroy(GTK_WINDOW(w1));
        w1 = NULL;
        gint64 until = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while ((gone_tab || gone_row) && g_get_monotonic_time() < until) {
            while (g_main_context_iteration(NULL, FALSE)) {}
            g_usleep(1000);
        }
        g_assert_null(gone_tab);
        g_assert_null(gone_row);
        adw_switch_row_set_active(r2, TRUE);
        state(b, TRUE); state(c, FALSE);
    } else if (forget) {
        GtkWidget *button = g_object_get_data(G_OBJECT(row(w1, "Site permissions")), "button");
        g_signal_emit_by_name(button, "clicked");
        state(a, TRUE); state(b, TRUE); state(c, TRUE);
    } else if (g_str_equal(mode, "site")) {
        browser_tab_set_blocking(a, FALSE);
        state(a, FALSE); state(b, FALSE); state(c, TRUE);
        browser_tab_set_blocking(a, TRUE);
        state(a, TRUE); state(b, TRUE);
    } else if (persist || measure) {
        /* Hold only the first worker write; the GTK callback must not wait. */
        pause_writer = persist;
        disk_delay_ms = measure ? 130 : 0;
        guint heartbeat = g_timeout_add(5, tick, NULL);
        run_for(measure ? 400 : 50);
        tick(NULL); longest = 0;
        gint64 start = g_get_monotonic_time();
        adw_switch_row_set_active(r1, FALSE);
        gint64 elapsed = g_get_monotonic_time() - start;
        state(a, FALSE); state(b, FALSE); state(c, FALSE);
        if (persist) {
            g_assert_cmpint(ui_writes, ==, 0);
            gint64 until = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
            g_mutex_lock(&lock);
            while (!worker_writes) g_assert_true(g_cond_wait_until(&disk, &lock, until));
            g_mutex_unlock(&lock);
            for (guint i = 0; i < 16; i++) {
                adw_switch_row_set_active(r2, TRUE);
                adw_switch_row_set_active(r1, FALSE);
            }
            store_set_site(same, "zoom", "1.25");
            g_mutex_lock(&lock);
            pause_writer = FALSE;
            g_cond_signal(&disk);
            g_mutex_unlock(&lock);
        } else {
            run_for(150);
        }
        g_source_remove(heartbeat);
        gtk_window_destroy(GTK_WINDOW(w1)); gtk_window_destroy(GTK_WINDOW(w2));
        w1 = w2 = NULL;
        store_close(); /* after window close; no callback dispatch needed */
        if (persist) {
            g_assert_cmpint(ui_writes, ==, 0);
            g_assert_cmpint(worker_writes, ==, 2); /* first plus newest snapshot */
        }
        g_test_message("callback_us=%" G_GINT64_FORMAT " heartbeat_max_us=%" G_GINT64_FORMAT " ui_writes=%d worker_writes=%d", elapsed, longest, ui_writes, worker_writes);
        store_init();
        g_assert_false(pref_bool("block", TRUE));
        if (persist) {
            g_autofree char *zoom = store_site(same, "zoom");
            g_assert_cmpstr(zoom, ==, "1.25");
        }
    } else { g_error("Unknown mode: %s", mode); }
    gtk_window_destroy(GTK_WINDOW(unrelated));
    if (w1) gtk_window_destroy(GTK_WINDOW(w1));
    if (w2) gtk_window_destroy(GTK_WINDOW(w2));
    store_close();
    webkit_user_content_filter_unref(filter);
    g_object_unref(app);
}
static int remove_fixture(const char *path, const struct stat *st, int kind, struct FTW *where)
{
    return g_remove(path);
}

int main(int argc, char **argv)
{
    g_assert_cmpint(argc, ==, 2);
    const char *mode = argv[1];
    argc = 1;
    /* Isolate the writable profile even when invoked directly. Keep system
     * schemas and themes available to GTK, and the caller's display socket. */
    g_autofree char *profile = g_dir_make_tmp("andesite-filter-XXXXXX", NULL);
    g_assert_nonnull(profile);
    g_setenv("HOME", profile, TRUE);
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    const char *dirs[][2] = {{"XDG_CONFIG_HOME", "config"}, {"XDG_DATA_HOME", "data"},
                             {"XDG_CACHE_HOME", "cache"}, {"XDG_STATE_HOME", "state"}};
    for (guint i = 0; i < G_N_ELEMENTS(dirs); i++) {
        g_autofree char *path = g_build_filename(profile, dirs[i][1], NULL);
        g_assert_cmpint(g_mkdir(path, 0700), ==, 0);
        g_setenv(dirs[i][0], path, TRUE);
    }
    g_test_init(&argc, &argv, NULL);
    g_test_add_data_func("/browser/blocking", mode, run);
    int status = g_test_run();
    g_assert_cmpint(nftw(profile, remove_fixture, 16, FTW_DEPTH | FTW_PHYS), ==, 0);
    return status;
}
