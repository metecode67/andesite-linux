#include "settings.h"
#include <gio/gdesktopappinfo.h>

#define ROW_BATCH_US 8000

typedef struct {
    char *id, *name;
    GIcon *icon;
} AppEntry;

typedef struct {
    AdwPreferencesGroup *group;
    GCancellable *cancel;
    GPtrArray *apps;
    guint next, idle_id;
    gboolean closed;
    gint refs;
} AppsState;

static gboolean muted(const char *id)
{
    g_auto(GStrv) list = g_settings_get_strv(andesite_settings(), "muted-apps");
    return g_strv_contains((const char *const *)list, id);
}

static void on_app(GtkWidget *row, GParamSpec *pspec, gpointer data)
{
    const char *id = g_object_get_data(G_OBJECT(row), "app-id");
    gboolean on = adw_switch_row_get_active(ADW_SWITCH_ROW(row));
    if (on != muted(id))
        return;
    g_auto(GStrv) list = g_settings_get_strv(andesite_settings(), "muted-apps");
    g_autoptr(GStrvBuilder) builder = g_strv_builder_new();
    for (int i = 0; list[i]; i++)
        if (!g_str_equal(list[i], id))
            g_strv_builder_add(builder, list[i]);
    if (!on)
        g_strv_builder_add(builder, id);
    g_auto(GStrv) result = g_strv_builder_end(builder);
    g_settings_set_strv(andesite_settings(), "muted-apps", (const char *const *)result);
}

static int by_name(gconstpointer a, gconstpointer b)
{
    const char *x = g_app_info_get_display_name((GAppInfo *)a), *y = g_app_info_get_display_name((GAppInfo *)b);
    return g_utf8_collate(x ? x : "", y ? y : "");
}

static void app_entry_free(gpointer p)
{
    AppEntry *e = p;
    g_free(e->id);
    g_free(e->name);
    g_clear_object(&e->icon);
    g_free(e);
}

static AppsState *apps_state_ref(AppsState *s)
{
    s->refs++;
    return s;
}

static void apps_state_unref(gpointer p)
{
    AppsState *s = p;
    if (--s->refs > 0)
        return;
    g_clear_object(&s->cancel);
    g_clear_pointer(&s->apps, g_ptr_array_unref);
    g_free(s);
}

static void on_page_destroy(GtkWidget *page, AppsState *s)
{
    s->closed = TRUE;
    s->group = NULL;
    g_cancellable_cancel(s->cancel);
    g_clear_handle_id(&s->idle_id, g_source_remove);
}

static void apps_owner_free(gpointer p)
{
    on_page_destroy(NULL, p);
    apps_state_unref(p);
}

/* Runs in a worker thread: reading and sorting desktop entries can take a
 * second with a large applications menu, so it must not block the page. */
static void gather_apps(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    GList *all = g_list_sort(g_app_info_get_all(), by_name);
    GPtrArray *apps = g_ptr_array_new_with_free_func(app_entry_free);
    gboolean cancelled = FALSE;
    for (GList *l = all; l; l = l->next) {
        if (g_cancellable_is_cancelled(cancel)) {
            cancelled = TRUE;
            break;
        }
        GAppInfo *info = l->data;
        const char *id = g_app_info_get_id(info);
        if (!id || !g_app_info_should_show(info))
            continue;
        AppEntry *e = g_new0(AppEntry, 1);
        e->id = g_strdup(id);
        const char *name = g_app_info_get_display_name(info);
        e->name = g_strdup(name && *name ? name : id);
        GIcon *icon = g_app_info_get_icon(info);
        e->icon = icon ? g_object_ref(icon) : NULL;
        g_ptr_array_add(apps, e);
    }
    g_list_free_full(all, g_object_unref);
    if (cancelled || g_cancellable_is_cancelled(cancel)) {
        g_ptr_array_unref(apps);
        g_task_return_error_if_cancelled(task);
        return;
    }
    g_task_return_pointer(task, apps, (GDestroyNotify)g_ptr_array_unref);
}

static gboolean add_rows(gpointer data)
{
    AppsState *s = data;
    if (s->closed || !s->group || !s->apps) {
        s->idle_id = 0;
        return G_SOURCE_REMOVE;
    }
    gint64 until = g_get_monotonic_time() + ROW_BATCH_US;
    while (s->next < s->apps->len) {
        AppEntry *e = s->apps->pdata[s->next++];
        GtkWidget *row = adw_switch_row_new();
        GtkWidget *icon = e->icon ? gtk_image_new_from_gicon(e->icon) : gtk_image_new_from_icon_name("application-x-executable-symbolic");
        gtk_image_set_pixel_size(GTK_IMAGE(icon), 32);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), e->name);
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), icon);
        adw_switch_row_set_active(ADW_SWITCH_ROW(row), !muted(e->id));
        g_object_set_data_full(G_OBJECT(row), "app-id", g_strdup(e->id), g_free);
        g_signal_connect(row, "notify::active", G_CALLBACK(on_app), NULL);
        adw_preferences_group_add(s->group, row);
        if (g_get_monotonic_time() >= until)
            break;
    }
    if (s->next >= s->apps->len) {
        g_clear_pointer(&s->apps, g_ptr_array_unref);
        s->idle_id = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static void on_apps_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    AppsState *s = data;
    g_autoptr(GError) error = NULL;
    GPtrArray *apps = g_task_propagate_pointer(G_TASK(result), &error);
    if (!apps || s->closed || !s->group) {
        if (apps)
            g_ptr_array_unref(apps);
        apps_state_unref(s);
        return;
    }
    s->apps = apps;
    s->next = 0;
    if (s->apps->len) {
        s->idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, add_rows, apps_state_ref(s), apps_state_unref);
    } else {
        adw_preferences_group_set_description(s->group, "No applications were found.");
        g_clear_pointer(&s->apps, g_ptr_array_unref);
    }
    apps_state_unref(s);
}

GtkWidget *page_notifications_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *general = group_new(page, NULL, NULL);
    row_switch(general, "Do not disturb", "Collect notifications quietly; urgent ones still appear", "do-not-disturb");
    row_switch(general, "Sounds", NULL, "sounds");
    row_switch(general, "Show on the lock screen", "Only the name of the app, never the text", "lock-screen-notifications");

    AdwPreferencesGroup *apps = group_new(page, "Apps", NULL);
    AppsState *s = g_new0(AppsState, 1);
    s->refs = 1;
    s->group = apps;
    s->cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(page), "notification-apps", s, apps_owner_free);
    g_signal_connect(page, "destroy", G_CALLBACK(on_page_destroy), s);
    g_autoptr(GTask) task = g_task_new(NULL, s->cancel, on_apps_ready, apps_state_ref(s));
    g_task_run_in_thread(task, gather_apps);
    return GTK_WIDGET(page);
}
