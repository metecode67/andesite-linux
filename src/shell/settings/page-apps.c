#include "settings.h"
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <gio/gdesktopappinfo.h>
#include <glib/gstdio.h>
#include <sys/stat.h>

/* --- Default apps --------------------------------------------------------- */

#define ICON_SIZE 64
#define ICON_MAX_PIXELS (40 * 1024 * 1024)
#define ICON_MAX_BYTES (32 * 1024 * 1024)

static void cancel_unref(gpointer data)
{
    GCancellable *cancel = data;
    g_cancellable_cancel(cancel);
    g_object_unref(cancel);
}

typedef struct { const char *title, *types[12]; } Kind;
static const Kind kinds[] = {
    { "Web", { "x-scheme-handler/https", "x-scheme-handler/http", "text/html", NULL } },
    { "Files", { "inode/directory", NULL } },
    { "Text", { "text/plain", NULL } },
    { "Pictures", { "image/png", "image/jpeg", "image/gif", "image/webp", "image/bmp", "image/svg+xml", NULL } },
    { "Music", { "audio/mpeg", "audio/flac", "audio/ogg", "audio/x-wav", "audio/mp4", NULL } },
    { "Videos", { "video/mp4", "video/x-matroska", "video/webm", "video/mpeg", "video/quicktime", NULL } },
    { "Documents", { "application/pdf", NULL } },
};

G_STATIC_ASSERT(G_N_ELEMENTS(kinds[0].types) <= 32);

static void on_default(AdwComboRow *row, GParamSpec *pspec, const Kind *kind);

static char *app_name(GAppInfo *info, gpointer data) { return g_strdup(g_app_info_get_display_name(info)); }

typedef struct { GPtrArray *apps; GArray *masks; guint selected; } DefaultRow;
typedef struct { DefaultRow rows[G_N_ELEMENTS(kinds)]; } DefaultsData;
typedef struct { GWeakRef group; } DefaultsJob;

static void defaults_data_free(gpointer p)
{
    DefaultsData *data = p;
    if (!data)
        return;
    for (guint i = 0; i < G_N_ELEMENTS(data->rows); i++) {
        g_clear_pointer(&data->rows[i].apps, g_ptr_array_unref);
        g_clear_pointer(&data->rows[i].masks, g_array_unref);
    }
    g_free(data);
}

static DefaultsData *collect_defaults(GCancellable *cancel)
{
    DefaultsData *data = g_new0(DefaultsData, 1);
    for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) {
        if (g_cancellable_is_cancelled(cancel)) {
            defaults_data_free(data);
            return NULL;
        }
        g_autoptr(GAppInfo) now = NULL;
        for (int t = 0; kinds[i].types[t] && !now; t++)
            now = g_app_info_get_default_for_type(kinds[i].types[t], FALSE);
        GPtrArray *apps = g_ptr_array_new_with_free_func(g_object_unref);
        /* Record the types for which GIO offered each app, including inherited
         * and user-added associations not in its desktop file. */
        g_autoptr(GArray) masks = g_array_new(FALSE, FALSE, sizeof(guint32));
        GHashTable *seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
        guint selected = GTK_INVALID_LIST_POSITION;
        for (int t = 0; kinds[i].types[t]; t++) {
            if (g_cancellable_is_cancelled(cancel))
                break;
            GList *all = g_app_info_get_all_for_type(kinds[i].types[t]);
            for (GList *l = all; l && !g_cancellable_is_cancelled(cancel); l = l->next) {
                GAppInfo *info = l->data;
                const char *id = g_app_info_get_id(info);
                char *key = id ? g_strdup(id)
                               : g_strdup_printf("%s\037%s", g_app_info_get_display_name(info), g_app_info_get_executable(info));
                guint32 bit = 1u << t;
                gpointer index;
                if (g_hash_table_lookup_extended(seen, key, NULL, &index)) {
                    g_array_index(masks, guint32, GPOINTER_TO_UINT(index)) |= bit;
                    g_free(key);
                    continue;
                }
                g_hash_table_insert(seen, key, GUINT_TO_POINTER(apps->len));
                g_array_append_val(masks, bit);
                if (now && g_app_info_equal(now, info))
                    selected = apps->len;
                g_ptr_array_add(apps, g_object_ref(info));
            }
            g_list_free_full(all, g_object_unref);
        }
        g_hash_table_unref(seen);
        if (g_cancellable_is_cancelled(cancel)) {
            g_ptr_array_unref(apps);
            defaults_data_free(data);
            return NULL;
        }
        data->rows[i].apps = apps;
        data->rows[i].masks = g_steal_pointer(&masks);
        data->rows[i].selected = selected;
    }
    return data;
}

static void defaults_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    DefaultsData *result = collect_defaults(cancel);
    if (!result) {
        g_task_return_error_if_cancelled(task);
        return;
    }
    g_task_return_pointer(task, result, defaults_data_free);
}

static void defaults_job_free(gpointer p)
{
    DefaultsJob *job = p;
    g_weak_ref_clear(&job->group);
    g_free(job);
}

static void install_defaults(AdwPreferencesGroup *group, DefaultsData *data)
{
    for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) {
        g_autoptr(GListStore) store = g_list_store_new(G_TYPE_APP_INFO);
        g_object_set_data_full(G_OBJECT(store), "andesite-type-masks", g_steal_pointer(&data->rows[i].masks),
                               (GDestroyNotify)g_array_unref);
        if (data->rows[i].apps->len)
            g_list_store_splice(store, 0, 0, data->rows[i].apps->pdata, data->rows[i].apps->len);
        GtkWidget *row = adw_combo_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), kinds[i].title);
        adw_combo_row_set_expression(ADW_COMBO_ROW(row), gtk_cclosure_expression_new(G_TYPE_STRING, NULL, 0, NULL, G_CALLBACK(app_name), NULL, NULL));
        adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(store));
        adw_combo_row_set_selected(ADW_COMBO_ROW(row), data->rows[i].selected);
        g_object_set_data(G_OBJECT(row), "selected", GUINT_TO_POINTER(data->rows[i].selected));
        if (!g_list_model_get_n_items(G_LIST_MODEL(store))) {
            adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "No installed app can do this");
            gtk_widget_set_sensitive(row, FALSE);
        }
        g_signal_connect(row, "notify::selected", G_CALLBACK(on_default), (gpointer)&kinds[i]);
        adw_preferences_group_add(group, row);
    }
}

static void on_defaults_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(result);
    DefaultsJob *job = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    DefaultsData *list = g_task_propagate_pointer(task, &error);
    if (!list)
        return;
    GtkWidget *group = g_weak_ref_get(&job->group);
    if (group) {
        install_defaults(ADW_PREFERENCES_GROUP(group), list);
        g_object_unref(group);
    }
    defaults_data_free(list);
}

static void add_defaults(AdwPreferencesPage *page)
{
    AdwPreferencesGroup *group = group_new(page, "Default apps", "What opens links and files.");
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(group), "defaults-cancel", cancel, cancel_unref);
    DefaultsJob *job = g_new0(DefaultsJob, 1);
    g_weak_ref_init(&job->group, G_OBJECT(group));
    g_autoptr(GTask) task = g_task_new(NULL, cancel, on_defaults_ready, NULL);
    g_task_set_task_data(task, job, defaults_job_free);
    g_task_run_in_thread(task, defaults_thread);
}

typedef struct { GWeakRef row; GAppInfo *info; const Kind *kind; guint32 mask; guint previous, selected; } DefaultChange;

static void default_change_free(gpointer p)
{
    DefaultChange *change = p;
    g_weak_ref_clear(&change->row);
    g_clear_object(&change->info);
    g_free(change);
}

static void change_default_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    DefaultChange *change = data;
    g_autoptr(GError) error = NULL;
    static GMutex lock;
    g_mutex_lock(&lock);
    for (int i = 0; change->kind->types[i]; i++) {
        if (g_cancellable_is_cancelled(cancel))
            break;
        if (!(change->mask & (1u << i)))
            continue;
        if (!g_app_info_set_as_default_for_type(change->info, change->kind->types[i], &error)) {
            g_mutex_unlock(&lock);
            g_task_return_error(task, error ? g_steal_pointer(&error)
                                            : g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot set the default application"));
            return;
        }
    }
    g_mutex_unlock(&lock);
    if (g_cancellable_is_cancelled(cancel)) {
        g_task_return_error_if_cancelled(task);
        return;
    }
    g_task_return_boolean(task, TRUE);
}

static void on_default_changed(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(result);
    if (data)
        g_application_release(G_APPLICATION(data));
    DefaultChange *change = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    gboolean ok = g_task_propagate_boolean(task, &error);
    GtkWidget *row = g_weak_ref_get(&change->row);
    if (!row)
        return;
    gtk_widget_set_sensitive(row, TRUE);
    if (ok) {
        g_object_set_data(G_OBJECT(row), "selected", GUINT_TO_POINTER(change->selected));
    } else {
        g_object_set_data(G_OBJECT(row), "updating", GINT_TO_POINTER(1));
        adw_combo_row_set_selected(ADW_COMBO_ROW(row), change->previous);
        g_object_set_data(G_OBJECT(row), "updating", NULL);
        if (error && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
            andesite_toast(row, "%s", error->message);
    }
    g_object_unref(row);
}

static void on_default(AdwComboRow *row, GParamSpec *pspec, const Kind *kind)
{
    if (g_object_get_data(G_OBJECT(row), "updating"))
        return;
    GAppInfo *info = adw_combo_row_get_selected_item(row);
    if (!info)
        return;
    guint selected = adw_combo_row_get_selected(row);
    guint previous = GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row), "selected"));
    gtk_widget_set_sensitive(GTK_WIDGET(row), FALSE);
    DefaultChange *change = g_new0(DefaultChange, 1);
    g_weak_ref_init(&change->row, G_OBJECT(row));
    change->info = g_object_ref(info);
    change->kind = kind;
    change->previous = previous;
    change->selected = selected;
    GArray *masks = g_object_get_data(G_OBJECT(adw_combo_row_get_model(row)), "andesite-type-masks");
    change->mask = g_array_index(masks, guint32, adw_combo_row_get_selected(row));
    GApplication *app = g_application_get_default();
    if (app)
        g_application_hold(app);
    g_autoptr(GTask) task = g_task_new(NULL, NULL, on_default_changed, app);
    g_task_set_task_data(task, change, default_change_free);
    g_task_run_in_thread(task, change_default_thread);
}

/* --- Installed apps ------------------------------------------------------- */

static void on_finished(AndesiteJob *job, gboolean ok, const char *message, gpointer widget)
{
    andesite_toast(widget, "%s", ok ? "Removed" : *message ? message : "It could not be removed");
    g_object_unref(job);
}

static void on_removing(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) group = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    if (reply) {
        const char *path;
        g_variant_get(reply, "(&o)", &path);
        g_signal_connect_object(andesite_job_new(path), "finished", G_CALLBACK(on_finished), group, 0);
        andesite_toast(group, "Removing…");
    } else if (text) {
        andesite_toast(group, "%s", text);
    }
}

static void on_remove_answer(AdwAlertDialog *dialog, const char *response, gpointer group)
{
    const char *package = g_object_get_data(G_OBJECT(dialog), "package");
    if (g_str_equal(response, "remove")) {
        const char *names[] = { package, NULL };
        g_autofree char *reason = g_strdup_printf("Uninstall %s", (char *)g_object_get_data(G_OBJECT(dialog), "title"));
        andesite_call("Packages", "Remove", g_variant_new("(^as)", names), reason, NULL, on_removing, g_object_ref(group));
    }
}

static void on_remove(GtkButton *button, gpointer group)
{
    const char *title = g_object_get_data(G_OBJECT(button), "title");
    g_autofree char *heading = g_strdup_printf("Uninstall %s?", title);
    AdwDialog *dialog = adw_alert_dialog_new(heading, "Your documents and settings stay.");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", "Cancel", "remove", "Uninstall", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "remove", ADW_RESPONSE_DESTRUCTIVE);
    g_object_set_data_full(G_OBJECT(dialog), "package", g_strdup(g_object_get_data(G_OBJECT(button), "package")), g_free);
    g_object_set_data_full(G_OBJECT(dialog), "title", g_strdup(title), g_free);
    g_signal_connect_object(dialog, "response", G_CALLBACK(on_remove_answer), group, 0);
    adw_dialog_present(dialog, GTK_WIDGET(button));
}

static void on_open(GtkButton *button, gpointer data) { andesite_launch(g_object_get_data(G_OBJECT(button), "id"), NULL); }

typedef struct { GtkWidget *image; char *path; } IconRequest;
typedef struct { GPtrArray *requests; GCancellable *cancel; } IconJob;

static void icon_request_free(gpointer p)
{
    IconRequest *r = p;
    g_clear_object(&r->image);
    g_free(r->path);
    g_free(r);
}

static void icon_job_free(gpointer p)
{
    IconJob *job = p;
    g_ptr_array_unref(job->requests);
    g_clear_object(&job->cancel);
    g_free(job);
}

static void images_free(gpointer p)
{
    GPtrArray *images = p;
    for (guint i = 0; i < images->len; i++) {
        GBytes *bytes = images->pdata[i];
        if (bytes)
            g_bytes_unref(bytes);
    }
    g_ptr_array_unref(images);
}

static GBytes *load_icon(const char *path, GCancellable *cancel)
{
    if (g_cancellable_is_cancelled(cancel))
        return NULL;
    GStatBuf st;
    if (g_stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size > ICON_MAX_BYTES)
        return NULL;
    int w = 0, h = 0;
    if (!gdk_pixbuf_get_file_info(path, &w, &h) || w <= 0 || h <= 0 || (gint64)w * h > ICON_MAX_PIXELS)
        return NULL;
    g_autoptr(GdkPixbuf) pixbuf = gdk_pixbuf_new_from_file_at_scale(path, ICON_SIZE, ICON_SIZE, TRUE, NULL);
    if (!pixbuf)
        return NULL;
    if (g_cancellable_is_cancelled(cancel))
        return NULL;
    gchar *buffer = NULL;
    gsize size = 0;
    if (!gdk_pixbuf_save_to_bufferv(pixbuf, &buffer, &size, "png", NULL, NULL, NULL)) {
        g_free(buffer);
        return NULL;
    }
    return g_bytes_new_take(buffer, size);
}

static void icons_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
    IconJob *job = data;
    GPtrArray *images = g_ptr_array_new();
    GHashTable *cache = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_bytes_unref);
    for (guint i = 0; i < job->requests->len; i++) {
        if (g_cancellable_is_cancelled(cancel)) {
            g_hash_table_unref(cache);
            images_free(images);
            g_task_return_error_if_cancelled(task);
            return;
        }
        IconRequest *r = job->requests->pdata[i];
        GBytes *bytes = g_hash_table_lookup(cache, r->path);
        if (!bytes) {
            bytes = load_icon(r->path, cancel);
            if (bytes)
                g_hash_table_insert(cache, g_strdup(r->path), bytes);
        }
        g_ptr_array_add(images, bytes ? g_bytes_ref(bytes) : NULL);
    }
    g_hash_table_unref(cache);
    g_task_return_pointer(task, images, images_free);
}

static void on_icons_ready(GObject *source, GAsyncResult *result, gpointer data)
{
    GTask *task = G_TASK(result);
    IconJob *job = g_task_get_task_data(task);
    g_autoptr(GError) error = NULL;
    GPtrArray *images = g_task_propagate_pointer(task, &error);
    if (!images)
        return;
    if (g_cancellable_is_cancelled(job->cancel)) {
        images_free(images);
        return;
    }
    for (guint i = 0; i < job->requests->len && i < images->len; i++) {
        IconRequest *r = job->requests->pdata[i];
        GBytes *bytes = images->pdata[i];
        if (!bytes)
            continue;
        g_autoptr(GdkTexture) texture = gdk_texture_new_from_bytes(bytes, NULL);
        if (texture)
            gtk_image_set_from_paintable(GTK_IMAGE(r->image), GDK_PAINTABLE(texture));
    }
    images_free(images);
}

static void start_icons(AdwPreferencesGroup *group, GPtrArray *requests)
{
    GCancellable *cancel = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(group), "icons-cancel", cancel, cancel_unref);
    IconJob *job = g_new0(IconJob, 1);
    job->requests = requests;
    job->cancel = g_object_ref(cancel);
    g_autoptr(GTask) task = g_task_new(NULL, cancel, on_icons_ready, NULL);
    g_task_set_task_data(task, job, icon_job_free);
    g_task_run_in_thread(task, icons_thread);
}

static void fill(GtkWidget *owner, GVariant *list)
{
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(owner);
    group_clear(group);
    g_object_set_data(G_OBJECT(group), "icons-cancel", NULL);
    GPtrArray *icons = g_ptr_array_new_with_free_func(icon_request_free);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        if (!andesite_dict_bool(v, "installed"))
            continue;
        const char *id = andesite_dict_string(v, "id"), *name = andesite_dict_string(v, "name"), *icon = andesite_dict_string(v, "icon");
        GtkWidget *row = adw_action_row_new(), *open = flat_button("Open", NULL, FALSE), *remove = flat_button("user-trash-symbolic", "Uninstall", TRUE);
        GtkWidget *image;
        if (*icon == '/') {
            image = gtk_image_new_from_icon_name("image-missing");
            IconRequest *r = g_new0(IconRequest, 1);
            r->image = g_object_ref(image);
            r->path = g_strdup(icon);
            g_ptr_array_add(icons, r);
        } else {
            image = gtk_image_new_from_icon_name(icon);
        }
        g_autofree char *size = format_size(andesite_dict_uint(v, "size"));
        g_autofree char *subtitle = g_strdup_printf("%s · %s", andesite_dict_string(v, "version"), size);
        gtk_image_set_pixel_size(GTK_IMAGE(image), 32);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), name);
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), subtitle);
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), image);
        g_object_set_data_full(G_OBJECT(open), "id", g_strdup(id), g_free);
        g_object_set_data_full(G_OBJECT(remove), "package", g_strdup(andesite_dict_string(v, "package")), g_free);
        g_object_set_data_full(G_OBJECT(remove), "title", g_strdup(name), g_free);
        g_signal_connect(open, "clicked", G_CALLBACK(on_open), NULL);
        g_signal_connect(remove, "clicked", G_CALLBACK(on_remove), group);
        /* The desktop's own programs come and go with the desktop */
        gtk_widget_set_visible(remove, !g_str_has_prefix(andesite_dict_string(v, "package"), "andesite-"));
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), remove);
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), open);
        group_track(group, row);
    }
    if (icons->len)
        start_icons(group, icons);
    else
        g_ptr_array_unref(icons);
}

typedef struct {
    GtkWidget *page, *group;
    gboolean mapped, dirty, failed;
    guint serial;
    GCancellable *cancel;
} AppsState;

typedef struct {
    GWeakRef page;
    guint serial;
} AppsLoad;

static void apps_state_free(gpointer data)
{
    AppsState *s = data;
    if (s->cancel)
        g_cancellable_cancel(s->cancel);
    g_clear_object(&s->cancel);
    g_free(s);
}

static void on_apps_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    AppsLoad *load = data;
    g_autoptr(GtkWidget) page = g_weak_ref_get(&load->page);
    guint serial = load->serial;
    g_weak_ref_clear(&load->page);
    g_free(load);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!page)
        return;
    AppsState *s = g_object_get_data(G_OBJECT(page), "apps-state");
    if (!s || serial != s->serial)
        return;
    g_clear_object(&s->cancel);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED) || !s->mapped) {
        s->dirty = TRUE;
        return;
    }
    if (reply) {
        if (s->failed) {
            s->failed = FALSE;
            adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(s->group), NULL);
        }
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        fill(s->group, list);
    } else {
        g_autofree char *text = andesite_error_text(error);
        if (text)
            g_message("%s", text);
        /* A failed refresh is not an empty list. Keep the existing rows and
         * their icons; the next map or Packages.Changed will retry once. */
        s->dirty = TRUE;
        if (!s->failed) {
            s->failed = TRUE;
            const char *message = "Could not load the latest installed apps. Reopen this page to try again.";
            adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(s->group), message);
            andesite_say(s->group, message);
        }
    }
}

static void request_apps(AppsState *s)
{
    if (!s->mapped) {
        s->dirty = TRUE;
        return;
    }
    if (s->cancel) {
        g_cancellable_cancel(s->cancel);
        g_clear_object(&s->cancel);
    }
    s->serial++;
    s->cancel = g_cancellable_new();
    s->dirty = FALSE;
    AppsLoad *load = g_new0(AppsLoad, 1);
    g_weak_ref_init(&load->page, s->page);
    load->serial = s->serial;
    andesite_call("Packages", "ListApps", NULL, NULL, s->cancel, on_apps_loaded, load);
}

static void on_apps_map(GtkWidget *page, AppsState *s)
{
    (void)page;
    s->mapped = TRUE;
    if (s->dirty)
        request_apps(s);
}

static void on_apps_unmap(GtkWidget *page, AppsState *s)
{
    (void)page;
    s->mapped = FALSE;
    if (s->cancel) {
        s->serial++;
        g_cancellable_cancel(s->cancel);
        g_clear_object(&s->cancel);
        s->dirty = TRUE;
    }
}

static void on_packages_changed(GVariant *params, gpointer page)
{
    (void)params;
    AppsState *s = g_object_get_data(G_OBJECT(page), "apps-state");
    if (!s)
        return;
    if (s->mapped)
        request_apps(s);
    else
        s->dirty = TRUE;
}

static void on_software(GtkButton *button, gpointer data) { andesite_launch("org.andesite.Software.desktop", NULL); }

GtkWidget *page_apps_new(void)
{
    AdwPreferencesPage *page = page_new();
    add_defaults(page);
    AdwPreferencesGroup *group = group_new(page, "Installed apps", NULL);
    GtkWidget *more = flat_button("Get more apps", NULL, FALSE);
    g_signal_connect(more, "clicked", G_CALLBACK(on_software), NULL);
    adw_preferences_group_set_header_suffix(group, more);
    AppsState *s = g_new0(AppsState, 1);
    s->page = GTK_WIDGET(page);
    s->group = GTK_WIDGET(group);
    s->dirty = TRUE;
    g_object_set_data_full(G_OBJECT(page), "apps-state", s, apps_state_free);
    g_signal_connect(page, "map", G_CALLBACK(on_apps_map), s);
    g_signal_connect(page, "unmap", G_CALLBACK(on_apps_unmap), s);
    andesite_on_signal("Packages", "Changed", page, on_packages_changed, page);
    return GTK_WIDGET(page);
}
