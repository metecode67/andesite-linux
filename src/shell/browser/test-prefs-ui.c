/* Real GTK dialog/application lifecycle with controlled, non-mutating GIO
 * associations. Each Meson invocation runs in test-session's disposable home. */
#include "browser.h"
#include <gio/gdesktopappinfo.h>
#include <glib/gstdio.h>
#include <stdarg.h>
#include <string.h>

static AdwApplication *app;
static GtkWidget *window1, *window2, *row1, *row2;
static gint started, completed;
static gboolean quit_mode, close_origin, checked;
static gint64 begin;
static GThread *ui;
static GMutex lock;
static GCond go;
static gboolean blocked = TRUE;
static char *desktop;

static gboolean external_mode;
static GtkWidget *external_tab;
static gint external_phase, external_lookups, external_launches, external_ticks;
static gint64 external_phase_start, external_call_us;
static char *external_launched, *external_toast;

const struct SearchEngine search_engines[] = {
    {"test", "Test", "https://example.invalid/"}, {NULL, NULL, NULL},
};
GtkApplication *browser_app(void) { return GTK_APPLICATION(app); }
char *pref_get(const char *key, const char *fallback) { return g_strdup(fallback); }
gboolean pref_bool(const char *key, gboolean fallback) { return fallback; }
void pref_set(const char *key, const char *value) {}
void session_changed(void) {}
void browser_clear_website_data(GtkWidget *w) {}
void store_forget_sites(void) {}
WebKitUserContentFilter *browser_filter(void) { return NULL; }
WebKitWebContext *browser_context(void) { return NULL; }
WebKitNetworkSession *browser_session(gboolean private) { (void)private; return NULL; }
WebKitSettings *browser_settings(void) { return NULL; }
char *origin_of(const char *uri) { (void)uri; return NULL; }
char *store_site(const char *origin, const char *key) { (void)origin; (void)key; return g_strdup(""); }
void store_set_site(const char *origin, const char *key, const char *value) { (void)origin; (void)key; (void)value; }
GPtrArray *store_bookmarks(const char *text) { (void)text; return g_ptr_array_new(); }
GPtrArray *store_top(int limit) { (void)limit; return g_ptr_array_new(); }
gboolean store_is_bookmark(const char *uri) { (void)uri; return FALSE; }
SiteDecision store_site_decision(const char *origin, const char **keys) { (void)origin; (void)keys; return SITE_ASK; }
void store_visit(const char *uri, const char *title) { (void)title; (void)uri; }
void store_title(const char *uri, const char *title) { (void)uri; (void)title; }
char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{ (void)iface; (void)prop; return g_strdup(fallback); }
gboolean andesite_system_available(void) { return FALSE; }
void andesite_when_ready(const char *iface, gpointer lifetime, void (*fn)(gpointer), gpointer data, GDestroyNotify destroy)
{ (void)iface; (void)lifetime; fn(data); if (destroy) destroy(data); }
void andesite_label(gpointer widget, const char *text) { (void)widget; (void)text; }
void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list args;
    va_start(args, format);
    g_free(external_toast);
    external_toast = g_strdup_vprintf(format, args);
    va_end(args);
    if (!external_mode)
        g_assert_not_reached();
}

GDesktopAppInfo *__wrap_g_desktop_app_info_new(const char *id)
{
    return g_desktop_app_info_new_from_filename(desktop);
}

GAppInfo *__wrap_g_app_info_get_default_for_uri_scheme(const char *scheme)
{
    g_assert_false(external_mode);
    g_assert_true(g_thread_self() != ui);
    return g_atomic_int_get(&completed) >= 4
        ? G_APP_INFO(__wrap_g_desktop_app_info_new("org.andesite.Browser.desktop")) : NULL;
}

GAppInfo *__wrap_g_app_info_get_default_for_type(const char *type, gboolean supported)
{
    return __wrap_g_app_info_get_default_for_uri_scheme(type);
}

gboolean __wrap_g_app_info_set_as_default_for_type(GAppInfo *info, const char *type, GError **error)
{
    g_assert_false(external_mode);
    g_assert_true(g_thread_self() != ui);
    if (g_atomic_int_add(&started, 1) == 0) {
        g_mutex_lock(&lock);
        while (blocked)
            g_cond_wait(&go, &lock);
        g_mutex_unlock(&lock);
    }
    // Model several separate writes. No host associations are read or written.
    g_usleep(40 * 1000);
    g_atomic_int_inc(&completed);
    return TRUE;
}

typedef struct { GTask *task; char *uri; } DelayedCall;

static gboolean finish_lookup(gpointer data)
{
    DelayedCall *call = data;
    GDesktopAppInfo *info = g_desktop_app_info_new_from_filename(desktop);
    g_task_return_pointer(call->task, info, g_object_unref);
    g_object_unref(call->task);
    g_free(call->uri);
    g_free(call);
    return G_SOURCE_REMOVE;
}

extern void __real_g_app_info_get_default_for_uri_scheme_async(const char *, GCancellable *, GAsyncReadyCallback, gpointer);
extern void __real_g_app_info_launch_uris_async(GAppInfo *, GList *, GAppLaunchContext *, GCancellable *, GAsyncReadyCallback, gpointer);

void __wrap_g_app_info_get_default_for_uri_scheme_async(const char *scheme, GCancellable *cancel,
                                                       GAsyncReadyCallback callback, gpointer user_data)
{
    g_assert_true(external_mode);
    g_assert_true(g_thread_self() == ui);
    g_atomic_int_inc(&external_lookups);
    DelayedCall *call = g_new0(DelayedCall, 1);
    call->task = g_task_new(NULL, cancel, callback, user_data);
    g_task_set_source_tag(call->task, (gpointer)__real_g_app_info_get_default_for_uri_scheme_async);
    g_task_set_check_cancellable(call->task, FALSE);
    call->uri = g_strdup(scheme);
    g_timeout_add(300, finish_lookup, call);
}

static gboolean finish_launch(gpointer data)
{
    DelayedCall *call = data;
    g_free(external_launched);
    external_launched = g_strdup(call->uri);
    g_atomic_int_inc(&external_launches);
    g_task_return_boolean(call->task, TRUE);
    g_object_unref(call->task);
    g_free(call->uri);
    g_free(call);
    return G_SOURCE_REMOVE;
}

void __wrap_g_app_info_launch_uris_async(GAppInfo *info, GList *uris, GAppLaunchContext *context,
                                         GCancellable *cancel, GAsyncReadyCallback callback, gpointer user_data)
{
    g_assert_true(external_mode);
    g_assert_true(g_thread_self() == ui);
    g_atomic_int_set(&external_ticks, 0);
    DelayedCall *call = g_new0(DelayedCall, 1);
    call->task = g_task_new(info, cancel, callback, user_data);
    g_task_set_source_tag(call->task, (gpointer)__real_g_app_info_launch_uris_async);
    g_task_set_check_cancellable(call->task, FALSE);
    call->uri = g_strdup(uris && uris->data ? (const char *)uris->data : "");
    g_timeout_add(300, finish_launch, call);
}

gboolean __wrap_g_app_info_launch_uris(GAppInfo *info, GList *uris, GAppLaunchContext *context, GError **error)
{
    g_assert_not_reached();
    return FALSE;
}

static GtkWidget *find_row(GtkWidget *w)
{
    if (ADW_IS_ACTION_ROW(w) &&
        g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(w)), "Default browser") == 0)
        return w;
    for (GtkWidget *child = gtk_widget_get_first_child(w); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *row = find_row(child);
        if (row)
            return row;
    }
    return NULL;
}

static const char *subtitle(GtkWidget *row) { return adw_action_row_get_subtitle(ADW_ACTION_ROW(row)); }
static GtkWidget *button(GtkWidget *row) { return g_object_get_data(G_OBJECT(row), "button"); }

static GtkWidget *open_window(GtkWidget **window)
{
    *window = adw_application_window_new(GTK_APPLICATION(app));
    gtk_window_set_default_size(GTK_WINDOW(*window), 700, 650);
    adw_application_window_set_content(ADW_APPLICATION_WINDOW(*window), gtk_box_new(GTK_ORIENTATION_VERTICAL, 0));
    gtk_window_present(GTK_WINDOW(*window));
    // prefs_show only needs the parent widget; no WebKit instance is needed.
    prefs_show((BrowserWindow *)*window);
    AdwDialog *dialog = adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(*window));
    g_assert_nonnull(dialog);
    GtkWidget *row = find_row(GTK_WIDGET(dialog));
    g_assert_nonnull(row);
    return row;
}

static void release_writer(void)
{
    g_mutex_lock(&lock);
    blocked = FALSE;
    g_cond_signal(&go);
    g_mutex_unlock(&lock);
}

static gboolean step(gpointer unused)
{
    if (g_get_monotonic_time() - begin > 5 * G_TIME_SPAN_SECOND)
        g_error("Timed out waiting for default-browser UI");
    if (!g_atomic_int_get(&started)) {
        if (g_strcmp0(subtitle(row1), "Another browser opens links") == 0)
            g_signal_emit_by_name(button(row1), "clicked");
        return G_SOURCE_CONTINUE;
    }
    if (quit_mode) {
        // The worker is paused before its first write. Closing the last
        // application window must not make g_application_run return yet.
        g_assert_cmpint(g_atomic_int_get(&completed), ==, 0);
        gtk_window_destroy(GTK_WINDOW(window1));
        release_writer();
        return G_SOURCE_REMOVE;
    }
    if (!row2) {
        row2 = open_window(&window2);
        return G_SOURCE_CONTINUE;
    }
    if (!checked) {
        if (g_strcmp0(subtitle(row2), "Checking…") == 0)
            return G_SOURCE_CONTINUE;
        g_assert_cmpstr(subtitle(row2), ==, "Making default…");
        g_assert_false(gtk_widget_get_sensitive(button(row2)));
        // Even an already-queued activation cannot start a second worker.
        g_signal_emit_by_name(button(row2), "clicked");
        g_assert_cmpint(g_atomic_int_get(&started), ==, 1);
        checked = TRUE;
        if (close_origin) {
            gtk_window_destroy(GTK_WINDOW(window1));
            window1 = row1 = NULL;
        }
        release_writer();
        return G_SOURCE_CONTINUE;
    }
    if (g_atomic_int_get(&completed) >= 4 &&
        g_strcmp0(subtitle(close_origin ? row2 : row1), "Links open here") == 0) {
        g_assert_cmpstr(subtitle(row2), ==, "Links open here");
        if (row1)
            g_assert_false(gtk_widget_get_visible(button(row1)));
        g_assert_false(gtk_widget_get_visible(button(row2)));
        if (window1)
            gtk_window_destroy(GTK_WINDOW(window1));
        gtk_window_destroy(GTK_WINDOW(window2));
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean external_tick(gpointer unused)
{
    g_atomic_int_inc(&external_ticks);
    return G_SOURCE_CONTINUE;
}

static gboolean external_step(gpointer unused)
{
    gint64 now = g_get_monotonic_time();
    gint64 elapsed = now - external_phase_start;
    if (elapsed > 5 * G_TIME_SPAN_SECOND)
        g_error("Timed out waiting for the external-link launch");
    if (external_phase == 0) {
        gint64 start = g_get_monotonic_time();
        browser_tab_open_external(BROWSER_TAB(external_tab), "mailto:first@example.invalid");
        external_call_us = g_get_monotonic_time() - start;
        g_assert_cmpint(external_call_us, <, 100 * 1000);
        g_assert_cmpint(g_atomic_int_get(&external_lookups), ==, 1);
        external_phase = 1;
        external_phase_start = g_get_monotonic_time();
    } else if (external_phase == 1 && elapsed > 100 * 1000) {
        browser_tab_open_external(BROWSER_TAB(external_tab), "mailto:second@example.invalid");
        g_assert_cmpint(g_atomic_int_get(&external_lookups), ==, 2);
        g_assert_cmpint(g_atomic_int_get(&external_launches), ==, 0);
        external_phase = 2;
        external_phase_start = g_get_monotonic_time();
    } else if (external_phase == 2 && g_atomic_int_get(&external_launches) >= 1) {
        g_assert_cmpstr(external_launched, ==, "mailto:second@example.invalid");
        g_assert_cmpint(g_atomic_int_get(&external_lookups), ==, 2);
        g_assert_cmpint(g_atomic_int_get(&external_launches), ==, 1);
        g_assert_cmpint(g_atomic_int_get(&external_ticks), >=, 5);
        g_assert_null(external_toast);
        g_clear_object(&external_tab);
        g_application_release(G_APPLICATION(app));
        g_application_quit(G_APPLICATION(app));
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void activate(GApplication *application, gpointer data)
{
    if (external_mode) {
        g_application_hold(application);
        external_tab = GTK_WIDGET(g_object_ref_sink(browser_tab_new(FALSE, NULL)));
        external_phase = 0;
        external_phase_start = g_get_monotonic_time();
        g_timeout_add(20, external_tick, NULL);
        g_timeout_add(10, external_step, NULL);
        return;
    }
    row1 = open_window(&window1);
    begin = g_get_monotonic_time();
    g_timeout_add(20, step, NULL);
}

int main(int argc, char **argv)
{
    external_mode = argc > 1 && strcmp(argv[1], "external") == 0;
    quit_mode = argc > 1 && strcmp(argv[1], "quit") == 0;
    close_origin = argc > 1 && strcmp(argv[1], "close-origin") == 0;
    g_assert_nonnull(g_getenv("XDG_DATA_HOME"));
    // Create only a desktop entry for the wrapped getters to return.
    g_autofree char *fixture = g_build_filename(g_getenv("XDG_DATA_HOME"), "browser-prefs-ui", NULL);
    g_assert_cmpint(g_mkdir_with_parents(fixture, 0700), ==, 0);
    desktop = g_build_filename(fixture, "org.andesite.Browser.desktop", NULL);
    g_assert_true(g_file_set_contents(desktop, "[Desktop Entry]\nType=Application\nName=Andesite Browser\nExec=true\n", -1, NULL));

    ui = g_thread_self();
    app = adw_application_new(NULL, G_APPLICATION_NON_UNIQUE);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    int status = g_application_run(G_APPLICATION(app), 1, argv);
    g_assert_cmpint(status, ==, 0);
    if (external_mode) {
        g_assert_cmpint(external_call_us, <, 100 * 1000);
        g_assert_cmpint(g_atomic_int_get(&external_lookups), ==, 2);
        g_assert_cmpint(g_atomic_int_get(&external_launches), ==, 1);
        g_assert_cmpint(g_atomic_int_get(&external_ticks), >=, 5);
        g_assert_cmpstr(external_launched, ==, "mailto:second@example.invalid");
        g_assert_null(external_toast);
        g_assert_null(external_tab);
        g_free(external_launched);
        g_free(external_toast);
    } else {
        g_assert_cmpint(g_atomic_int_get(&started), ==, 4);
        g_assert_cmpint(g_atomic_int_get(&completed), ==, 4);
    }
    g_object_unref(app);
    g_unlink(desktop);
    g_free(desktop);
    g_rmdir(fixture);
    return 0;
}
