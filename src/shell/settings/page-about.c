#include "settings.h"
#include <sys/statvfs.h>

static void set_memory(gpointer row)
{
    g_autofree char *text = format_size(andesite_get_int("Host", "MemoryTotal", 0));
    row_info_set(row, text);
}

static void set_title(gpointer label)
{
    g_autofree char *name = andesite_get_string("Host", "OsName", "Andesite Linux");
    g_autofree char *version = andesite_get_string("Host", "OsVersion", "");
    g_autofree char *text = g_strdup_printf("%s %s", name, version);
    gtk_label_set_label(label, text);
}

/* AdwEntryRow delegates keyboard focus to its child GtkText. */
static gboolean name_has_focus(GtkWidget *row)
{
    return (gtk_widget_get_state_flags(row) & GTK_STATE_FLAG_FOCUS_WITHIN) != 0;
}

static void refresh_name(GtkWidget *row, gboolean force)
{
    g_autofree char *name = andesite_get_string("Host", "Hostname", "");
    g_object_set_data_full(G_OBJECT(row), "hostname", g_strdup(name), g_free);
    if (force || !name_has_focus(row))
        gtk_editable_set_text(GTK_EDITABLE(row), name);
}

static void set_name(gpointer row) { refresh_name(row, FALSE); }

static gboolean resync_name(gpointer data)
{
    GtkWidget *row = data;
    const char *name = g_object_get_data(G_OBJECT(row), "hostname");
    if (!g_object_get_data(G_OBJECT(row), "sending") && !name_has_focus(row))
        gtk_editable_set_text(GTK_EDITABLE(row), name ? name : "");
    return G_SOURCE_REMOVE;
}

static void on_name_state(GtkWidget *row, GtkStateFlags previous, gpointer data)
{
    if ((previous & GTK_STATE_FLAG_FOCUS_WITHIN) && !name_has_focus(row))
        g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, resync_name, g_object_ref(row), g_object_unref);
}

static void on_name_called(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GtkWidget) row = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GVariant) reply = andesite_call_finish(result, &error);
    g_object_set_data(G_OBJECT(row), "sending", NULL);
    if (reply)
        return;
    g_autofree char *text = andesite_error_text(error);
    if (text)
        andesite_toast(row, "%s", text);
    refresh_name(row, TRUE);
}

static void on_name(AdwEntryRow *row, gpointer data)
{
    if (g_object_get_data(G_OBJECT(row), "sending"))
        return;
    g_object_set_data(G_OBJECT(row), "sending", GINT_TO_POINTER(1));
    andesite_call("Host", "SetHostname", g_variant_new("(s)", gtk_editable_get_text(GTK_EDITABLE(row))),
                  "Rename this device", NULL, on_name_called, g_object_ref(row));
}

static void copy_facts(gpointer data)
{
    GtkButton *button = data;
    static const char *const facts[][2] = { { "OsName", "System" }, { "OsVersion", "Version" }, { "Kernel", "Kernel" },
        { "Model", "Model" }, { "Cpu", "Processor" }, { "Gpu", "Graphics" }, { "Firmware", "Firmware" } };
    g_autoptr(GString) text = g_string_new(NULL);
    for (guint i = 0; i < G_N_ELEMENTS(facts); i++) {
        g_autofree char *value = andesite_get_string("Host", facts[i][0], "Unknown");
        g_string_append_printf(text, "%s: %s\n", facts[i][1], value);
    }
    g_autofree char *memory = format_size(andesite_get_int("Host", "MemoryTotal", 0));
    g_string_append_printf(text, "Memory: %s\n", memory);
    gdk_clipboard_set_text(gtk_widget_get_clipboard(GTK_WIDGET(button)), text->str);
    andesite_toast(GTK_WIDGET(button), "Copied");
}

static void on_copy(GtkButton *button, gpointer page)
{
    andesite_when_ready("Host", button, copy_facts, button, NULL);
}

GtkWidget *page_about_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *top = group_new(page, NULL, NULL);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    GtkWidget *logo = gtk_image_new_from_icon_name("andesite-logo"), *title = gtk_label_new("");
    gtk_image_set_pixel_size(GTK_IMAGE(logo), 112);
    gtk_widget_add_css_class(title, "andesite-hero");
    gtk_box_append(GTK_BOX(box), logo);
    gtk_box_append(GTK_BOX(box), title);
    andesite_watch("Host", title, set_title, title);
    adw_preferences_group_add(top, box);

    AdwPreferencesGroup *device = group_new(page, "Device", NULL);
    GtkWidget *name = adw_entry_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(name), "Device name");
    adw_entry_row_set_show_apply_button(ADW_ENTRY_ROW(name), TRUE);
    g_signal_connect(name, "apply", G_CALLBACK(on_name), NULL);
    g_signal_connect(name, "state-flags-changed", G_CALLBACK(on_name_state), NULL);
    adw_preferences_group_add(device, name);
    andesite_watch("Host", name, set_name, name);
    row_system_info(device, "Model", "Host", "Model");
    row_system_info(device, "Processor", "Host", "Cpu");
    row_system_info(device, "Graphics", "Host", "Gpu");
    andesite_watch("Host", device, set_memory, row_info(device, "Memory", ""));

    AdwPreferencesGroup *system = group_new(page, "System", NULL);
    row_system_info(system, "Kernel", "Host", "Kernel");
    row_system_info(system, "Firmware", "Host", "Firmware");
    GtkWidget *copy = flat_button("Copy all", "Copy these details, for a bug report", FALSE);
    g_signal_connect(copy, "clicked", G_CALLBACK(on_copy), page);
    adw_preferences_group_set_header_suffix(device, copy);
    return GTK_WIDGET(page);
}
