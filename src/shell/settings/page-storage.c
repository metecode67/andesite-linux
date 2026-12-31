#include "settings.h"

static void reload(GVariant *params, gpointer page);

static void on_done(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) widget = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    if (text)
        andesite_toast(widget, "%s", text);
    gtk_widget_set_sensitive(widget, TRUE);
    /* Mount and eject change the volume without a VolumeAdded/Removed signal. */
    GtkWidget *page = gtk_widget_get_ancestor(widget, ADW_TYPE_PREFERENCES_PAGE);
    if (page)
        reload(NULL, page);
}

static void on_action(GtkButton *button, gpointer data)
{
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
    andesite_call("Storage", g_object_get_data(G_OBJECT(button), "method"),
                  g_variant_new("(s)", g_object_get_data(G_OBJECT(button), "device")), NULL, NULL, on_done, g_object_ref(button));
}

static void on_open(GtkButton *button, gpointer data)
{
    g_autofree char *uri = g_filename_to_uri(g_object_get_data(G_OBJECT(button), "path"), NULL, NULL);
    if (uri)
        andesite_launch("org.andesite.Files.desktop", uri);
}

static void fill(GtkWidget *owner, GVariant *list)
{
    AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(owner);
    GPtrArray *groups = g_object_get_data(G_OBJECT(page), "groups");
    for (guint i = 0; i < groups->len; i++)
        adw_preferences_page_remove(page, groups->pdata[i]);
    g_ptr_array_set_size(groups, 0);

    g_autoptr(GHashTable) by_drive = g_hash_table_new(g_str_hash, g_str_equal);
    for (gsize i = 0; i < g_variant_n_children(list); i++) {
        g_autoptr(GVariant) v = g_variant_get_child_value(list, i);
        const char *drive = andesite_dict_string(v, "drive"), *device = andesite_dict_string(v, "device");
        const char *label = andesite_dict_string(v, "label"), *mount = andesite_dict_string(v, "mount_point");
        guint64 size = andesite_dict_uint(v, "size"), used = andesite_dict_uint(v, "used");
        gboolean removable = andesite_dict_bool(v, "removable");

        AdwPreferencesGroup *group = g_hash_table_lookup(by_drive, drive);
        if (!group) {
            group = group_new(page, *drive ? drive : "Drive", NULL);
            g_hash_table_insert(by_drive, (gpointer)drive, group); /* borrowed from `list`, which outlives this */
            g_ptr_array_add(groups, group);
        }
        GtkWidget *row = adw_action_row_new(), *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        g_autofree char *size_text = format_size(size), *used_text = format_size(used);
        g_autofree char *where = *mount ? g_strdup_printf("%s · %s · %s", mount, device, andesite_dict_string(v, "fstype"))
                                        : g_strdup_printf("%s · %s", device, andesite_dict_string(v, "fstype"));
        g_autofree char *usage = *mount ? g_strdup_printf("%s of %s used", used_text, size_text) : g_strdup(size_text);
        adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
        adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), *label ? label : removable ? "Removable drive" : "Volume");
        adw_action_row_set_subtitle(ADW_ACTION_ROW(row), where);
        adw_action_row_add_prefix(ADW_ACTION_ROW(row), gtk_image_new_from_icon_name(removable ? "media-removable-symbolic" : "drive-harddisk-symbolic"));

        GtkWidget *text = gtk_label_new(usage);
        gtk_widget_add_css_class(text, "caption");
        gtk_widget_add_css_class(text, "dim-label");
        gtk_widget_set_valign(box, GTK_ALIGN_CENTER);
        gtk_box_append(GTK_BOX(box), text);
        if (*mount && size) {
            GtkWidget *bar = gtk_level_bar_new();
            gtk_widget_set_size_request(bar, 170, 8);
            gtk_level_bar_set_value(GTK_LEVEL_BAR(bar), CLAMP((double)used / size, 0, 1));
            gtk_box_append(GTK_BOX(box), bar);
        }
        adw_action_row_add_suffix(ADW_ACTION_ROW(row), box);
        if (*mount) {
            GtkWidget *open = flat_button("folder-open-symbolic", "Open in Files", TRUE);
            g_object_set_data_full(G_OBJECT(open), "path", g_strdup(mount), g_free);
            g_signal_connect(open, "clicked", G_CALLBACK(on_open), NULL);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), open);
        }
        if (removable) {
            GtkWidget *button = *mount ? flat_button("media-eject-symbolic", "Eject", TRUE) : flat_button("Connect", "Make its files available", FALSE);
            g_object_set_data(G_OBJECT(button), "method", *mount ? "Eject" : "Mount");
            g_object_set_data_full(G_OBJECT(button), "device", g_strdup(device), g_free);
            g_signal_connect(button, "clicked", G_CALLBACK(on_action), NULL);
            adw_action_row_add_suffix(ADW_ACTION_ROW(row), button);
        }
        adw_preferences_group_add(group, row);
    }
    if (!groups->len)
        g_ptr_array_add(groups, group_new(page, NULL, "No drives were found."));
}

static void reload(GVariant *params, gpointer page) { load_list(page, "Storage", "ListVolumes", fill); }

GtkWidget *page_storage_new(void)
{
    AdwPreferencesPage *page = page_new();
    g_object_set_data_full(G_OBJECT(page), "groups", g_ptr_array_new(), (GDestroyNotify)g_ptr_array_unref);
    andesite_on_signal("Storage", "VolumeAdded", page, reload, page);
    andesite_on_signal("Storage", "VolumeRemoved", page, reload, page);
    reload(NULL, page);
    return GTK_WIDGET(page);
}
