#include "settings.h"
#include <gio/gdesktopappinfo.h>

static void reload(GVariant *params, gpointer group) ;

/* --- Default apps --------------------------------------------------------- */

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

static void on_default(AdwComboRow *row, GParamSpec *pspec, const Kind *kind)
{
    GAppInfo *info = adw_combo_row_get_selected_item(row);
    if (!info)
        return;
    GArray *masks = g_object_get_data(G_OBJECT(adw_combo_row_get_model(row)), "andesite-type-masks");
    guint32 mask = g_array_index(masks, guint32, adw_combo_row_get_selected(row));
    g_autoptr(GError) error = NULL;
    for (int i = 0; kind->types[i]; i++)
        if ((mask & (1u << i)) &&
            !g_app_info_set_as_default_for_type(info, kind->types[i], &error)) {
            andesite_toast(GTK_WIDGET(row), "%s", error->message);
            return;
        }
}

static char *app_name(GAppInfo *info, gpointer data) { return g_strdup(g_app_info_get_display_name(info)); }

static void add_defaults(AdwPreferencesPage *page)
{
    AdwPreferencesGroup *group = group_new(page, "Default apps", "What opens links and files.");
    for (guint i = 0; i < G_N_ELEMENTS(kinds); i++) {
        g_autoptr(GListStore) store = g_list_store_new(G_TYPE_APP_INFO);
        /* GIO's list includes inherited and user-added associations that need
         * not appear in the desktop file. Remember which types offered each
         * app so selecting it changes exactly those defaults. */
        GArray *masks = g_array_new(FALSE, FALSE, sizeof(guint32));
        g_object_set_data_full(G_OBJECT(store), "andesite-type-masks", masks, (GDestroyNotify)g_array_unref);
        g_autoptr(GAppInfo) now = NULL;
        for (int t = 0; kinds[i].types[t] && !now; t++)
            now = g_app_info_get_default_for_type(kinds[i].types[t], FALSE);
        guint selected = GTK_INVALID_LIST_POSITION;
        for (int t = 0; kinds[i].types[t]; t++) {
            GList *all = g_app_info_get_all_for_type(kinds[i].types[t]);
            for (GList *l = all; l; l = l->next) {
                guint n = g_list_model_get_n_items(G_LIST_MODEL(store)), j;
                for (j = 0; j < n; j++) {
                    g_autoptr(GAppInfo) app = g_list_model_get_item(G_LIST_MODEL(store), j);
                    if (g_app_info_equal(app, l->data))
                        break;
                }
                if (j == n) {
                    guint32 mask = 0;
                    g_array_append_val(masks, mask);
                    g_list_store_append(store, l->data);
                    if (now && g_app_info_equal(now, l->data))
                        selected = j;
                }
                g_array_index(masks, guint32, j) |= 1u << t;
            }
            g_list_free_full(all, g_object_unref);
        }
        GtkWidget *row = adw_combo_row_new();
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), kinds[i].title);
        adw_combo_row_set_expression(ADW_COMBO_ROW(row), gtk_cclosure_expression_new(G_TYPE_STRING, NULL, 0, NULL, G_CALLBACK(app_name), NULL, NULL));
        adw_combo_row_set_model(ADW_COMBO_ROW(row), G_LIST_MODEL(store));
        adw_combo_row_set_selected(ADW_COMBO_ROW(row), selected);
        if (!g_list_model_get_n_items(G_LIST_MODEL(store))) {
            adw_action_row_set_subtitle(ADW_ACTION_ROW(row), "No installed app can do this");
            gtk_widget_set_sensitive(row, FALSE);
        }
        g_signal_connect(row, "notify::selected", G_CALLBACK(on_default), (gpointer)&kinds[i]);
        adw_preferences_group_add(group, row);
    }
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

static void fill(GtkWidget *owner, GVariant *list)
{
    AdwPreferencesGroup *group = ADW_PREFERENCES_GROUP(owner);
    group_clear(group);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        if (!andesite_dict_bool(v, "installed"))
            continue;
        const char *id = andesite_dict_string(v, "id"), *name = andesite_dict_string(v, "name"), *icon = andesite_dict_string(v, "icon");
        GtkWidget *row = adw_action_row_new(), *open = flat_button("Open", NULL, FALSE), *remove = flat_button("user-trash-symbolic", "Uninstall", TRUE);
        GtkWidget *image = *icon == '/' ? gtk_image_new_from_file(icon) : gtk_image_new_from_icon_name(icon);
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
}

static void reload(GVariant *params, gpointer group) { load_list(group, "Packages", "ListApps", fill); }

static void on_software(GtkButton *button, gpointer data) { andesite_launch("org.andesite.Software.desktop", NULL); }

GtkWidget *page_apps_new(void)
{
    AdwPreferencesPage *page = page_new();
    add_defaults(page);
    AdwPreferencesGroup *group = group_new(page, "Installed apps", NULL);
    GtkWidget *more = flat_button("Get more apps", NULL, FALSE);
    g_signal_connect(more, "clicked", G_CALLBACK(on_software), NULL);
    adw_preferences_group_set_header_suffix(group, more);
    andesite_on_signal("Packages", "Changed", group, reload, group);
    reload(NULL, group);
    return GTK_WIDGET(page);
}
