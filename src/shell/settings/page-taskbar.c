#include "settings.h"

static void set(GObject *page, const char *name, gboolean visible) { gtk_widget_set_visible(g_object_get_data(page, name), visible); }

static void on_style(GSettings *s, const char *key, GObject *page)
{
    gboolean dock = andesite_is_dock_style();
    AdwPreferencesGroup *bar = g_object_get_data(page, "bar");
    adw_preferences_group_set_title(bar, dock ? "Dock" : "Taskbar");
    adw_preferences_group_set_description(bar, dock ? "Right click on an app in the launcher or in the dock to keep it there. Drag the icons to sort them."
                                                    : "Right click on an app in Start or on the taskbar to pin it.");
    set(page, "align", !dock);
    set(page, "size", dock);
    set(page, "magnify", dock);
}

static void on_look(GtkWidget *row, gpointer data) { andesite_open_settings("look"); }

GtkWidget *page_taskbar_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *bar = group_new(page, "Taskbar", NULL);
    g_object_set_data(G_OBJECT(page), "bar", bar);
    g_object_set_data(G_OBJECT(page), "align", row_choice(bar, "Position of the icons", NULL, "taskbar-align",
               (const char *[]){ "center", "left", NULL }, (const char *[]){ "Center", "Left", NULL }));
    g_object_set_data(G_OBJECT(page), "size", row_slider(bar, "Size", NULL, "dock-size", 32, 80, 4, NULL, NULL));
    g_object_set_data(G_OBJECT(page), "magnify", row_switch(bar, "Magnify", "Icons grow under the pointer", "dock-magnify"));
    row_switch(bar, "Hide when a window needs the space", "Move the pointer to the bottom edge to show it", "taskbar-autohide");
    row_switch(bar, "Battery percentage", NULL, "show-battery-percent");
    row_button(bar, "Desktop style", "Taskbar, or menu bar and dock", G_CALLBACK(on_look), NULL);
    g_signal_connect_object(andesite_settings(), "changed::desktop-style", G_CALLBACK(on_style), page, 0);
    on_style(NULL, NULL, G_OBJECT(page));

    AdwPreferencesGroup *clock = group_new(page, "Clock", NULL);
    row_switch(clock, "24-hour clock", NULL, "clock-24h");
    row_switch(clock, "Seconds", NULL, "clock-seconds");

    AdwPreferencesGroup *spaces = group_new(page, "Workspaces", "Super+Ctrl+Left and Right switch between them; with Shift, they take the window along.");
    row_choice(spaces, "Number of workspaces", NULL, "workspaces",
               (const char *[]){ "1", "2", "3", "4", "5", "6", "7", "8", "9", NULL },
               (const char *[]){ "1", "2", "3", "4", "5", "6", "7", "8", "9", NULL });
    return GTK_WIDGET(page);
}
