/* Talking to andesited, with the permission prompt built in. */
#include "private.h"

/* --- Bus connections, made without waiting on the main loop ---------------- */

typedef struct {
    AndesiteBusFunc fn;
    gpointer data;
} BusWaiter;

typedef struct {
    GBusType type;
    GDBusConnection *conn;
    gboolean started, done;
    GPtrArray *waiters;
} Bus;

static Bus system_bus = { .type = G_BUS_TYPE_SYSTEM };
static Bus session_bus = { .type = G_BUS_TYPE_SESSION };

static void on_bus(GObject *source, GAsyncResult *result, gpointer data)
{
    Bus *b = data;
    g_autoptr(GError) error = NULL;
    b->conn = g_bus_get_finish(result, &error);
    b->done = TRUE;
    if (b->conn)
        g_dbus_connection_set_exit_on_close(b->conn, FALSE);
    else
        g_message("no %s bus: %s", b->type == G_BUS_TYPE_SYSTEM ? "system" : "session", error->message);

    GPtrArray *waiters = b->waiters;
    b->waiters = NULL;
    if (!waiters)
        return;
    for (guint i = 0; i < waiters->len; i++) {
        BusWaiter *w = g_ptr_array_index(waiters, i);
        w->fn(b->conn, w->data);
        g_free(w);
    }
    g_ptr_array_unref(waiters);
}

static void bus_get(Bus *b, AndesiteBusFunc fn, gpointer data)
{
    if (b->done) {
        fn(b->conn, data);
        return;
    }
    if (!b->started) {
        b->started = TRUE;
        b->waiters = g_ptr_array_new();
        g_bus_get(b->type, NULL, on_bus, b);
    }
    BusWaiter *w = g_new(BusWaiter, 1);
    *w = (BusWaiter){ fn, data };
    g_ptr_array_add(b->waiters, w);
}

void andesite_system_bus_async(AndesiteBusFunc fn, gpointer data) { bus_get(&system_bus, fn, data); }
void andesite_session_bus_async(AndesiteBusFunc fn, gpointer data) { bus_get(&session_bus, fn, data); }

/* --- Proxies, created in the background ------------------------------------ */

typedef struct {
    AndesiteFunc func;
    AndesiteSignalFunc signal_func;
    char *signal;
    gpointer data;
} Watch;

typedef struct {
    Watch watch;
    GWeakRef lifetime;
    gboolean property;
} PendingWatch;

typedef struct {
    AndesiteFunc fn;
    gpointer data;
    GDestroyNotify destroy;
    GWeakRef lifetime;
} Ready;

typedef struct {
    char *iface;
    GDBusProxy *proxy;
    gboolean creating;
    GPtrArray *watches; /* PendingWatch* */
    GPtrArray *ready;   /* Ready* */
    GPtrArray *calls;   /* GTask* */
} Iface;

static GHashTable *ifaces;

static void pending_watch_free(gpointer p)
{
    PendingWatch *w = p;
    g_weak_ref_clear(&w->lifetime);
    g_free(w->watch.signal);
    g_free(w);
}

static void ready_free(gpointer p)
{
    Ready *r = p;
    g_weak_ref_clear(&r->lifetime);
    if (r->destroy)
        r->destroy(r->data);
    g_free(r);
}

static void drop_watches(Iface *st)
{
    g_clear_pointer(&st->watches, g_ptr_array_unref);
}

/* Deliver every one-shot ready callback once, with the current (or fallback) state. */
static void drain_ready(Iface *st)
{
    GPtrArray *ready = st->ready;
    st->ready = NULL;
    if (!ready)
        return;
    for (guint i = 0; i < ready->len; i++) {
        Ready *r = g_ptr_array_index(ready, i);
        g_autoptr(GObject) lifetime = g_weak_ref_get(&r->lifetime);
        if (!lifetime)
            continue;
        AndesiteFunc fn = r->fn;
        gpointer data = r->data;
        GDestroyNotify destroy = r->destroy;
        r->data = NULL;
        r->destroy = NULL;
        fn(data);
        if (destroy)
            destroy(data);
    }
    g_ptr_array_unref(ready);
}

static void fail_calls(Iface *st)
{
    GPtrArray *calls = st->calls;
    st->calls = NULL;
    if (!calls)
        return;
    for (guint i = 0; i < calls->len; i++) {
        GTask *task = g_ptr_array_index(calls, i);
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_CONNECTED, "The system service is not running");
        g_object_unref(task);
    }
    g_ptr_array_unref(calls);
}

static void iface_free(gpointer p)
{
    Iface *st = p;
    drop_watches(st);
    g_clear_pointer(&st->ready, g_ptr_array_unref);
    g_clear_pointer(&st->calls, g_ptr_array_unref);
    g_clear_object(&st->proxy);
    g_free(st->iface);
    g_free(st);
}

static Iface *iface_state(const char *iface)
{
    if (!ifaces)
        ifaces = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, iface_free);
    Iface *st = g_hash_table_lookup(ifaces, iface);
    if (st)
        return st;
    st = g_new0(Iface, 1);
    st->iface = g_strdup(iface);
    g_hash_table_insert(ifaces, st->iface, st);
    return st;
}

static void on_system_bus(GDBusConnection *bus, gpointer data);

static void start_proxy(Iface *st)
{
    if (st->proxy || st->creating)
        return;
    st->creating = TRUE;
    andesite_system_bus_async(on_system_bus, st);
}

GDBusProxy *andesite_system(const char *iface)
{
    Iface *st = iface_state(iface);
    start_proxy(st);
    return st->proxy;
}

gboolean andesite_system_available(void)
{
    Iface *host = iface_state("Host");
    start_proxy(host);
    if (host->proxy) {
        g_autofree char *owner = g_dbus_proxy_get_name_owner(host->proxy);
        return owner != NULL;
    }
    /* The Host proxy may still be connecting, but another one already has the owner. */
    GHashTableIter it;
    gpointer value;
    g_hash_table_iter_init(&it, ifaces);
    while (g_hash_table_iter_next(&it, NULL, &value)) {
        Iface *st = value;
        if (st->proxy) {
            g_autofree char *owner = g_dbus_proxy_get_name_owner(st->proxy);
            if (owner)
                return TRUE;
        }
    }
    return FALSE;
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

static void queue_watch(Iface *st, gboolean property, AndesiteFunc func, AndesiteSignalFunc signal_func,
                        const char *signal, gpointer lifetime, gpointer data)
{
    PendingWatch *p = g_new0(PendingWatch, 1);
    p->property = property;
    p->watch.func = func;
    p->watch.signal_func = signal_func;
    p->watch.signal = g_strdup(signal);
    p->watch.data = data;
    g_weak_ref_init(&p->lifetime, G_OBJECT(lifetime));
    if (!st->watches)
        st->watches = g_ptr_array_new_with_free_func(pending_watch_free);
    g_ptr_array_add(st->watches, p);
}

static void attach_pending_watches(Iface *st)
{
    GPtrArray *watches = st->watches;
    st->watches = NULL;
    if (!watches)
        return;
    for (guint i = 0; i < watches->len; i++) {
        PendingWatch *p = g_ptr_array_index(watches, i);
        g_autoptr(GObject) lifetime = g_weak_ref_get(&p->lifetime);
        if (!lifetime)
            continue;
        if (p->property) {
            connect_watch(st->proxy, "g-properties-changed", G_CALLBACK(on_properties), &p->watch, lifetime);
            connect_watch(st->proxy, "notify::g-name-owner", G_CALLBACK(on_owner), &p->watch, lifetime);
            p->watch.func(p->watch.data);
        } else {
            connect_watch(st->proxy, "g-signal", G_CALLBACK(on_signal), &p->watch, lifetime);
        }
    }
    g_ptr_array_unref(watches);
}

void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{
    Iface *st = iface_state(iface);
    if (st->proxy) {
        Watch w = { .func = fn, .data = user_data };
        connect_watch(st->proxy, "g-properties-changed", G_CALLBACK(on_properties), &w, lifetime);
        connect_watch(st->proxy, "notify::g-name-owner", G_CALLBACK(on_owner), &w, lifetime);
        fn(user_data);
        return;
    }
    queue_watch(st, TRUE, fn, NULL, NULL, lifetime, user_data);
    start_proxy(st);
    fn(user_data);
}

void andesite_when_ready(const char *iface, gpointer lifetime, AndesiteFunc fn,
                         gpointer user_data, GDestroyNotify destroy)
{
    Iface *st = iface_state(iface);
    if (st->proxy) {
        fn(user_data);
        if (destroy)
            destroy(user_data);
        return;
    }
    Ready *r = g_new0(Ready, 1);
    r->fn = fn;
    r->data = user_data;
    r->destroy = destroy;
    g_weak_ref_init(&r->lifetime, G_OBJECT(lifetime));
    if (!st->ready)
        st->ready = g_ptr_array_new_with_free_func(ready_free);
    g_ptr_array_add(st->ready, r);
    start_proxy(st);
}

void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime, AndesiteSignalFunc fn, gpointer user_data)
{
    Iface *st = iface_state(iface);
    if (st->proxy) {
        Watch w = { .signal_func = fn, .signal = (char *)signal, .data = user_data };
        connect_watch(st->proxy, "g-signal", G_CALLBACK(on_signal), &w, lifetime);
        return;
    }
    queue_watch(st, FALSE, NULL, fn, signal, lifetime, user_data);
    start_proxy(st);
}

/* --- Calls ---------------------------------------------------------------- */

typedef struct {
    char *iface, *method, *reason, *self;
    GVariant *params;
    gboolean asked;
} Call;

static void call_free(gpointer p)
{
    Call *c = p;
    g_free(c->iface);
    g_free(c->method);
    g_free(c->reason);
    g_free(c->self);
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

static void on_auth_bus(GDBusConnection *bus, gpointer data)
{
    g_autoptr(GTask) task = data;
    Call *c = g_task_get_task_data(task);
    if (!bus) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                                "This needs an administrator's permission, and the desktop could not ask for it");
        return;
    }
    g_dbus_connection_call(bus, SHELL_NAME, SHELL_PATH, SHELL_NAME, "Authenticate",
                           g_variant_new("(ss)", c->self ? c->self : "", c->reason ? c->reason : "Change system settings"),
                           G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, G_MAXINT,
                           g_task_get_cancellable(task), on_authenticated, g_object_ref(task));
}

static void on_called(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GTask) task = data;
    Call *c = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    GVariant *reply = g_dbus_proxy_call_finish(G_DBUS_PROXY(source), result, &error);

    if (reply) {
        g_task_return_pointer(task, reply, (GDestroyNotify)g_variant_unref);
    } else if (is_remote(error, "AuthRequired") && !c->asked) {
        c->asked = TRUE;
        c->self = g_strdup(g_dbus_connection_get_unique_name(g_dbus_proxy_get_connection(G_DBUS_PROXY(source))));
        andesite_session_bus_async(on_auth_bus, g_object_ref(task));
    } else {
        g_task_return_error(task, g_steal_pointer(&error));
    }
}

static void call_with_proxy(GTask *task, GDBusProxy *proxy)
{
    Call *c = g_task_get_task_data(task);
    g_dbus_proxy_call(proxy, c->method, c->params, G_DBUS_CALL_FLAGS_NONE, -1,
                      g_task_get_cancellable(task), on_called, g_object_ref(task));
}

static void call_start(GTask *task)
{
    Call *c = g_task_get_task_data(task);
    Iface *st = iface_state(c->iface);
    if (st->proxy) {
        call_with_proxy(task, st->proxy);
        return;
    }
    if (!st->calls)
        st->calls = g_ptr_array_new();
    g_ptr_array_add(st->calls, g_object_ref(task));
    start_proxy(st);
}

static void dispatch_pending_calls(Iface *st)
{
    GPtrArray *calls = st->calls;
    st->calls = NULL;
    if (!calls)
        return;
    for (guint i = 0; i < calls->len; i++) {
        GTask *task = g_ptr_array_index(calls, i);
        call_with_proxy(task, st->proxy);
        g_object_unref(task);
    }
    g_ptr_array_unref(calls);
}

static void on_proxy(GObject *source, GAsyncResult *result, gpointer data)
{
    Iface *st = data;
    g_autoptr(GError) error = NULL;
    st->creating = FALSE;
    GDBusProxy *proxy = g_dbus_proxy_new_finish(result, &error);
    if (!proxy) {
        g_autofree char *full = g_strconcat(SYSTEM_NAME ".", st->iface, NULL);
        g_warning("%s: %s", full, error->message);
        drop_watches(st);
        fail_calls(st);
        drain_ready(st);
        return;
    }
    g_dbus_proxy_set_default_timeout(proxy, 60 * 1000);
    st->proxy = proxy;
    attach_pending_watches(st);
    drain_ready(st);
    dispatch_pending_calls(st);
}

static void on_system_bus(GDBusConnection *bus, gpointer data)
{
    Iface *st = data;
    if (!bus) {
        st->creating = FALSE;
        drop_watches(st);
        fail_calls(st);
        drain_ready(st);
        return;
    }
    g_autofree char *full = g_strconcat(SYSTEM_NAME ".", st->iface, NULL);
    g_dbus_proxy_new(bus, G_DBUS_PROXY_FLAGS_GET_INVALIDATED_PROPERTIES, NULL,
                     SYSTEM_NAME, SYSTEM_PATH, full, NULL, on_proxy, st);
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
