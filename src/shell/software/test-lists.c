/* Synthetic lifecycle checks for the Installed and Updates pages: overlapping
 * list requests and a page closed while requests are still outstanding. */
#include "software.h"
#include <string.h>

static GPtrArray *fake_apps, *test_calls;
static GList *watchers;

typedef struct { AndesiteFunc fn; gpointer data; } Watcher;

typedef struct {
    GAsyncReadyCallback callback;
    gpointer user_data;
    GCancellable *cancel;
    GVariant *reply;
    GError *error;
} TestCall;

static void call_free(gpointer p)
{
    TestCall *c = p;
    g_clear_object(&c->cancel);
    g_clear_pointer(&c->reply, g_variant_unref);
    g_clear_error(&c->error);
    g_free(c);
}

static void reset_stubs(void)
{
    g_list_free_full(watchers, g_free);
    watchers = NULL;
    if (test_calls)
        g_ptr_array_unref(test_calls);
    test_calls = g_ptr_array_new_with_free_func(call_free);
    if (fake_apps)
        g_ptr_array_set_size(fake_apps, 0);
    else
        fake_apps = g_ptr_array_new();
}

GPtrArray *store_apps(void) { return fake_apps; }
App *store_app_of(const char *package) { return NULL; }
gboolean store_ready(void) { return TRUE; }
void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    Watcher *w = g_new0(Watcher, 1);
    w->fn = fn;
    w->data = data;
    watchers = g_list_append(watchers, w);
}
AndesiteJob *store_job(const char *package) { return NULL; }
void store_start(GtkWidget *widget, const char *method, const char *const *packages, const char *key, const char *reason) {}
gboolean foreign_package(const char *package) { return g_str_has_prefix(package, "debian-"); }
const char *foreign_title(void) { return "Debian"; }
void show_details(const char *package) {}
GtkWidget *app_icon(const char *icon, int size)
{
    (void)icon;
    (void)size;
    return gtk_image_new();
}
GtkWidget *page_scroller(GtkWidget *child, int width)
{
    (void)width;
    return child;
}
void widget_clear(GtkWidget *box)
{
    GtkWidget *child;
    while ((child = gtk_widget_get_first_child(box)))
        gtk_box_remove(GTK_BOX(box), child);
}
GtkWidget *job_bar_new(const char *key)
{
    (void)key;
    return gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
}

gboolean andesite_launch(const char *desktop_id, const char *uri) { return FALSE; }
void andesite_toast(GtkWidget *widget, const char *format, ...) {}
void andesite_label(gpointer widget, const char *text) {}
void andesite_describe(gpointer widget, const char *text) {}
void andesite_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
}
void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data) {}
gboolean andesite_system_available(void) { return TRUE; }
gint64 andesite_get_int(const char *iface, const char *prop, gint64 fallback) { return fallback; }
gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback) { return fallback; }
char *andesite_error_text(const GError *error) { return NULL; }
const char *andesite_dict_string(GVariant *dict, const char *key) { return ""; }
gboolean andesite_dict_bool(GVariant *dict, const char *key) { return FALSE; }
guint64 andesite_dict_uint(GVariant *dict, const char *key) { return 0; }
char **andesite_dict_strv(GVariant *dict, const char *key) { return NULL; }

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    TestCall *c = g_new0(TestCall, 1);
    c->callback = callback;
    c->user_data = user_data;
    c->cancel = cancellable ? g_object_ref(cancellable) : NULL;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    g_ptr_array_add(test_calls, c);
}

GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    TestCall *c = (TestCall *)result;
    if (c->error && error)
        g_propagate_error(error, g_error_copy(c->error));
    return c->reply ? g_variant_ref(c->reply) : NULL;
}

static void trigger_load(void)
{
    g_assert_nonnull(watchers);
    Watcher *w = watchers->data;
    w->fn(w->data);
}

static void destroy_page(GtkWidget *page)
{
    GtkWidget *window = gtk_window_new();
    gtk_window_set_child(GTK_WINDOW(window), page);
    gtk_window_destroy(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static void deliver_late_error(TestCall *c)
{
    c->error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "late answer");
    c->callback(NULL, (GAsyncResult *)c, c->user_data);
}

static void test_installed_overlap_close(void)
{
    reset_stubs();
    GtkWidget *page = installed_new();
    trigger_load();
    trigger_load();
    g_assert_cmpuint(test_calls->len, ==, 2);
    TestCall *first = g_ptr_array_index(test_calls, 0), *last = g_ptr_array_index(test_calls, 1);
    /* Starting a newer load cancels the earlier one. */
    g_assert_true(g_cancellable_is_cancelled(first->cancel));
    g_assert_false(g_cancellable_is_cancelled(last->cancel));
    /* Closing the page cancels every outstanding load. */
    destroy_page(page);
    g_assert_true(g_cancellable_is_cancelled(last->cancel));
    /* A late answer after the page is gone must not touch the freed page. */
    deliver_late_error(first);
    deliver_late_error(last);
}

static void test_updates_overlap_close(void)
{
    reset_stubs();
    GtkWidget *page = updates_new();
    trigger_load();
    trigger_load();
    g_assert_cmpuint(test_calls->len, ==, 2);
    TestCall *first = g_ptr_array_index(test_calls, 0), *last = g_ptr_array_index(test_calls, 1);
    g_assert_true(g_cancellable_is_cancelled(first->cancel));
    g_assert_false(g_cancellable_is_cancelled(last->cancel));
    destroy_page(page);
    g_assert_true(g_cancellable_is_cancelled(last->cancel));
    deliver_late_error(first);
    deliver_late_error(last);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    gtk_init();
    g_test_add_func("/software/lists/installed overlap and close", test_installed_overlap_close);
    g_test_add_func("/software/lists/updates overlap and close", test_updates_overlap_close);
    return g_test_run();
}
