#include "settings.h"

GtkWidget *page_taskbar_new(void)
{
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *bar = group_new(page, "Taskbar", "Right click on an app in Start or on the taskbar to pin it.");
    row_choice(bar, "Position of the icons", NULL, "taskbar-align",
               (const char *[]){ "center", "left", NULL }, (const char *[]){ "Center", "Left", NULL });
    row_switch(bar, "Hide when a window needs the space", "Move the pointer to the bottom edge to show it", "taskbar-autohide");
    row_switch(bar, "Battery percentage", NULL, "show-battery-percent");

    AdwPreferencesGroup *clock = group_new(page, "Clock", NULL);
    row_switch(clock, "24-hour clock", NULL, "clock-24h");
    row_switch(clock, "Seconds", NULL, "clock-seconds");

    AdwPreferencesGroup *spaces = group_new(page, "Workspaces", "Super+Ctrl+Left and Right switch between them; with Shift, they take the window along.");
    row_choice(spaces, "Number of workspaces", NULL, "workspaces",
               (const char *[]){ "1", "2", "3", "4", "6", "9", NULL }, (const char *[]){ "1", "2", "3", "4", "6", "9", NULL });
    return GTK_WIDGET(page);
}
