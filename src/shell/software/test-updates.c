/* The Updates page must show a ListUpdates failure, not claim it is up to date. */
#include "software.h"

typedef struct {
    GAsyncReadyCallback callback;
    gpointer data;
    GCancellable *cancel;
    char *method;
} Pending;
static GPtrArray *pending;
static gboolean system_available = TRUE;
static gint64 last_check;
static guint sent;
static AndesiteFunc watch_fn;
static gpointer watch_data;
static GWeakRef watch_lifetime;
static guint reloads, options;
static gboolean checking;
static AndesiteFunc props_fn;
static gpointer props_data;
static GWeakRef props_lifetime;
static char *pending_method;

AndesiteJob *store_job(const char *package)
{
    return checking && g_str_equal(package, "refresh") ? GINT_TO_POINTER(1) : NULL;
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
    if (g_str_equal(method, "ListUpdates")) {
        g_assert_null(params);
        sent++;
    } else {
        g_assert_true(g_str_equal(method, "SetAutoCheck") || g_str_equal(method, "SetAutoInstall"));
        g_assert_true(g_variant_is_of_type(params, G_VARIANT_TYPE("(b)")));
        g_variant_unref(g_variant_ref_sink(params));
        options++;
    }
    g_free(pending_method);
    pending_method = g_strdup(method);
    Pending *call = g_new0(Pending, 1);
    call->callback = callback;
    call->data = user_data;
    call->cancel = cancellable ? g_object_ref(cancellable) : NULL;
    call->method = g_strdup(method);
    g_ptr_array_add(pending, call);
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
    const char *value = "";
    g_variant_lookup(dict, key, "&s", &value);
    return value;
}

guint64 andesite_dict_uint(GVariant *dict, const char *key)
{
    guint64 value = 0;
    g_variant_lookup(dict, key, "t", &value);
    return value;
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
    g_weak_ref_set(&props_lifetime, lifetime);
    props_fn = fn;
    props_data = data;
    fn(data);
}

void store_watch(gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    g_weak_ref_set(&watch_lifetime, lifetime);
    watch_fn = fn;
    watch_data = data;
    fn(data);
}

App *store_app_of(const char *package)
{
    (void)package;
    return NULL;
}

gboolean foreign_package(const char *package)
{
    return g_str_has_prefix(package, "debian-");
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
    GtkWidget *scroll = gtk_scrolled_window_new(), *clamp = adw_clamp_new();
    adw_clamp_set_maximum_size(ADW_CLAMP(clamp), width);
    adw_clamp_set_child(ADW_CLAMP(clamp), child);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), clamp);
    return scroll;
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

static void notify_store(void)
{
    g_autoptr(GtkWidget) page = g_weak_ref_get(&watch_lifetime);
    if (page) {
        reloads++;
        watch_fn(watch_data);
    }
}

static void notify_props(void)
{
    g_autoptr(GtkWidget) page = g_weak_ref_get(&props_lifetime);
    if (page)
        props_fn(props_data);
}

static Pending *pop(guint index)
{
    g_assert_cmpuint(index, <, pending->len);
    return g_ptr_array_steal_index(pending, index);
}

static void complete(guint index, const char *error, const char *package)
{
    Pending *call = pop(index);
    g_autoptr(GTask) task = g_task_new(NULL, call->cancel, NULL, NULL);
    if (error)
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", error);
    else if (!g_str_equal(call->method, "ListUpdates"))
        g_task_return_pointer(task, g_variant_ref_sink(g_variant_new("()")), (GDestroyNotify)g_variant_unref);
    else {
        GVariantBuilder list, item;
        g_variant_builder_init(&list, G_VARIANT_TYPE("aa{sv}"));
        if (package) {
            g_variant_builder_init(&item, G_VARIANT_TYPE("a{sv}"));
            g_variant_builder_add(&item, "{sv}", "name", g_variant_new_string(package));
            g_variant_builder_add(&item, "{sv}", "installed", g_variant_new_string("1"));
            g_variant_builder_add(&item, "{sv}", "version", g_variant_new_string("2"));
            g_variant_builder_add(&item, "{sv}", "size", g_variant_new_uint64(32));
            g_variant_builder_add_value(&list, g_variant_builder_end(&item));
        }
        GVariant *value = g_variant_builder_end(&list);
        g_task_return_pointer(task, g_variant_ref_sink(g_variant_new_tuple(&value, 1)),
                              (GDestroyNotify)g_variant_unref);
    }
    call->callback(NULL, G_ASYNC_RESULT(task), call->data);
    g_clear_object(&call->cancel);
    g_free(call->method);
    g_free(call);
}

static GtkWidget *find_status(GtkWidget *widget)
{
    if (ADW_IS_STATUS_PAGE(widget))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_status(child);
        if (found)
            return found;
    }
    return NULL;
}

static GtkWidget *page_new(Updates **state)
{
    GtkWidget *page = g_object_ref_sink(updates_new());
    GtkWidget *status = find_status(page);
    g_assert_nonnull(status);
    *state = g_object_get_data(G_OBJECT(gtk_widget_get_parent(status)), "updates");
    g_assert_nonnull(*state);
    return page;
}

static const char *title(Updates *u)
{
    return adw_status_page_get_title(ADW_STATUS_PAGE(u->status));
}

static void init_fixture(void)
{
    pending = g_ptr_array_new();
    sent = reloads = options = 0;
    checking = FALSE;
    system_available = TRUE;
    g_weak_ref_init(&watch_lifetime, NULL);
    g_weak_ref_init(&props_lifetime, NULL);
}

static void end_fixture(void)
{
    g_assert_cmpuint(pending->len, ==, 0);
    g_ptr_array_unref(pending);
    g_weak_ref_clear(&watch_lifetime);
    g_weak_ref_clear(&props_lifetime);
    g_clear_pointer(&pending_method, g_free);
}

static void test_error(void)
{
    init_fixture();
    Updates *u;
    GtkWidget *page = page_new(&u);
    g_assert_cmpstr(pending_method, ==, "ListUpdates");
    complete(0, "Could not read the updates", NULL);
    g_assert_cmpstr(title(u), ==, "Could Not Check for Updates");
    g_assert_cmpstr(adw_status_page_get_icon_name(ADW_STATUS_PAGE(u->status)), ==, "dialog-error-symbolic");
    g_assert_cmpstr(adw_status_page_get_description(ADW_STATUS_PAGE(u->status)), ==, "Could not read the updates");
    g_assert_false(gtk_widget_get_visible(u->all));
    g_assert_true(gtk_widget_get_visible(u->check));
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(u->check)), ==, "Check Now");
    g_assert_cmpstr(gtk_actionable_get_action_name(GTK_ACTIONABLE(u->check)), ==, "app.refresh");
    notify_store();
    complete(0, NULL, NULL);
    g_assert_cmpstr(title(u), ==, "Everything Is Up to Date");
    g_assert_cmpstr(adw_status_page_get_icon_name(ADW_STATUS_PAGE(u->status)), ==, "object-select-symbolic");
    g_assert_cmpstr(adw_status_page_get_description(ADW_STATUS_PAGE(u->status)), ==, "Never checked for updates");
    checking = TRUE;
    notify_props();
    g_assert_cmpstr(title(u), ==, "Checking for Updates");
    g_assert_false(gtk_widget_get_visible(u->check));
    checking = FALSE;
    notify_props();
    g_assert_true(gtk_widget_get_visible(u->check));
    g_object_unref(page);
    end_fixture();
}

static void test_pending(void)
{
    init_fixture();
    Updates *u;
    GtkWidget *page = page_new(&u);
    g_assert_cmpstr(title(u), ==, "Loading Updates");
    g_assert_false(gtk_widget_get_visible(u->all));
    complete(0, NULL, NULL);
    g_assert_cmpstr(title(u), ==, "Everything Is Up to Date");
    g_object_unref(page);
    end_fixture();
}

static void test_order(void)
{
    init_fixture();
    Updates *u;
    GtkWidget *page = page_new(&u);
    notify_store();
    /* Either overlapping (old implementation), or one serialized request and
     * a deferred fresh load. In both cases the newest success must win. */
    if (pending->len > 1) {
        complete(1, NULL, "debian-paint");
        complete(0, "Older reply", NULL);
    } else {
        complete(0, "Older reply", NULL);
        g_assert_cmpstr(title(u), ==, "Loading Updates");
        complete(0, NULL, "debian-paint");
    }
    g_assert_cmpstr(title(u), ==, "Updates Are Available");
    g_assert_true(gtk_widget_get_visible(u->all));
    g_assert_cmpuint(u->count, ==, 1);
    g_assert_cmpuint(u->total, ==, 32);
    g_assert_nonnull(gtk_widget_get_first_child(u->holder));
    g_object_unref(page);
    end_fixture();
}

static void test_coalesce(void)
{
    init_fixture();
    Updates *u;
    GtkWidget *page = page_new(&u);
    for (guint i = 0; i < 100; i++)
        notify_store();
    g_assert_cmpuint(sent, ==, 1);
    complete(0, NULL, "debian-old");
    g_assert_cmpuint(sent, ==, 2);
    g_assert_cmpuint(u->count, ==, 0);
    complete(0, NULL, "debian-new");
    g_assert_cmpuint(u->count, ==, 1);
    g_assert_cmpuint(sent, ==, 2);
    g_object_unref(page);
    end_fixture();
}

static void test_close(void)
{
    init_fixture();
    Updates *u;
    GtkWidget *page = page_new(&u);
    GWeakRef body;
    g_weak_ref_init(&body, u->box);
    g_object_unref(page);
    g_autoptr(GtkWidget) retained = g_weak_ref_get(&body);
    g_assert_null(retained);
    g_weak_ref_clear(&body);
    g_assert_nonnull(((Pending *)pending->pdata[0])->cancel);
    g_assert_true(g_cancellable_is_cancelled(((Pending *)pending->pdata[0])->cancel));
    notify_store();
    g_assert_cmpuint(sent, ==, 1);
    complete(0, NULL, "debian-old");
    end_fixture();
}

static void test_reconnect(void)
{
    init_fixture();
    Updates *u;
    GtkWidget *page = page_new(&u);
    system_available = FALSE;
    notify_props();
    notify_store();
    g_assert_cmpstr(title(u), ==, "Updates Are Not Available");
    complete(0, NULL, "debian-obsolete");
    g_assert_cmpuint(sent, ==, 1);
    g_assert_cmpuint(u->count, ==, 0);
    g_assert_cmpstr(title(u), ==, "Updates Are Not Available");
    system_available = TRUE;
    notify_props();
    g_assert_cmpstr(title(u), ==, "Loading Updates");
    notify_store();
    complete(0, NULL, "debian-fresh");
    g_assert_cmpstr(title(u), ==, "Updates Are Available");
    g_assert_cmpuint(u->count, ==, 1);
    g_object_unref(page);
    end_fixture();
}

static void test_close_with_option(void)
{
    init_fixture();
    Updates *u;
    GtkWidget *page = page_new(&u);
    gtk_switch_set_active(u->auto_install, TRUE);
    g_assert_cmpuint(options, ==, 1);
    g_assert_cmpuint(pending->len, ==, 2);
    g_assert_null(((Pending *)pending->pdata[1])->cancel);
    GWeakRef body;
    g_weak_ref_init(&body, u->box);
    g_object_unref(page);
    g_autoptr(GtkWidget) retained = g_weak_ref_get(&body);
    g_assert_null(retained);
    g_weak_ref_clear(&body);
    g_assert_true(g_cancellable_is_cancelled(((Pending *)pending->pdata[0])->cancel));
    notify_props();
    notify_store();
    complete(1, NULL, NULL); /* a confirmed option request may finish after the page closes */
    complete(0, NULL, "debian-old");
    g_assert_cmpuint(sent, ==, 1);
    g_assert_cmpuint(options, ==, 1);
    end_fixture();
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/updates/error-retry", test_error);
    g_test_add_func("/updates/pending", test_pending);
    g_test_add_func("/updates/order", test_order);
    g_test_add_func("/updates/coalesce", test_coalesce);
    g_test_add_func("/updates/close", test_close);
    g_test_add_func("/updates/reconnect", test_reconnect);
    g_test_add_func("/updates/close-with-option", test_close_with_option);
    return g_test_run();
}
