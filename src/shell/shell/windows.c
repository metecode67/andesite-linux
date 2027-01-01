/* Open windows, from the compositor's foreign-toplevel protocols. */
#include "shell.h"
#include "wl.h"
#include "ext-foreign-toplevel-list-v1-client.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client.h"

struct _ShellWindow {
    GObject parent;
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    char *title, *app_id;
    gboolean active, minimized, maximized, fullscreen, listed;
    gboolean hidden_by_show_desktop;
    gboolean changed;          /* an event changed a property since the last done */
};
G_DEFINE_FINAL_TYPE(ShellWindow, shell_window, G_TYPE_OBJECT)

/* The other list knows a stable identifier for each window, which screen capture needs. The
 * two protocols do not refer to each other; app ID and title have to do. */
typedef struct { struct ext_foreign_toplevel_handle_v1 *handle; char *title, *app_id, *identifier; } ExtWindow;

static GListStore *store;
static GPtrArray *ext_windows;
static Watchers watchers;

static void shell_window_finalize(GObject *object)
{
    ShellWindow *self = SHELL_WINDOW(object);
    if (self->handle)
        zwlr_foreign_toplevel_handle_v1_destroy(self->handle);
    g_free(self->title);
    g_free(self->app_id);
    G_OBJECT_CLASS(shell_window_parent_class)->finalize(object);
}

static void shell_window_class_init(ShellWindowClass *class) { G_OBJECT_CLASS(class)->finalize = shell_window_finalize; }
static void shell_window_init(ShellWindow *self) {}

const char *shell_window_title(ShellWindow *self) { return self->title && *self->title ? self->title : self->app_id ? self->app_id : ""; }
const char *shell_window_app_id(ShellWindow *self) { return self->app_id ? self->app_id : ""; }
gboolean shell_window_is_active(ShellWindow *self) { return self->active; }
gboolean shell_window_is_minimized(ShellWindow *self) { return self->minimized; }
gboolean shell_window_is_maximized(ShellWindow *self) { return self->maximized; }
gboolean shell_window_is_fullscreen(ShellWindow *self) { return self->fullscreen; }

const char *shell_window_identifier(ShellWindow *self)
{
    for (guint i = 0; ext_windows && i < ext_windows->len; i++) {
        ExtWindow *e = ext_windows->pdata[i];
        if (g_strcmp0(e->app_id, self->app_id) == 0 && g_strcmp0(e->title, self->title) == 0)
            return e->identifier;
    }
    return NULL;
}

void shell_window_activate(ShellWindow *self)
{
    if (!self->handle)
        return;
    if (self->minimized)
        zwlr_foreign_toplevel_handle_v1_unset_minimized(self->handle);
    zwlr_foreign_toplevel_handle_v1_activate(self->handle, wl_native_seat());
}

void shell_window_minimize(ShellWindow *self, gboolean minimized)
{
    if (!self->handle)
        return;
    if (minimized)
        zwlr_foreign_toplevel_handle_v1_set_minimized(self->handle);
    else
        zwlr_foreign_toplevel_handle_v1_unset_minimized(self->handle);
}

void shell_window_maximize(ShellWindow *self, gboolean maximized)
{
    if (!self->handle)
        return;
    if (maximized)
        zwlr_foreign_toplevel_handle_v1_set_maximized(self->handle);
    else
        zwlr_foreign_toplevel_handle_v1_unset_maximized(self->handle);
}

void shell_window_close(ShellWindow *self)
{
    if (self->handle)
        zwlr_foreign_toplevel_handle_v1_close(self->handle);
}

/* --- Events --------------------------------------------------------------- */

static void top_title(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *title)
{
    ShellWindow *self = data;
    if (g_strcmp0(self->title, title) == 0)
        return;
    g_set_str(&self->title, title);
    self->changed = TRUE;
}

static void top_app_id(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, const char *app_id)
{
    ShellWindow *self = data;
    if (g_strcmp0(self->app_id, app_id) == 0)
        return;
    g_set_str(&self->app_id, app_id);
    self->changed = TRUE;
}

static void top_output(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_output *output) {}

static void top_state(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct wl_array *state)
{
    ShellWindow *self = data;
    gboolean active = FALSE, minimized = FALSE, maximized = FALSE, fullscreen = FALSE;
    uint32_t *s;
    wl_array_for_each(s, state) {
        if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED) active = TRUE;
        else if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MINIMIZED) minimized = TRUE;
        else if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED) maximized = TRUE;
        else if (*s == ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN) fullscreen = TRUE;
    }
    if (self->active == active && self->minimized == minimized && self->maximized == maximized && self->fullscreen == fullscreen)
        return;
    self->active = active;
    self->minimized = minimized;
    self->maximized = maximized;
    self->fullscreen = fullscreen;
    self->changed = TRUE;
}

static void top_done(void *data, struct zwlr_foreign_toplevel_handle_v1 *h)
{
    ShellWindow *self = data;
    if (!self->listed) {
        self->listed = TRUE;
        self->changed = FALSE;
        g_list_store_append(store, self);
        g_object_unref(self); /* the store keeps it */
        watchers_notify(&watchers);
    } else if (self->changed) {
        self->changed = FALSE;
        watchers_notify(&watchers);
    }
}

static void top_closed(void *data, struct zwlr_foreign_toplevel_handle_v1 *h)
{
    ShellWindow *self = data;
    guint at;
    g_clear_pointer(&self->handle, zwlr_foreign_toplevel_handle_v1_destroy);
    if (!self->listed) {
        g_object_unref(self);
        return;
    }
    gboolean removed = g_list_store_find(store, self, &at);
    if (removed)
        g_list_store_remove(store, at);
    if (removed)
        watchers_notify(&watchers);
}

static void top_parent(void *data, struct zwlr_foreign_toplevel_handle_v1 *h, struct zwlr_foreign_toplevel_handle_v1 *parent) {}

static const struct zwlr_foreign_toplevel_handle_v1_listener top_listener = {
    top_title, top_app_id, top_output, top_output, top_state, top_done, top_closed, top_parent };

static void manager_toplevel(void *data, struct zwlr_foreign_toplevel_manager_v1 *m, struct zwlr_foreign_toplevel_handle_v1 *h)
{
    ShellWindow *self = g_object_new(SHELL_TYPE_WINDOW, NULL);
    self->handle = h;
    zwlr_foreign_toplevel_handle_v1_add_listener(h, &top_listener, self);
}

static void manager_finished(void *data, struct zwlr_foreign_toplevel_manager_v1 *m) {}
static const struct zwlr_foreign_toplevel_manager_v1_listener manager_listener = { manager_toplevel, manager_finished };

static void ext_window_free(gpointer data)
{
    ExtWindow *e = data;
    ext_foreign_toplevel_handle_v1_destroy(e->handle);
    g_free(e->title);
    g_free(e->app_id);
    g_free(e->identifier);
    g_free(e);
}

static void ext_closed(void *data, struct ext_foreign_toplevel_handle_v1 *h) { g_ptr_array_remove(ext_windows, data); }
static void ext_done(void *data, struct ext_foreign_toplevel_handle_v1 *h) {}
static void ext_title(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *s) { g_set_str(&((ExtWindow *)data)->title, s); }
static void ext_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *s) { g_set_str(&((ExtWindow *)data)->app_id, s); }
static void ext_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *s) { g_set_str(&((ExtWindow *)data)->identifier, s); }
static const struct ext_foreign_toplevel_handle_v1_listener ext_listener = { ext_closed, ext_done, ext_title, ext_app_id, ext_identifier };

static void list_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *l, struct ext_foreign_toplevel_handle_v1 *h)
{
    ExtWindow *e = g_new0(ExtWindow, 1);
    e->handle = h;
    ext_foreign_toplevel_handle_v1_add_listener(h, &ext_listener, e);
    g_ptr_array_add(ext_windows, e);
}

static void list_finished(void *data, struct ext_foreign_toplevel_list_v1 *l) {}
static const struct ext_foreign_toplevel_list_v1_listener list_listener = { list_toplevel, list_finished };

void windows_bind(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    if (g_str_equal(interface, zwlr_foreign_toplevel_manager_v1_interface.name)) {
        windows_list();
        zwlr_foreign_toplevel_manager_v1_add_listener(
            wl_registry_bind(registry, name, &zwlr_foreign_toplevel_manager_v1_interface, MIN(version, 3)), &manager_listener, NULL);
    } else if (g_str_equal(interface, ext_foreign_toplevel_list_v1_interface.name)) {
        ext_windows = g_ptr_array_new_with_free_func(ext_window_free);
        ext_foreign_toplevel_list_v1_add_listener(
            wl_registry_bind(registry, name, &ext_foreign_toplevel_list_v1_interface, 1), &list_listener, NULL);
    }
}

GListModel *windows_list(void)
{
    if (!store)
        store = g_list_store_new(SHELL_TYPE_WINDOW);
    return G_LIST_MODEL(store);
}

void windows_watch(gpointer lifetime, AndesiteFunc fn, gpointer data) { watchers_add(&watchers, lifetime, fn, data); }

void windows_show_desktop(void)
{
    guint n = g_list_model_get_n_items(windows_list()), hidden = 0;
    for (guint i = 0; i < n; i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(G_LIST_MODEL(store), i);
        if (!w->minimized) {
            w->hidden_by_show_desktop = TRUE;
            shell_window_minimize(w, TRUE);
            hidden++;
        }
    }
    if (hidden) {
        /* Windows that were minimized before stay down next time. */
        return;
    }
    for (guint i = 0; i < n; i++) {
        g_autoptr(ShellWindow) w = g_list_model_get_item(G_LIST_MODEL(store), i);
        if (w->hidden_by_show_desktop) {
            w->hidden_by_show_desktop = FALSE;
            shell_window_minimize(w, FALSE);
        }
    }
}
