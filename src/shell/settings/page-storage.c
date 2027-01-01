#include "settings.h"

typedef struct {
    GPtrArray *groups;
    GCancellable *loads, *actions;
    guint serial;
    gboolean mapped;      /* between map and unmap */
    gboolean ever_mapped; /* the initial map keeps the constructor's read */
    gboolean dirty;       /* reload once the page is mapped again */
} Storage;

typedef struct { GWeakRef page; guint serial; } Load;
typedef struct { GWeakRef page, button; } Action;

static void storage_free(gpointer p)
{
    Storage *s = p;
    g_cancellable_cancel(s->loads);
    g_cancellable_cancel(s->actions);
    g_clear_object(&s->loads);
    g_clear_object(&s->actions);
    g_ptr_array_unref(s->groups);
    g_free(s);
}

static void reload(GtkWidget *page);
static void request_reload(GtkWidget *page);

static void on_done(GObject *source, GAsyncResult *result, gpointer data)
{
    Action *a = data;
    g_autoptr(GtkWidget) page = g_weak_ref_get(&a->page);
    g_autoptr(GtkWidget) button = g_weak_ref_get(&a->button);
    g_weak_ref_clear(&a->page);
    g_weak_ref_clear(&a->button);
    g_free(a);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_autofree char *text = andesite_error_text(error);
    if (button)
        gtk_widget_set_sensitive(button, TRUE);
    if (text)
        andesite_toast(page, "%s", text);
    if (page) /* Mount and eject change the volume without a VolumeAdded/Removed signal. */
        request_reload(page);
}

static void on_action(GtkButton *button, gpointer data)
{
    GtkWidget *page = gtk_widget_get_ancestor(GTK_WIDGET(button), ADW_TYPE_PREFERENCES_PAGE);
    Storage *s = page ? g_object_get_data(G_OBJECT(page), "storage") : NULL;
    if (!s)
        return;
    gtk_widget_set_sensitive(GTK_WIDGET(button), FALSE);
    Action *a = g_new0(Action, 1);
    g_weak_ref_init(&a->page, G_OBJECT(page));
    g_weak_ref_init(&a->button, G_OBJECT(button));
    andesite_call("Storage", g_object_get_data(G_OBJECT(button), "method"),
                  g_variant_new("(s)", g_object_get_data(G_OBJECT(button), "device")), NULL, s->actions, on_done, a);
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
    Storage *s = g_object_get_data(G_OBJECT(page), "storage");
    for (guint i = 0; i < s->groups->len; i++)
        adw_preferences_page_remove(page, s->groups->pdata[i]);
    g_ptr_array_set_size(s->groups, 0);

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
            g_ptr_array_add(s->groups, group);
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
    if (!s->groups->len)
        g_ptr_array_add(s->groups, group_new(page, NULL, "No drives were found."));
}

/* Only the newest ListVolumes answer may draw the page; a slow older answer
 * could show a drive that has just been removed. */
static void on_loaded(GObject *source, GAsyncResult *result, gpointer data)
{
    Load *load = data;
    g_autoptr(GtkWidget) page = g_weak_ref_get(&load->page);
    guint serial = load->serial;
    g_weak_ref_clear(&load->page);
    g_free(load);
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    if (!page)
        return;
    Storage *s = g_object_get_data(G_OBJECT(page), "storage");
    if (!s || serial != s->serial)
        return;
    if (reply) {
        g_autoptr(GVariant) list = g_variant_get_child_value(reply, 0);
        fill(page, list);
    } else {
        g_autoptr(GVariant) none = g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE_VARDICT, NULL, 0));
        g_autofree char *text = andesite_error_text(error);
        if (text)
            g_message("%s", text);
        fill(page, none);
    }
}

static void cancel_load(Storage *s)
{
    s->serial++;
    if (s->loads) {
        g_cancellable_cancel(s->loads);
        g_clear_object(&s->loads);
    }
    s->loads = g_cancellable_new();
}

static void reload(GtkWidget *page)
{
    Storage *s = g_object_get_data(G_OBJECT(page), "storage");
    if (!s)
        return;
    cancel_load(s);
    Load *load = g_new0(Load, 1);
    g_weak_ref_init(&load->page, G_OBJECT(page));
    load->serial = s->serial;
    andesite_call("Storage", "ListVolumes", NULL, NULL, s->loads, on_loaded, load);
}

/* Hidden signals only mark the page for a fresh read when it is shown again. */
static void request_reload(GtkWidget *page)
{
    Storage *s = g_object_get_data(G_OBJECT(page), "storage");
    if (!s)
        return;
    if (!s->mapped) {
        s->dirty = TRUE;
        return;
    }
    s->dirty = FALSE;
    reload(page);
}

static void on_volume(GVariant *params, gpointer page) { request_reload(page); }

static void on_map(GtkWidget *page, gpointer data)
{
    Storage *s = g_object_get_data(G_OBJECT(page), "storage");
    if (!s || s->mapped)
        return;
    s->mapped = TRUE;
    if (!s->ever_mapped) {
        s->ever_mapped = TRUE;
        if (!s->dirty)
            return; /* the constructor already started the first read */
    }
    s->dirty = FALSE;
    reload(page);
}

static void on_unmap(GtkWidget *page, gpointer data)
{
    Storage *s = g_object_get_data(G_OBJECT(page), "storage");
    if (!s)
        return;
    s->mapped = FALSE;
    s->dirty = TRUE; /* mounts can change without a VolumeAdded/Removed signal */
    cancel_load(s);
}

GtkWidget *page_storage_new(void)
{
    AdwPreferencesPage *page = page_new();
    Storage *s = g_new0(Storage, 1);
    s->groups = g_ptr_array_new();
    s->loads = g_cancellable_new();
    s->actions = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(page), "storage", s, storage_free);
    andesite_on_signal("Storage", "VolumeAdded", page, on_volume, page);
    andesite_on_signal("Storage", "VolumeRemoved", page, on_volume, page);
    g_signal_connect(page, "map", G_CALLBACK(on_map), NULL);
    g_signal_connect(page, "unmap", G_CALLBACK(on_unmap), NULL);
    reload(GTK_WIDGET(page));
    return GTK_WIDGET(page);
}
