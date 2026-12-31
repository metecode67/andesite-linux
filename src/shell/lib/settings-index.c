/* Everything in Settings that can be found by searching, in Settings and in Start. */
#include "private.h"

static const AndesiteSettingsEntry entries[] = {
    /* The first entry of each page is the page itself. */
    { "network", "Network", "internet wifi wi-fi wlan ethernet lan connection", "network-wireless-symbolic" },
    { "network", "Wi-Fi", "wireless password ssid", NULL },
    { "network", "IP address and DNS", "dhcp static gateway router name server", NULL },
    { "bluetooth", "Bluetooth", "pair headphones wireless device mouse keyboard", "bluetooth-active-symbolic" },
    { "display", "Display", "monitor screen", "video-display-symbolic" },
    { "display", "Resolution and scale", "size dpi hidpi refresh rate hz zoom", NULL },
    { "display", "Brightness", "backlight dim", NULL },
    { "display", "Night light", "blue light warm sleep redshift", NULL },
    { "look", "Look", "appearance theme personalization", "preferences-desktop-appearance-symbolic" },
    { "look", "Desktop style", "taskbar dock menu bar mac macos windows layout theme buttons left", NULL },
    { "look", "Dark mode", "light style colour color scheme", NULL },
    { "look", "Accent color", "colour theme", NULL },
    { "look", "Wallpaper", "background picture desktop", NULL },
    { "look", "Text size", "font larger bigger accessibility zoom", NULL },
    { "look", "Screen reader", "accessibility blind voice speech speak orca narrator", NULL },
    { "look", "Animations", "motion effects transparency reduce", NULL },
    { "look", "Pointer size", "cursor mouse accessibility", NULL },
    { "taskbar", "Taskbar and dock", "panel start menu bar pins launcher", "view-app-grid-symbolic" },
    { "taskbar", "Size of the dock", "icons magnify hide", NULL },
    { "taskbar", "Clock", "24 hour seconds am pm", NULL },
    { "taskbar", "Workspaces", "virtual desktops", NULL },
    { "notifications", "Notifications", "alerts messages", "preferences-system-notifications-symbolic" },
    { "notifications", "Do not disturb", "quiet silence mute focus", NULL },
    { "sound", "Sound", "audio volume speaker headphones output", "audio-volume-high-symbolic" },
    { "sound", "Microphone", "input recording", NULL },
    { "power", "Power", "battery energy", "battery-level-80-symbolic" },
    { "power", "Sleep and screen lock", "suspend idle timeout password screen off", NULL },
    { "power", "Power mode", "performance saver balanced", NULL },
    { "input", "Mouse and keyboard", "input devices", "input-keyboard-symbolic" },
    { "input", "Touchpad", "tap scroll natural", NULL },
    { "input", "Keyboard layout", "language input us german french qwerty qwertz azerty", NULL },
    { "input", "Pointer speed", "mouse acceleration sensitivity left handed", NULL },
    { "input", "Keyboard shortcuts", "keys bindings hotkeys", NULL },
    { "apps", "Apps", "programs installed uninstall remove", "application-x-executable-symbolic" },
    { "apps", "Default apps", "browser open with file types", NULL },
    { "updates", "Updates", "upgrade software system security", "software-update-available-symbolic" },
    { "users", "Accounts", "users people login administrator", "system-users-symbolic" },
    { "users", "Change password", "security login", NULL },
    { "users", "Automatic login", "sign in", NULL },
    { "time", "Date and time", "clock ntp", "preferences-system-time-symbolic" },
    { "time", "Time zone", "location region city", NULL },
    { "language", "Language", "region locale format translation", "preferences-desktop-locale-symbolic" },
    { "storage", "Storage", "disk space drive usb", "drive-harddisk-symbolic" },
    { "services", "Services", "daemons background ssh server boot start", "system-run-symbolic" },
    { "about", "About", "system information version hardware", "help-about-symbolic" },
    { "about", "Device name", "hostname computer name rename", NULL },
    { NULL, NULL, NULL, NULL },
};

const AndesiteSettingsEntry *andesite_settings_index(void) { return entries; }

gboolean andesite_settings_matches(const AndesiteSettingsEntry *entry, const char *text)
{
    g_auto(GStrv) words = g_str_tokenize_and_fold(text, NULL, NULL);
    g_autofree char *all = g_strdup_printf("%s %s", entry->title, entry->keywords);
    g_auto(GStrv) have = g_str_tokenize_and_fold(all, NULL, NULL);
    if (!words[0])
        return FALSE;
    for (int i = 0; words[i]; i++) {
        gboolean found = FALSE;
        for (int j = 0; have[j] && !found; j++)
            found = g_str_has_prefix(have[j], words[i]);
        if (!found)
            return FALSE;
    }
    return TRUE;
}
