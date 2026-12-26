/* Talking to andesited, with the permission prompt built in. */
#include "private.h"

static GHashTable *proxies; /* interface suffix -> GDBusProxy */

static GDBusConnection *bus(GBusType type, GDBusConnection **cache, gboolean *tried)
{
    if (!*cache && !*tried) {
        g_autoptr(GError) error = NULL;
        *tried = TRUE;
        *cache = g_bus_get_sync(type, NULL, &error);
        if (*cache)
            g_dbus_connection_set_exit_on_close(*cache, FALSE);
        else
            g_message("no %s bus: %s", type == G_BUS_TYPE_SYSTEM ? "system" : "session", error->message);
    }
    return *cache;
}

GDBusConnection *andesite_system_bus(void)
{
    static GDBusConnection *c; static gboolean tried;
    return bus(G_BUS_TYPE_SYSTEM, &c, &tried);
}

GDBusConnection *andesite_session_bus(void)
{
    static GDBusConnection *c; static gboolean tried;
    return bus(G_BUS_TYPE_SESSION, &c, &tried);
}

GDBusProxy *andesite_system(const char *iface)
{
    if (!proxies)
        proxies = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
    GDBusProxy *proxy = g_hash_table_lookup(proxies, iface);
    if (proxy || !andesite_system_bus())
        return proxy;

    g_autoptr(GError) error = NULL;
    g_autofree char *full = g_strconcat(SYSTEM_NAME ".", iface, NULL);
    proxy = g_dbus_proxy_new_sync(andesite_system_bus(), G_DBUS_PROXY_FLAGS_GET_INVALIDATED_PROPERTIES, NULL,
                                  SYSTEM_NAME, SYSTEM_PATH, full, NULL, &error);
    if (!proxy) {
        g_warning("%s: %s", full, error->message);
        return NULL;
    }
    g_dbus_proxy_set_default_timeout(proxy, 60 * 1000);
    g_hash_table_insert(proxies, g_strdup(iface), proxy);
    return proxy;
}

gboolean andesite_system_available(void)
{
    GDBusProxy *proxy = andesite_system("Host");
    g_autofree char *owner = proxy ? g_dbus_proxy_get_name_owner(proxy) : NULL;
    return owner != NULL;
}

/* --- Properties ----------------------------------------------------------- */

static GVariant *cached(const char *iface, const char *prop)
{
    GDBusProxy *proxy = andesite_system(iface);
    return proxy ? g_dbus_proxy_get_cached_property(proxy, prop) : NULL;
}

static gboolean variant_int(GVariant *v, gint64 *out)
{
    switch (g_variant_classify(v)) {
    case G_VARIANT_CLASS_BYTE:   *out = g_variant_get_byte(v);   return TRUE;
    case G_VARIANT_CLASS_INT16:  *out = g_variant_get_int16(v);  return TRUE;
    case G_VARIANT_CLASS_UINT16: *out = g_variant_get_uint16(v); return TRUE;
    case G_VARIANT_CLASS_INT32:  *out = g_variant_get_int32(v);  return TRUE;
    case G_VARIANT_CLASS_UINT32: *out = g_variant_get_uint32(v); return TRUE;
    case G_VARIANT_CLASS_INT64:  *out = g_variant_get_int64(v);  return TRUE;
    case G_VARIANT_CLASS_UINT64: *out = (gint64)MIN(g_variant_get_uint64(v), (guint64)G_MAXINT64); return TRUE;
    default: return FALSE;
    }
}

gboolean andesite_get_bool(const char *iface, const char *prop, gboolean fallback)
{
    g_autoptr(GVariant) v = cached(iface, prop);
    return v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) ? g_variant_get_boolean(v) : fallback;
}

double andesite_get_double(const char *iface, const char *prop, double fallback)
{
    g_autoptr(GVariant) v = cached(iface, prop);
    return v && g_variant_is_of_type(v, G_VARIANT_TYPE_DOUBLE) ? g_variant_get_double(v) : fallback;
}

gint64 andesite_get_int(const char *iface, const char *prop, gint64 fallback)
{
    g_autoptr(GVariant) v = cached(iface, prop);
    gint64 n;
    return v && variant_int(v, &n) ? n : fallback;
}

char *andesite_get_string(const char *iface, const char *prop, const char *fallback)
{
    g_autoptr(GVariant) v = cached(iface, prop);
    if (v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING))
        return g_variant_dup_string(v, NULL);
    return g_strdup(fallback);
}

/* --- Watching ------------------------------------------------------------- */

typedef struct {
    AndesiteFunc func;
    AndesiteSignalFunc signal_func;
    char *signal;
    gpointer data;
} Watch;

static void watch_free(gpointer p, GClosure *closure)
{
    Watch *w = p;
    g_free(w->signal);
    g_free(w);
}

static void on_properties(GDBusProxy *proxy, GVariant *changed, GStrv invalidated, Watch *w) { w->func(w->data); }
static void on_owner(GDBusProxy *proxy, GParamSpec *pspec, Watch *w) { w->func(w->data); }

static void on_signal(GDBusProxy *proxy, const char *sender, const char *name, GVariant *params, Watch *w)
{
    if (g_str_equal(name, w->signal))
        w->signal_func(params, w->data);
}

/* Connect with a private copy of `template`, dropped when `lifetime` goes away. */
static void connect_watch(GDBusProxy *proxy, const char *signal, GCallback cb, const Watch *template, gpointer lifetime)
{
    Watch *w = g_memdup2(template, sizeof *template);
    w->signal = g_strdup(template->signal);
    GClosure *closure = g_cclosure_new(cb, w, watch_free);
    g_object_watch_closure(G_OBJECT(lifetime), closure);
    g_signal_connect_closure(proxy, signal, closure, FALSE);
}

void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{
    GDBusProxy *proxy = andesite_system(iface);
    if (proxy) {
        Watch w = { .func = fn, .data = user_data };
        connect_watch(proxy, "g-properties-changed", G_CALLBACK(on_properties), &w, lifetime);
        connect_watch(proxy, "notify::g-name-owner", G_CALLBACK(on_owner), &w, lifetime);
    }
    fn(user_data);
}

void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime, AndesiteSignalFunc fn, gpointer user_data)
{
    GDBusProxy *proxy = andesite_system(iface);
    if (proxy) {
        Watch w = { .signal_func = fn, .signal = (char *)signal, .data = user_data };
        connect_watch(proxy, "g-signal", G_CALLBACK(on_signal), &w, lifetime);
    }
}

/* --- Calls ---------------------------------------------------------------- */

typedef struct {
    char *iface, *method, *reason;
    GVariant *params;
    gboolean asked;
} Call;

static void call_free(gpointer p)
{
    Call *c = p;
    g_free(c->iface);
    g_free(c->method);
    g_free(c->reason);
    g_clear_pointer(&c->params, g_variant_unref);
    g_free(c);
}

static gboolean is_remote(const GError *error, const char *name)
{
    g_autofree char *remote = error ? g_dbus_error_get_remote_error(error) : NULL;
    return remote && g_str_has_prefix(remote, ERROR_PREFIX) && g_str_equal(remote + strlen(ERROR_PREFIX), name);
}

static void call_start(GTask *task);

static void on_authenticated(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GTask) task = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = g_dbus_connection_call_finish(G_DBUS_CONNECTION(source), result, &error);
    gboolean granted = FALSE;

    if (reply)
        g_variant_get(reply, "(b)", &granted);
    if (granted)
        call_start(task);
    else if (reply)
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
    else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        g_task_return_error(task, g_steal_pointer(&error));
    else
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                                "This needs an administrator's permission, and the desktop could not ask for it");
}

static void on_called(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GTask) task = data;
    Call *c = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    GVariant *reply = g_dbus_proxy_call_finish(G_DBUS_PROXY(source), result, &error);

    if (reply) {
        g_task_return_pointer(task, reply, (GDestroyNotify)g_variant_unref);
    } else if (is_remote(error, "AuthRequired") && !c->asked && andesite_session_bus()) {
        const char *self = g_dbus_connection_get_unique_name(g_dbus_proxy_get_connection(G_DBUS_PROXY(source)));
        c->asked = TRUE;
        g_dbus_connection_call(andesite_session_bus(), SHELL_NAME, SHELL_PATH, SHELL_NAME, "Authenticate",
                               g_variant_new("(ss)", self, c->reason ? c->reason : "Change system settings"),
                               G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, G_MAXINT,
                               g_task_get_cancellable(task), on_authenticated, g_object_ref(task));
    } else {
        g_task_return_error(task, g_steal_pointer(&error));
    }
}

static void call_start(GTask *task)
{
    Call *c = g_task_get_task_data(task);
    GDBusProxy *proxy = andesite_system(c->iface);
    if (!proxy) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, "The system service is not running");
        return;
    }
    g_dbus_proxy_call(proxy, c->method, c->params, G_DBUS_CALL_FLAGS_NONE, -1,
                      g_task_get_cancellable(task), on_called, g_object_ref(task));
}

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    g_autoptr(GTask) task = g_task_new(NULL, cancellable, callback, user_data);
    Call *c = g_new0(Call, 1);
    c->iface = g_strdup(iface);
    c->method = g_strdup(method);
    c->reason = g_strdup(reason);
    c->params = params ? g_variant_ref_sink(params) : NULL;
    g_task_set_source_tag(task, andesite_call);
    g_task_set_task_data(task, c, call_free);
    call_start(task);
}

GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}

static void on_run(GObject *source, GAsyncResult *result, gpointer data)
{
    GWeakRef *weak = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autoptr(GObject) widget = g_weak_ref_get(weak);

    if (!reply) {
        g_autofree char *text = andesite_error_text(error);
        if (text && widget)
            andesite_toast(GTK_WIDGET(widget), "%s", text);
        else if (text)
            g_message("%s", text);
    }
    g_weak_ref_clear(weak);
    g_free(weak);
}

void andesite_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    GWeakRef *weak = g_new0(GWeakRef, 1);
    g_weak_ref_init(weak, widget);
    andesite_call(iface, method, params, reason, NULL, on_run, weak);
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
    g_autoptr(GError) copy = g_error_copy(error);
    g_dbus_error_strip_remote_error(copy);
    return g_strdup(copy->message);
}
