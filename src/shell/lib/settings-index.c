/* Everything in Settings that can be found by searching, in Settings and in Start. */
#include "private.h"

static const AndesiteSettingsEntry entries[] = {
    /* The first entry of each page is the page itself. */
    { "network", "Network", "internet wifi wi-fi wlan ethernet lan connection adapter addresses", "network-wireless-symbolic" },
    { "network", "Wi-Fi", "wireless password ssid networks in range scan connect adapter", NULL },
    { "network", "IP address and DNS", "addresses ip address prefix router gateway name servers dns dhcp static manual automatic", NULL },
    { "bluetooth", "Bluetooth", "pair headphones wireless device mouse keyboard my devices near you", "bluetooth-active-symbolic" },
    { "bluetooth", "My devices", "paired connected remove device", NULL },
    { "bluetooth", "Near you", "pair nearby scan device", NULL },
    { "display", "Display", "monitor screen resolution scale brightness night light", "video-display-symbolic" },
    { "display", "Resolution and scale", "size dpi hidpi refresh rate hz zoom", NULL },
    { "display", "Brightness", "backlight dim", NULL },
    { "display", "Night light", "blue light warm sleep redshift schedule turn on every evening from to color temperature", NULL },
    { "look", "Look", "appearance theme personalization style desktop", "preferences-desktop-appearance-symbolic" },
    { "look", "Desktop style", "taskbar dock menu bar mac macos windows layout theme buttons left", NULL },
    { "look", "Dark mode", "light style colour color scheme", NULL },
    { "look", "Accent color", "colour theme", NULL },
    { "look", "Wallpaper", "background picture choose picture size fill fit center original repeat tile desktop", NULL },
    { "look", "Picture size", "wallpaper fill fit center show whole picture original size repeat tile", NULL },
    { "look", "Text size", "font larger bigger accessibility zoom", NULL },
    { "look", "Screen reader", "accessibility blind voice speech speak orca narrator", NULL },
    { "look", "Animations", "motion effects transparency transparent bars reduce", NULL },
    { "look", "Transparent bars", "transparency bars background blur", NULL },
    { "look", "Pointer size", "cursor mouse accessibility", NULL },
    { "look", "Reading and motion", "accessibility text size pointer cursor screen reader animations motion transparency", NULL },
    { "taskbar", "Taskbar and dock", "panel start menu bar pins launcher hide when a window needs the space battery percentage position of the icons", "view-app-grid-symbolic" },
    { "taskbar", "Position of the icons", "align alignment position of the icons center left taskbar", NULL },
    { "taskbar", "Size of the dock", "icons size magnify grow hide", NULL },
    { "taskbar", "Magnify", "icons grow pointer dock", NULL },
    { "taskbar", "Hide when a window needs the space", "autohide hide automatically bottom edge", NULL },
    { "taskbar", "Battery percentage", "battery percentage percent status bar", NULL },
    { "taskbar", "Clock", "24 hour seconds am pm clock", NULL },
    { "taskbar", "Number of workspaces", "workspaces number of virtual desktops count", NULL },
    { "notifications", "Notifications", "alerts messages sounds show on the lock screen", "preferences-system-notifications-symbolic" },
    { "notifications", "Do not disturb", "quiet silence mute focus", NULL },
    { "notifications", "Sounds", "sound notification system warnings alerts", NULL },
    { "notifications", "Show on the lock screen", "lock screen notifications name app", NULL },
    { "sound", "Sound", "audio volume speaker headphones output sounds of the system", "audio-volume-high-symbolic" },
    { "sound", "Microphone", "input recording", NULL },
    { "sound", "Playing now", "streams playing audio video music applications", NULL },
    { "power", "Power", "battery energy percentage", "battery-level-80-symbolic" },
    { "power", "Sleep and screen lock", "suspend idle timeout password screen off turn off the screen after lock the screen after sleep on battery after sleep when plugged in after when nobody is there", NULL },
    { "power", "Power mode", "performance saver save power balanced", NULL },
    { "power", "Power button", "shut down restart suspend sleep", NULL },
    { "input", "Mouse and keyboard", "input devices mouse touchpad keyboard", "input-keyboard-symbolic" },
    { "input", "Touchpad", "tap to click scroll natural scrolling use while typing touchpad", NULL },
    { "input", "Keyboard layouts", "keyboard layout layouts language input us german french qwerty qwertz azerty", NULL },
    { "input", "Delay before a held key repeats", "keyboard repeat delay before a held key repeats speed", NULL },
    { "input", "Repeat speed", "keyboard repeat speed rate", NULL },
    { "input", "Pointer speed", "mouse pointer speed acceleration sensitivity left handed faster when moved quickly", NULL },
    { "input", "Keyboard shortcuts", "keys bindings hotkeys", NULL },
    { "apps", "Apps", "programs installed install uninstall remove", "application-x-executable-symbolic" },
    { "apps", "Default apps", "browser open with web files text pictures music videos documents file types", NULL },
    { "updates", "Updates", "upgrade software system security check now look for updates install them automatic updates ready to install restart to finish the update", "software-update-available-symbolic" },
    { "users", "Accounts", "users people login administrator full name delete account log in automatically", "system-users-symbolic" },
    { "users", "Change password", "security login", NULL },
    { "users", "Automatic login", "automatic login sign in log in automatically", NULL },
    { "users", "Full name", "name rename account user", NULL },
    { "users", "Delete account", "remove user account", NULL },
    { "users", "Add account", "create new user account", NULL },
    { "time", "Date and time", "clock ntp set the clock from the internet set date and time manual automatic 24 hour", "preferences-system-time-symbolic" },
    { "time", "Time zone", "location region city", NULL },
    { "language", "Language", "region locale format translation language and region login screen use my keyboard layouts there too", "preferences-desktop-locale-symbolic" },
    { "storage", "Storage", "disk space drive removable drive usb volumes", "drive-harddisk-symbolic" },
    { "services", "Services", "daemons background ssh server boot start start with the system now show log", "system-run-symbolic" },
    { "about", "About", "system information version hardware model processor graphics memory kernel firmware device name hostname computer name rename", "help-about-symbolic" },
    { "about", "Device name", "hostname computer name rename", NULL },
    { NULL, NULL, NULL, NULL },
};

const AndesiteSettingsEntry *andesite_settings_index(void) { return entries; }

static gboolean has_word(char *const *have, const char *word)
{
    for (int i = 0; have[i]; i++)
        if (g_str_has_prefix(have[i], word))
            return TRUE;
    return FALSE;
}

int andesite_settings_match_score(const AndesiteSettingsEntry *entry, char *const *words)
{
    if (!words[0])
        return 0;
    g_auto(GStrv) title = g_str_tokenize_and_fold(entry->title, NULL, NULL);
    g_auto(GStrv) keywords = NULL;
    int score = 2;
    for (int i = 0; words[i]; i++) {
        if (has_word(title, words[i]))
            continue;
        if (!keywords)
            keywords = g_str_tokenize_and_fold(entry->keywords, NULL, NULL);
        if (!has_word(keywords, words[i]))
            return 0;
        score = 1;
    }
    return score;
}

gboolean andesite_settings_matches(const AndesiteSettingsEntry *entry, const char *text)
{
    g_auto(GStrv) words = g_str_tokenize_and_fold(text, NULL, NULL);
    return andesite_settings_match_score(entry, words) != 0;
}
