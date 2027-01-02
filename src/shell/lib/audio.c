#include "audio.h"
#include <gio/gio.h>
#include <string.h>
#ifdef HAVE_WIREPLUMBER
#include <wp/wp.h>
#include <pipewire/pipewire.h>
#include <pipewire/conf.h>
#endif

struct _AndesiteAudio {
    GObject parent;
    guint notify_id;
#ifdef HAVE_WIREPLUMBER
    WpCore *core;
    WpObjectManager *nodes;
    WpPlugin *mixer, *defaults;
    GFile *socket_file;
    GFileMonitor *socket;
    guint retry_id, drop_id;
    guint retry_attempts;
#if HAVE_WIREPLUMBER < 5
    guint pending_plugins;
#endif
#endif
};
G_DEFINE_FINAL_TYPE(AndesiteAudio, andesite_audio, G_TYPE_OBJECT)

static guint changed_signal;

static void andesite_audio_dispose(GObject *object);

static void andesite_audio_class_init(AndesiteAudioClass *class)
{
    G_OBJECT_CLASS(class)->dispose = andesite_audio_dispose;
    changed_signal = g_signal_new("changed", G_TYPE_FROM_CLASS(class), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
}

static void node_free(gpointer data)
{
    AndesiteAudioNode *n = data;
    g_free(n->name);
    g_free(n->icon);
    g_free(n);
}

#define AUDIO_TEXT_MAX 128

/* Property strings come from any program on PipeWire: make them valid UTF-8
 * and short enough for a label, without cutting a character in the middle. */
char *andesite_audio_text(const char *text, gsize max)
{
    if (!text || !*text || !max)
        return NULL;
    gsize cap = strnlen(text, max);
    if (!cap)
        return NULL;
    g_autofree char *part = g_strndup(text, cap);
    char *valid = g_utf8_make_valid(part, -1);
    gsize n = strlen(valid);
    if (n > max) {
        n = max;
        while (n > 0 && (((guchar *)valid)[n] & 0xc0) == 0x80)
            n--;
        valid[n] = 0;
    }
    for (gsize i = 0; i < n; i++)
        if ((guchar)valid[i] < 0x20 || valid[i] == 0x7f)
            valid[i] = ' ';
    g_strstrip(valid);
    if (!*valid) {
        g_free(valid);
        return NULL;
    }
    return valid;
}

#ifndef HAVE_WIREPLUMBER

static void andesite_audio_init(AndesiteAudio *self) {}
gboolean andesite_audio_available(AndesiteAudio *self) { return FALSE; }
GPtrArray *andesite_audio_list(AndesiteAudio *self, AndesiteAudioKind kind) { return g_ptr_array_new_with_free_func(node_free); }
void andesite_audio_set_volume(AndesiteAudio *self, guint id, double volume) {}
void andesite_audio_set_muted(AndesiteAudio *self, guint id, gboolean muted) {}
void andesite_audio_set_default(AndesiteAudio *self, guint id) {}

#else

static gboolean emit_changed(gpointer data)
{
    AndesiteAudio *self = data;
    self->notify_id = 0;
    g_signal_emit(self, changed_signal, 0);
    return G_SOURCE_REMOVE;
}

static void changed(AndesiteAudio *self)
{
    if (!self->notify_id)
        self->notify_id = g_idle_add(emit_changed, self);
}

static void connect_core(AndesiteAudio *self);

static gboolean on_retry(gpointer data)
{
    AndesiteAudio *self = data;
    self->retry_id = 0;
    if (!g_file_query_exists(self->socket_file, NULL))
        return G_SOURCE_REMOVE;
    connect_core(self);
    return G_SOURCE_REMOVE;
}

static void cancel_retry(AndesiteAudio *self)
{
    g_clear_handle_id(&self->retry_id, g_source_remove);
}

/* A new socket may need a moment before the server accepts connections. */
static void retry_after_socket(AndesiteAudio *self)
{
    cancel_retry(self);
    self->retry_attempts = 0;
    self->retry_id = g_timeout_add(500, on_retry, self);
}

/* The socket is there but the server did not answer. A few retries cover a
 * slow start; a stale socket left by a crash must not wake the desktop forever. */
static void retry_after_failure(AndesiteAudio *self)
{
    if (self->retry_attempts >= 2)
        return;
    self->retry_attempts++;
    cancel_retry(self);
    self->retry_id = g_timeout_add_seconds(self->retry_attempts == 1 ? 1 : 2, on_retry, self);
}

static void on_socket(GFileMonitor *m, GFile *f, GFile *other, GFileMonitorEvent event, AndesiteAudio *self)
{
    if (event == G_FILE_MONITOR_EVENT_CREATED && !(self->core && wp_core_is_connected(self->core)))
        retry_after_socket(self);
}

static void drop_core(AndesiteAudio *self)
{
    g_clear_object(&self->mixer);
    g_clear_object(&self->defaults);
    g_clear_object(&self->nodes);
    g_clear_object(&self->core);
    changed(self);
}

static gboolean drop_later(gpointer data)
{
    AndesiteAudio *self = data;
    self->drop_id = 0;
    if (self->core && !wp_core_is_connected(self->core) && !wp_core_get_pw_core(self->core)) {
        drop_core(self);
        /* A replacement socket may already have appeared before disconnect. */
        if (g_file_query_exists(self->socket_file, NULL))
            retry_after_socket(self);
    }
    return G_SOURCE_REMOVE;
}

static void on_disconnected(WpCore *core, AndesiteAudio *self)
{
    if (core == self->core && !self->drop_id)
        self->drop_id = g_idle_add(drop_later, self);
}

static void on_plugins_ready(AndesiteAudio *self)
{
    cancel_retry(self);
    self->retry_attempts = 0;
    self->mixer = wp_plugin_find(self->core, "mixer-api");
    self->defaults = wp_plugin_find(self->core, "default-nodes-api");
    if (self->mixer) {
        g_object_set(self->mixer, "scale", 1 /* cubic */, NULL);
        g_signal_connect_swapped(self->mixer, "changed", G_CALLBACK(changed), self);
    }
    if (self->defaults)
        g_signal_connect_swapped(self->defaults, "changed", G_CALLBACK(changed), self);
    changed(self);
}

#if HAVE_WIREPLUMBER >= 5
static void on_defaults_loaded(GObject *core, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    if (!wp_core_load_component_finish(WP_CORE(core), result, &error))
        g_message("sound: %s", error->message);
    if (ANDESITE_AUDIO(data)->core == WP_CORE(core))
        on_plugins_ready(data);
}

static void on_mixer_loaded(GObject *core, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    if (!wp_core_load_component_finish(WP_CORE(core), result, &error))
        g_message("sound: %s", error->message);
    if (ANDESITE_AUDIO(data)->core != WP_CORE(core))
        return;
    wp_core_load_component(WP_CORE(core), "libwireplumber-module-default-nodes-api", "module", NULL, NULL, NULL, on_defaults_loaded, data);
}

static void load_plugins(AndesiteAudio *self)
{
    wp_core_load_component(self->core, "libwireplumber-module-mixer-api", "module", NULL, NULL, NULL, on_mixer_loaded, self);
}
#else
static void on_plugin_active(WpObject *plugin, GAsyncResult *result, gpointer data)
{
    AndesiteAudio *self = data;
    g_autoptr(GError) error = NULL;
    if (!wp_object_activate_finish(plugin, result, &error))
        g_message("sound: %s", error->message);
    g_autoptr(WpCore) core = wp_object_get_core(plugin);
    if (core && core == self->core && --self->pending_plugins == 0)
        on_plugins_ready(self);
}

static void load_plugins(AndesiteAudio *self)
{
    static const char *const names[] = { "mixer-api", "default-nodes-api" };
    self->pending_plugins = 0;
    for (int i = 0; i < 2; i++) {
        g_autofree char *lib = g_strconcat("libwireplumber-module-", names[i], NULL);
        g_autoptr(GError) error = NULL;
        if (!wp_core_load_component(self->core, lib, "module", NULL, &error)) {
            g_message("sound: %s", error->message);
            continue;
        }
        g_autoptr(WpPlugin) p = wp_plugin_find(self->core, names[i]);
        if (!p)
            continue;
        self->pending_plugins++;
        wp_object_activate(WP_OBJECT(p), WP_PLUGIN_FEATURE_ENABLED, NULL, (GAsyncReadyCallback)on_plugin_active, self);
    }
}
#endif

/* WirePlumber 0.4 and 0.5 can crash during construction or cleanup when
 * PipeWire cannot load client.conf or the SPA loop. Check both with the
 * same PipeWire APIs, which honor custom configuration and plugin paths. */
static gboolean client_ready(void)
{
    struct pw_properties *props = pw_properties_new(NULL, NULL);
    struct pw_properties *conf = pw_properties_new(NULL, NULL);
    int result = pw_conf_load_conf_for_context(props, conf);
    pw_properties_free(conf);
    pw_properties_free(props);
    if (result < 0)
        return FALSE;
    struct pw_loop *loop = pw_loop_new(NULL);
    if (!loop)
        return FALSE;
    pw_loop_destroy(loop);
    return TRUE;
}

static void connect_core(AndesiteAudio *self)
{
    cancel_retry(self);
    g_clear_handle_id(&self->drop_id, g_source_remove);
    if (self->core) {
        if (!wp_core_get_pw_context(self->core)) {
            /* A core without a context cannot be finalized safely. Forget it. */
            self->core = NULL;
        } else if (wp_core_is_connected(self->core) || wp_core_get_pw_core(self->core)) {
            return;
        } else {
            drop_core(self);
        }
    }
    if (!client_ready())
        return;
#if HAVE_WIREPLUMBER >= 5
    self->core = wp_core_new(NULL, NULL, NULL);
#else
    self->core = wp_core_new(NULL, NULL);
#endif
    if (!self->core)
        return;
    if (!wp_core_get_pw_context(self->core)) {
        self->core = NULL; /* cannot be finalized safely */
        return;
    }
    g_signal_connect(self->core, "disconnected", G_CALLBACK(on_disconnected), self);
    if (!wp_core_connect(self->core)) { /* not running yet: on_socket() tries again */
        g_signal_handlers_disconnect_by_data(self->core, self);
        g_clear_object(&self->core);
        /* On a busy computer the socket can be there well before the server answers. */
        if (g_file_query_exists(self->socket_file, NULL))
            retry_after_failure(self);
        return;
    }
    self->retry_attempts = 0;
    self->nodes = wp_object_manager_new();
    wp_object_manager_add_interest(self->nodes, WP_TYPE_NODE, NULL);
    wp_object_manager_request_object_features(self->nodes, WP_TYPE_NODE, WP_PIPEWIRE_OBJECT_FEATURES_MINIMAL);
    g_signal_connect_swapped(self->nodes, "objects-changed", G_CALLBACK(changed), self);
    wp_core_install_object_manager(self->core, self->nodes);
    load_plugins(self);
}

static void andesite_audio_init(AndesiteAudio *self)
{
    wp_init(WP_INIT_ALL);
    const char *runtime = g_getenv("PIPEWIRE_RUNTIME_DIR");
    g_autofree char *path = g_build_filename(runtime && *runtime ? runtime : g_get_user_runtime_dir(), "pipewire-0", NULL);
    self->socket_file = g_file_new_for_path(path);
    self->socket = g_file_monitor_file(self->socket_file, G_FILE_MONITOR_NONE, NULL, NULL);
    if (self->socket)
        g_signal_connect(self->socket, "changed", G_CALLBACK(on_socket), self);
    /* Start quietly on machines without sound. Registering the monitor before
     * checking the socket also covers a server starting during login. Custom
     * remotes and inherited connections need no local pipewire-0 socket. */
    if (!self->socket || g_getenv("PIPEWIRE_REMOTE") || g_getenv("PIPEWIRE_FD") ||
        g_file_query_exists(self->socket_file, NULL))
        connect_core(self);
}

static const char *media_class(AndesiteAudioKind kind)
{
    return kind == ANDESITE_AUDIO_OUTPUT ? "Audio/Sink" : kind == ANDESITE_AUDIO_INPUT ? "Audio/Source" : "Stream/Output/Audio";
}

static const char *property(WpPipewireObject *node, const char *const *keys)
{
    for (; *keys; keys++) {
        const char *v = wp_pipewire_object_get_property(node, *keys);
        if (v && *v)
            return v;
    }
    return NULL;
}

gboolean andesite_audio_available(AndesiteAudio *self) { return self->core && self->mixer; }

static int by_name(gconstpointer a, gconstpointer b)
{
    return g_utf8_collate((*(AndesiteAudioNode **)a)->name, (*(AndesiteAudioNode **)b)->name);
}

GPtrArray *andesite_audio_list(AndesiteAudio *self, AndesiteAudioKind kind)
{
    GPtrArray *list = g_ptr_array_new_with_free_func(node_free);
    if (!andesite_audio_available(self))
        return list;
    guint standard = 0;
    if (self->defaults && kind != ANDESITE_AUDIO_STREAM)
        g_signal_emit_by_name(self->defaults, "get-default-node", media_class(kind), &standard);

    g_autoptr(WpIterator) it = wp_object_manager_new_filtered_iterator(self->nodes, WP_TYPE_NODE,
        WP_CONSTRAINT_TYPE_PW_PROPERTY, "media.class", "=s", media_class(kind), NULL);
    g_auto(GValue) value = G_VALUE_INIT;
    for (; wp_iterator_next(it, &value); g_value_unset(&value)) {
        WpPipewireObject *node = g_value_get_object(&value);
        AndesiteAudioNode *n = g_new0(AndesiteAudioNode, 1);
        g_autoptr(GVariant) state = NULL;
        n->id = wp_proxy_get_bound_id(WP_PROXY(node));
        g_signal_emit_by_name(self->mixer, "get-volume", n->id, &state);
        if (state) {
            g_variant_lookup(state, "volume", "d", &n->volume);
            g_variant_lookup(state, "mute", "b", &n->muted);
        }
        if (kind == ANDESITE_AUDIO_STREAM) {
            n->name = andesite_audio_text(property(node, (const char *const[]){ "application.name", "media.name", "node.name", NULL }), AUDIO_TEXT_MAX);
            n->icon = andesite_audio_text(property(node, (const char *const[]){ "application.icon-name", NULL }), AUDIO_TEXT_MAX);
        } else {
            const char *bus = property(node, (const char *const[]){ "device.api", "api.alsa.path", NULL });
            n->name = andesite_audio_text(property(node, (const char *const[]){ "node.nick", "node.description", "node.name", NULL }), AUDIO_TEXT_MAX);
            n->icon = g_strdup(kind == ANDESITE_AUDIO_INPUT ? "audio-input-microphone-symbolic"
                             : bus && strstr(bus, "bluez") ? "audio-headphones-symbolic" : "audio-speakers-symbolic");
            n->is_default = n->id == standard;
        }
        if (!n->name)
            n->name = g_strdup("Unknown");
        if (!n->icon)
            n->icon = g_strdup("audio-x-generic-symbolic");
        g_ptr_array_add(list, n);
    }
    g_ptr_array_sort(list, by_name);
    return list;
}

static void set(AndesiteAudio *self, guint id, const char *key, GVariant *v)
{
    g_auto(GVariantBuilder) b = G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE_VARDICT);
    gboolean ok = FALSE;
    g_variant_builder_add(&b, "{sv}", key, v);
    g_autoptr(GVariant) dict = g_variant_ref_sink(g_variant_builder_end(&b));
    if (andesite_audio_available(self))
        g_signal_emit_by_name(self->mixer, "set-volume", id, dict, &ok);
}

void andesite_audio_set_volume(AndesiteAudio *self, guint id, double volume)
{
    set(self, id, "volume", g_variant_new_double(CLAMP(volume, 0, 1.5)));
}

void andesite_audio_set_muted(AndesiteAudio *self, guint id, gboolean muted)
{
    set(self, id, "mute", g_variant_new_boolean(muted));
}

void andesite_audio_set_default(AndesiteAudio *self, guint id)
{
    if (!andesite_audio_available(self) || !self->defaults)
        return;
    g_autoptr(WpPipewireObject) node = wp_object_manager_lookup(self->nodes, WP_TYPE_NODE,
        WP_CONSTRAINT_TYPE_G_PROPERTY, "bound-id", "=u", id, NULL);
    gboolean ok = FALSE;
    if (node)
        g_signal_emit_by_name(self->defaults, "set-default-configured-node-name",
                              wp_pipewire_object_get_property(node, "media.class"),
                              wp_pipewire_object_get_property(node, "node.name"), &ok);
}
#endif

static void andesite_audio_dispose(GObject *object)
{
    AndesiteAudio *self = ANDESITE_AUDIO(object);
    g_clear_handle_id(&self->notify_id, g_source_remove);
#ifdef HAVE_WIREPLUMBER
    g_clear_handle_id(&self->drop_id, g_source_remove);
    g_clear_handle_id(&self->retry_id, g_source_remove);
    if (self->socket) {
        g_signal_handlers_disconnect_by_data(self->socket, self);
        g_clear_object(&self->socket);
    }
    g_clear_object(&self->socket_file);
    g_clear_object(&self->mixer);
    g_clear_object(&self->defaults);
    g_clear_object(&self->nodes);
    if (self->core) {
        if (wp_core_get_pw_context(self->core))
            g_clear_object(&self->core);
        else
            self->core = NULL; /* cannot be finalized safely */
    }
#endif
    G_OBJECT_CLASS(andesite_audio_parent_class)->dispose(object);
}

AndesiteAudio *andesite_audio_get(void)
{
    static AndesiteAudio *shared;
    if (!shared)
        shared = g_object_new(ANDESITE_TYPE_AUDIO, NULL);
    return shared;
}

gboolean andesite_audio_get_default(AndesiteAudio *self, AndesiteAudioKind kind, AndesiteAudioNode *out)
{
    /* The strings stay valid until the next call for the same kind. */
    static GPtrArray *last[3];
    g_clear_pointer(&last[kind], g_ptr_array_unref);
    last[kind] = andesite_audio_list(self, kind);
    for (guint i = 0; i < last[kind]->len; i++) {
        AndesiteAudioNode *n = last[kind]->pdata[i];
        if (n->is_default || (last[kind]->len == 1 && kind != ANDESITE_AUDIO_STREAM)) {
            *out = *n;
            return TRUE;
        }
    }
    return FALSE;
}
