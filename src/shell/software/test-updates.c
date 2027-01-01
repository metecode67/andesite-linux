/* The Updates page must show a ListUpdates failure, not claim it is up to date. */
#include "software.h"

static GAsyncReadyCallback pending_callback;
static gpointer pending_data;
static gboolean system_available = TRUE;
static gint64 last_check;
static char *pending_method;

AndesiteJob *store_job(const char *package)
{
    (void)package;
    return NULL;
}

gboolean andesite_system_available(void) { return system_available; }

gint64 andesite_get_int(const char *iface, const char *prop, gint64 fallback)
{
    (void)iface;
    if (g_str_equal(prop, "LastCheck"))
        return last_check;
    if (g_str_equal(prop, "Updates"))
        return 0;
    return fallback;
}

gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback)
{
    (void)iface;
    if (g_str_equal(prop, "AutoCheck"))
        return TRUE;
    if (g_str_equal(prop, "AutoInstall"))
        return FALSE;
    if (g_str_equal(prop, "RebootNeeded"))
        return FALSE;
    return fallback;
}

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    (void)iface;
    (void)reason;
    (void)cancellable;
    g_assert_true(g_str_equal(method, "ListUpdates"));
    g_assert_null(params);
    g_free(pending_method);
    pending_method = g_strdup(method);
    pending_callback = callback;
    pending_data = user_data;
}

GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

char *andesite_error_text(const GError *error)
{
    if (!error || g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        return NULL;
    if (g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_SERVICE_UNKNOWN) ||
        g_error_matches(error, G_DBUS_ERROR, G_DBUS_ERROR_NAME_HAS_NO_OWNER))
        return g_strdup("The system service is not running");
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT))
        return g_strdup("The system service took too long to answer");
    return g_strdup(error->message);
}

const char *andesite_dict_string(GVariant *dict, const char *key)
{
    (void)dict;
    (void)key;
    return "";
}

guint64 andesite_dict_uint(GVariant *dict, const char *key)
{
    (void)dict;
    (void)key;
    return 0;
}

void andesite_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    (void)widget;
    (void)iface;
    (void)method;
    (void)params;
    (void)reason;
}

void andesite_label(gpointer widget, const char *text)
{
    (void)widget;
    (void)text;
}

void andesite_describe(gpointer widget, const char *text)
{
    (void)widget;
    (void)text;
}

void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    (void)format;
}

void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    (void)iface;
    (void)lifetime;
    (void)fn;
    (void)data;
}

void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    (void)lifetime;
    fn(data);
}

App *store_app_of(const char *package)
{
    (void)package;
    return NULL;
}

gboolean foreign_package(const char *package)
{
    (void)package;
    return FALSE;
}

const char *foreign_title(void) { return "Debian"; }

GtkWidget *app_icon(const char *icon, int size)
{
    (void)icon;
    (void)size;
    return gtk_image_new_from_icon_name("package-x-generic");
}

void store_start(GtkWidget *widget, const char *method, const char *const *packages, const char *key, const char *reason)
{
    (void)widget;
    (void)method;
    (void)packages;
    (void)key;
    (void)reason;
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

#include "updates.c"

static void complete_error(const char *message)
{
    g_assert_nonnull(pending_callback);
    GTask *task = g_task_new(NULL, NULL, NULL, NULL);
    g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", message);
    GAsyncReadyCallback callback = pending_callback;
    gpointer data = pending_data;
    pending_callback = NULL;
    pending_data = NULL;
    callback(NULL, G_ASYNC_RESULT(task), data);
    g_object_unref(task);
}

static void complete_empty_success(void)
{
    g_assert_nonnull(pending_callback);
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE("aa{sv}"));
    GVariant *list = g_variant_builder_end(&builder);
    GVariant *reply = g_variant_ref_sink(g_variant_new_tuple(&list, 1));
    GTask *task = g_task_new(NULL, NULL, NULL, NULL);
    g_task_return_pointer(task, reply, (GDestroyNotify)g_variant_unref);
    GAsyncReadyCallback callback = pending_callback;
    gpointer data = pending_data;
    pending_callback = NULL;
    pending_data = NULL;
    callback(NULL, G_ASYNC_RESULT(task), data);
    g_object_unref(task);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();

    GtkWidget *page = updates_new();
    g_object_ref_sink(page);
    Updates *u = g_object_get_data(G_OBJECT(page), "updates");
    g_assert_nonnull(u);
    g_assert_cmpstr(pending_method, ==, "ListUpdates");
    g_assert_cmpstr(adw_status_page_get_title(ADW_STATUS_PAGE(u->status)), ==, "Everything Is Up to Date");

    complete_error("Could not read the updates");
    g_assert_cmpstr(adw_status_page_get_title(ADW_STATUS_PAGE(u->status)), ==, "Could Not Check for Updates");
    g_assert_cmpstr(adw_status_page_get_icon_name(ADW_STATUS_PAGE(u->status)), ==, "dialog-error-symbolic");
    g_assert_cmpstr(adw_status_page_get_description(ADW_STATUS_PAGE(u->status)), ==, "Could not read the updates");
    g_assert_false(gtk_widget_get_visible(u->all));
    g_assert_true(gtk_widget_get_visible(u->check));
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(u->check)), ==, "Check Now");
    g_assert_cmpstr(gtk_actionable_get_action_name(GTK_ACTIONABLE(u->check)), ==, "app.refresh");

    /* A later successful load clears the old failure. */
    load(u);
    complete_empty_success();
    g_assert_cmpstr(adw_status_page_get_title(ADW_STATUS_PAGE(u->status)), ==, "Everything Is Up to Date");
    g_assert_cmpstr(adw_status_page_get_icon_name(ADW_STATUS_PAGE(u->status)), ==, "object-select-symbolic");
    g_assert_cmpstr(adw_status_page_get_description(ADW_STATUS_PAGE(u->status)), ==, "Never checked for updates");

    g_object_unref(page);
    g_clear_pointer(&pending_method, g_free);
    return 0;
}
