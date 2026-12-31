/* A package job of andesited, as a GObject that always finishes. */
#include "private.h"

struct _AndesiteJob {
    GObject parent;
    GDBusProxy *proxy;
    char *path, *message, *state;
    double percent;
    gboolean finished;
};

enum { PROP_0, PROP_PERCENT, PROP_MESSAGE, PROP_STATE, N_PROPS };
static GParamSpec *props[N_PROPS];
static guint finished_signal;

G_DEFINE_FINAL_TYPE(AndesiteJob, andesite_job, G_TYPE_OBJECT)

static void finish(AndesiteJob *self, gboolean ok, const char *message)
{
    if (self->finished)
        return;
    self->finished = TRUE;
    g_object_ref(self);
    if (message && *message) {
        g_set_str(&self->message, message);
        g_object_notify_by_pspec(G_OBJECT(self), props[PROP_MESSAGE]);
    }
    g_signal_emit(self, finished_signal, 0, ok, self->message ? self->message : "");
    g_object_unref(self);
}

static void refresh(AndesiteJob *self)
{
    g_autoptr(GVariant) percent = g_dbus_proxy_get_cached_property(self->proxy, "Percent");
    g_autoptr(GVariant) message = g_dbus_proxy_get_cached_property(self->proxy, "Message");
    g_autoptr(GVariant) state = g_dbus_proxy_get_cached_property(self->proxy, "State");

    if (percent && g_variant_is_of_type(percent, G_VARIANT_TYPE_DOUBLE) && g_variant_get_double(percent) != self->percent) {
        self->percent = g_variant_get_double(percent);
        g_object_notify_by_pspec(G_OBJECT(self), props[PROP_PERCENT]);
    }
    if (message && g_variant_is_of_type(message, G_VARIANT_TYPE_STRING) &&
        g_set_str(&self->message, g_variant_get_string(message, NULL)))
        g_object_notify_by_pspec(G_OBJECT(self), props[PROP_MESSAGE]);
    if (state && g_variant_is_of_type(state, G_VARIANT_TYPE_STRING) &&
        g_set_str(&self->state, g_variant_get_string(state, NULL)))
        g_object_notify_by_pspec(G_OBJECT(self), props[PROP_STATE]);

    /* The job may have ended before we were listening. */
    if (g_strcmp0(self->state, "done") == 0)
        finish(self, TRUE, NULL);
    else if (g_strcmp0(self->state, "failed") == 0 || g_strcmp0(self->state, "cancelled") == 0)
        finish(self, FALSE, NULL);
}

static void on_properties(GDBusProxy *proxy, GVariant *changed, GStrv invalidated, AndesiteJob *self) { refresh(self); }

static void on_signal(GDBusProxy *proxy, const char *sender, const char *name, GVariant *params, AndesiteJob *self)
{
    if (g_str_equal(name, "Finished") && g_variant_is_of_type(params, G_VARIANT_TYPE("(bs)"))) {
        gboolean ok; const char *message;
        g_variant_get(params, "(b&s)", &ok, &message);
        finish(self, ok, message);
    }
}

static void on_owner(GDBusProxy *proxy, GParamSpec *pspec, AndesiteJob *self)
{
    g_autofree char *owner = g_dbus_proxy_get_name_owner(proxy);
    if (!owner)
        finish(self, FALSE, "The system service stopped");
}

static void on_proxy(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(AndesiteJob) self = data;
    g_autoptr(GError) error = NULL;
    self->proxy = g_dbus_proxy_new_finish(result, &error);
    if (!self->proxy) {
        g_autofree char *text = andesite_error_text(error);
        finish(self, FALSE, text);
        return;
    }
    g_signal_connect_object(self->proxy, "g-properties-changed", G_CALLBACK(on_properties), self, 0);
    g_signal_connect_object(self->proxy, "g-signal", G_CALLBACK(on_signal), self, 0);
    g_signal_connect_object(self->proxy, "notify::g-name-owner", G_CALLBACK(on_owner), self, 0);
    g_autofree char *owner = g_dbus_proxy_get_name_owner(self->proxy);
    g_autoptr(GVariant) state = g_dbus_proxy_get_cached_property(self->proxy, "State");
    if (!owner || !state)
        finish(self, FALSE, "The system service lost track of this task");
    else
        refresh(self);
}

static gboolean fail_later(gpointer data)
{
    AndesiteJob *self = data;
    finish(self, FALSE, "The system service lost track of this task");
    g_object_unref(self);
    return G_SOURCE_REMOVE;
}

static void on_job_bus(GDBusConnection *bus, gpointer data)
{
    g_autoptr(AndesiteJob) self = data;
    if (!bus) {
        g_idle_add(fail_later, g_object_ref(self));
        return;
    }
    g_dbus_proxy_new(bus, G_DBUS_PROXY_FLAGS_DO_NOT_AUTO_START, NULL, SYSTEM_NAME,
                     self->path, SYSTEM_NAME ".Job", NULL, on_proxy, g_object_ref(self));
}

AndesiteJob *andesite_job_new(const char *object_path)
{
    AndesiteJob *self = g_object_new(ANDESITE_TYPE_JOB, NULL);
    self->path = g_strdup(object_path);
    if (!g_variant_is_object_path(object_path)) {
        g_idle_add(fail_later, g_object_ref(self));
        return self;
    }
    andesite_system_bus_async(on_job_bus, g_object_ref(self));
    return self;
}

double andesite_job_get_percent(AndesiteJob *self) { return self->percent; }
const char *andesite_job_get_message(AndesiteJob *self) { return self->message ? self->message : ""; }
const char *andesite_job_get_state(AndesiteJob *self) { return self->state ? self->state : "waiting"; }
gboolean andesite_job_is_finished(AndesiteJob *self) { return self->finished; }

void andesite_job_cancel(AndesiteJob *self)
{
    if (self->proxy && !self->finished)
        g_dbus_proxy_call(self->proxy, "Cancel", NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void get_property(GObject *object, guint id, GValue *value, GParamSpec *pspec)
{
    AndesiteJob *self = ANDESITE_JOB(object);
    switch (id) {
    case PROP_PERCENT: g_value_set_double(value, self->percent); break;
    case PROP_MESSAGE: g_value_set_string(value, andesite_job_get_message(self)); break;
    case PROP_STATE:   g_value_set_string(value, andesite_job_get_state(self)); break;
    default: G_OBJECT_WARN_INVALID_PROPERTY_ID(object, id, pspec);
    }
}

static void finalize(GObject *object)
{
    AndesiteJob *self = ANDESITE_JOB(object);
    g_clear_object(&self->proxy);
    g_free(self->path);
    g_free(self->message);
    g_free(self->state);
    G_OBJECT_CLASS(andesite_job_parent_class)->finalize(object);
}

static void andesite_job_class_init(AndesiteJobClass *klass)
{
    GObjectClass *object_class = G_OBJECT_CLASS(klass);
    object_class->get_property = get_property;
    object_class->finalize = finalize;
    props[PROP_PERCENT] = g_param_spec_double("percent", NULL, NULL, -1, 100, -1, G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
    props[PROP_MESSAGE] = g_param_spec_string("message", NULL, NULL, "", G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
    props[PROP_STATE] = g_param_spec_string("state", NULL, NULL, "waiting", G_PARAM_READABLE | G_PARAM_STATIC_STRINGS);
    g_object_class_install_properties(object_class, N_PROPS, props);
    finished_signal = g_signal_new("finished", ANDESITE_TYPE_JOB, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                                   G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_STRING);
}

static void andesite_job_init(AndesiteJob *self) { self->percent = -1; }
