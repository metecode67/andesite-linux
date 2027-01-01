/* Turns org.andesite.desktop into configuration files for labwc and foot. */
#include "session.h"
#include <glib/gstdio.h>
#include <string.h>

static void put(const char *name, const char *text)
{
    g_autofree char *path = g_build_filename(session_dir(), name, NULL), *dir = g_path_get_dirname(path), *old = NULL;
    g_autoptr(GError) error = NULL;
    g_mkdir_with_parents(dir, 0700);
    if (g_file_get_contents(path, &old, NULL, NULL) && g_str_equal(old, text))
        return;
    if (!g_file_set_contents(path, text, -1, &error))
        g_warning("%s", error->message);
}

static const char *accent(void)
{
    /* The same as in lib/style.c, which needs GTK. */
    static const struct { const char *nick, *color; } accents[] = {
        { "ember", "#d9691f" }, { "blue", "#3a78c9" }, { "teal", "#1f8a91" }, { "green", "#4a8b3b" }, { "yellow", "#a87a10" },
        { "red", "#cf4452" }, { "pink", "#c44f8c" }, { "purple", "#8659bd" }, { "slate", "#62708a" } };
    g_autofree char *nick = g_settings_get_string(session_settings(), "accent");
    for (gsize i = 0; i < G_N_ELEMENTS(accents); i++)
        if (g_str_equal(nick, accents[i].nick))
            return accents[i].color;
    return accents[0].color;
}

static gboolean dock(void) { return g_settings_get_enum(session_settings(), "desktop-style") == 1; }
static const char *yes(const char *key) { return g_settings_get_boolean(session_settings(), key) ? "yes" : "no"; }

static void key(GString *s, const char *keys, const char *action) { g_string_append_printf(s, "    <keybind key=\"%s\">%s</keybind>\n", keys, action); }

static void run(GString *s, const char *keys, const char *command)
{
    g_autofree char *safe = g_markup_escape_text(command, -1);
    g_string_append_printf(s, "    <keybind key=\"%s\"><action name=\"Execute\" command=\"%s\"/></keybind>\n", keys, safe);
}

static void keyboard(GString *s, int workspaces)
{
    g_string_append_printf(s, "  <keyboard>\n    <repeatRate>%d</repeatRate>\n    <repeatDelay>%d</repeatDelay>\n    <screenReader>%s</screenReader>\n",
                           g_settings_get_int(session_settings(), "keyboard-repeat-rate"),
                           g_settings_get_int(session_settings(), "keyboard-repeat-delay"), yes("screen-reader"));
    /* The Super key alone opens Start, when it is let go without another key. */
    g_string_append(s, "    <keybind key=\"Super_L\" onRelease=\"yes\"><action name=\"Execute\" command=\"andesite-session call ToggleStart\"/></keybind>\n");
    g_string_append(s, "    <keybind key=\"Super_R\" onRelease=\"yes\"><action name=\"Execute\" command=\"andesite-session call ToggleStart\"/></keybind>\n");
    static const char *const commands[][2] = {
        { "A-F1", "andesite-session call ToggleStart" }, { "W-a", "andesite-session call ToggleQuickSettings" },
        { "W-n", "andesite-session call ToggleNotifications" }, { "W-r", "andesite-session call ShowRun" },
        { "A-F2", "andesite-session call ShowRun" }, { "W-d", "andesite-session call ShowDesktop" },
        { "W-l", "andesite-session call Lock" }, { "C-A-Delete", "andesite-session call ShowPowerMenu" },
        { "W-S-e", "andesite-session call ShowPowerMenu" }, { "Print", "andesite-session call Screenshot screen" },
        { "W-S-s", "andesite-session call Screenshot area" }, { "A-Print", "andesite-session call Screenshot window" },
        { "S-Print", "andesite-session call Screenshot area" },
        { "W-e", "andesite-session open org.andesite.Files" }, { "W-i", "andesite-session open org.andesite.Settings" },
        { "W-b", "andesite-session browser" }, { "W-t", "andesite-session open org.andesite.Terminal" },
        { "W-Return", "andesite-session open org.andesite.Terminal" }, { "C-A-t", "andesite-session open org.andesite.Terminal" },
        { "C-S-Escape", "andesite-session open org.andesite.Monitor" }, { "XF86Calculator", "andesite-session open org.andesite.Calculator" },
        { "XF86AudioRaiseVolume", "andesite-session call AdjustVolume 0.05" }, { "XF86AudioLowerVolume", "andesite-session call AdjustVolume -0.05" },
        { "XF86AudioMute", "andesite-session call AdjustVolume 0" },
        { "XF86MonBrightnessUp", "andesite-session call AdjustBrightness 0.05" }, { "XF86MonBrightnessDown", "andesite-session call AdjustBrightness -0.05" },
        { "XF86PowerOff", "andesite-session power-button" }, { "XF86Sleep", "andesite-session suspend" } };
    for (gsize i = 0; i < G_N_ELEMENTS(commands); i++)
        run(s, commands[i][0], commands[i][1]);
    /* Also on the lock screen, which is silent without it. */
    g_string_append(s, "    <keybind key=\"W-A-s\" allowWhenLocked=\"yes\"><action name=\"Execute\" command=\"andesite-session screen-reader\"/></keybind>\n");
    key(s, "A-Tab", "<action name=\"NextWindow\"/>");
    key(s, "A-S-Tab", "<action name=\"PreviousWindow\"/>");
    key(s, "W-Tab", "<action name=\"NextWindow\"/>");
    key(s, "A-F4", "<action name=\"Close\"/>");
    key(s, "W-q", "<action name=\"Close\"/>");
    key(s, "W-Up", "<action name=\"ToggleMaximize\"/>");
    key(s, "W-Down", "<action name=\"Iconify\"/>");
    key(s, "W-Left", "<action name=\"SnapToEdge\" direction=\"left\"/>");
    key(s, "W-Right", "<action name=\"SnapToEdge\" direction=\"right\"/>");
    key(s, "W-S-Up", "<action name=\"SnapToEdge\" direction=\"up\"/>");
    key(s, "W-S-Down", "<action name=\"SnapToEdge\" direction=\"down\"/>");
    key(s, "W-S-Left", "<action name=\"MoveToOutput\" direction=\"left\"/>");
    key(s, "W-S-Right", "<action name=\"MoveToOutput\" direction=\"right\"/>");
    key(s, "W-f", "<action name=\"ToggleFullscreen\"/>");
    key(s, "A-space", "<action name=\"ShowMenu\" menu=\"client-menu\" atCursor=\"no\"/>");
    key(s, "W-C-Left", "<action name=\"GoToDesktop\" to=\"left\" wrap=\"no\"/>");
    key(s, "W-C-Right", "<action name=\"GoToDesktop\" to=\"right\" wrap=\"no\"/>");
    key(s, "W-C-S-Left", "<action name=\"SendToDesktop\" to=\"left\" wrap=\"no\"/>");
    key(s, "W-C-S-Right", "<action name=\"SendToDesktop\" to=\"right\" wrap=\"no\"/>");
    if (dock()) { /* what people who come from a Mac press */
        g_auto(GStrv) layouts = g_settings_get_strv(session_settings(), "keyboard-layouts");
        const char *system = g_getenv("XKB_DEFAULT_LAYOUT");
        if (layouts[0] ? !layouts[1] : !system || !strchr(system, ',')) /* else it switches between them */
            run(s, "W-space", "andesite-session call ToggleSearch");
        run(s, "W-comma", "andesite-session open org.andesite.Settings");
        key(s, "W-w", "<action name=\"Close\"/>");
        key(s, "W-m", "<action name=\"Iconify\"/>");
        key(s, "W-h", "<action name=\"Iconify\"/>");
    }
    for (int i = 1; i <= workspaces; i++) {
        g_autofree char *go = g_strdup_printf("W-%d", i), *send = g_strdup_printf("W-S-%d", i);
        g_autofree char *a = g_strdup_printf("<action name=\"GoToDesktop\" to=\"%d\"/>", i);
        g_autofree char *b = g_strdup_printf("<action name=\"SendToDesktop\" to=\"%d\" follow=\"no\"/>", i);
        key(s, go, a);
        key(s, send, b);
    }
    g_string_append(s, "  </keyboard>\n");
}

static void rc(void)
{
    GSettings *set = session_settings();
    g_autoptr(GString) s = g_string_new("<?xml version=\"1.0\"?>\n<!-- Written by andesite-session from the settings. Changes here are lost. -->\n<labwc_config>\n");
    int workspaces = g_settings_get_int(set, "workspaces");
    double text = g_settings_get_double(set, "text-scale");
    int points = MAX((int)(10.5 * text + 0.5), 6);
    g_string_append_printf(s, "  <core>\n    <decoration>server</decoration>\n    <gap>0</gap>\n    <adaptiveSync>fullscreen</adaptiveSync>\n"
        "    <reuseOutputMode>yes</reuseOutputMode>\n  </core>\n  <placement><policy>cascade</policy></placement>\n");
    g_string_append_printf(s, "  <theme>\n    <name>Andesite-%s%s</name>\n    <cornerRadius>%d</cornerRadius>\n    <keepBorder>yes</keepBorder>\n    <dropShadows>yes</dropShadows>\n"
        "    <titlebar><layout>%s</layout><showTitle>yes</showTitle></titlebar>\n", dock() ? "dock-" : "", session_is_dark() ? "dark" : "light",
        dock() ? 12 : 10, dock() ? "close,iconify,max:" : ":iconify,max,close");
    static const char *const places[] = { "ActiveWindow", "InactiveWindow", "MenuItem", "OnScreenDisplay" };
    for (gsize i = 0; i < G_N_ELEMENTS(places); i++)
        g_string_append_printf(s, "    <font place=\"%s\"><name>Inter</name><size>%d</size><weight>%s</weight></font>\n",
                               places[i], points, i < 2 ? "semibold" : "normal");
    g_string_append(s, "  </theme>\n");
    g_string_append_printf(s, "  <desktops number=\"%d\"><popupTime>700</popupTime></desktops>\n", workspaces);
    g_string_append(s, "  <windowSwitcher preview=\"yes\" outlines=\"yes\">\n    <osd show=\"yes\" style=\"thumbnail\" thumbnailLabelFormat=\"%T\"/>\n    <fields>\n"
        "      <field content=\"desktop_entry_name\" width=\"30%\"/>\n      <field content=\"title\" width=\"70%\"/>\n    </fields>\n  </windowSwitcher>\n");
    g_string_append(s, "  <snapping>\n    <range inner=\"24\" outer=\"24\"/>\n    <overlay><enabled>yes</enabled><delay inner=\"300\" outer=\"300\"/></overlay>\n"
        "    <topMaximize>yes</topMaximize>\n    <notifyClient>always</notifyClient>\n  </snapping>\n"
        "  <resistance><screenEdgeStrength>20</screenEdgeStrength></resistance>\n");
    keyboard(s, workspaces);
    /* <default/> brings the usual title bar, border and Alt+drag bindings. */
    g_string_append(s, "  <mouse>\n    <doubleClickTime>400</doubleClickTime>\n    <default/>\n"
        "    <context name=\"Frame\">\n"
        "      <mousebind button=\"W-Left\" action=\"Press\"><action name=\"Focus\"/><action name=\"Raise\"/></mousebind>\n"
        "      <mousebind button=\"W-Left\" action=\"Drag\"><action name=\"Move\"/></mousebind>\n"
        "      <mousebind button=\"W-Right\" action=\"Press\"><action name=\"Focus\"/><action name=\"Raise\"/></mousebind>\n"
        "      <mousebind button=\"W-Right\" action=\"Drag\"><action name=\"Resize\"/></mousebind>\n"
        "    </context>\n"
        "    <context name=\"Root\"/>\n  </mouse>\n");
    char speed[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(speed, sizeof speed, "%.2f", g_settings_get_double(set, "pointer-speed"));
    const char *profile = g_settings_get_boolean(set, "pointer-acceleration") ? "adaptive" : "flat";
    g_string_append_printf(s, "  <libinput>\n"
        "    <device category=\"default\"><pointerSpeed>%s</pointerSpeed><accelProfile>%s</accelProfile><naturalScroll>%s</naturalScroll><leftHanded>%s</leftHanded></device>\n"
        "    <device category=\"touchpad\"><pointerSpeed>%s</pointerSpeed><naturalScroll>%s</naturalScroll><leftHanded>%s</leftHanded><tap>%s</tap>"
        "<tapButtonMap>lrm</tapButtonMap><disableWhileTyping>%s</disableWhileTyping><clickMethod>clickfinger</clickMethod></device>\n  </libinput>\n",
        speed, profile, yes("mouse-natural-scroll"), yes("left-handed"),
        speed, yes("touchpad-natural-scroll"), yes("left-handed"), yes("touchpad-tap"),
        g_settings_get_boolean(set, "touchpad-while-typing") ? "no" : "yes");
    g_string_append(s, "</labwc_config>\n");
    put("labwc/rc.xml", s->str);
}

static void colors(void)
{
    gboolean dark = session_is_dark();
    const char *bar = dark ? "#1a1e25" : "#e9edf2", *text = dark ? "#e3e8f0" : "#1b2027", *dim = dark ? "#7f899a" : "#7a8494";
    const char *line = dark ? "#2c333f" : "#c9d0da", *back = dark ? "#171b21" : "#eef1f5", *popover = dark ? "#262c35" : "#ffffff";
    if (dock()) { /* the same as in lib/style.c */
        bar = dark ? "#2a2a2d" : "#ebebed", text = dark ? "#ececee" : "#1d1d1f", dim = dark ? "#8a8a90" : "#85858b";
        line = dark ? "#3a3a3e" : "#cfcfd4", back = dark ? "#232325" : "#f5f5f6", popover = dark ? "#303033" : "#ffffff";
    }
    g_autofree char *css = g_strdup_printf(
        "# Written by andesite-session.\n"
        "border.width: 1\n"
        "window.titlebar.padding.width: 8\nwindow.titlebar.padding.height: 6\n"
        "window.active.border.color: %s\nwindow.inactive.border.color: %s\n"
        "window.active.title.bg.color: %s\nwindow.inactive.title.bg.color: %s\n"
        "window.active.label.text.color: %s\nwindow.inactive.label.text.color: %s\nwindow.label.text.justify: center\n"
        "window.active.button.unpressed.image.color: %s\nwindow.inactive.button.unpressed.image.color: %s\n"
        "window.button.width: %d\nwindow.button.height: %d\nwindow.button.spacing: %d\nwindow.button.hover.bg.corner-radius: 14\n"
        "window.active.shadow.size: 40\nwindow.inactive.shadow.size: 24\n"
        "window.active.shadow.color: #00000060\nwindow.inactive.shadow.color: #00000040\n"
        "menu.items.padding.x: 12\nmenu.items.padding.y: 7\nmenu.items.bg.color: %s\nmenu.items.text.color: %s\n"
        "menu.items.active.bg.color: %s\nmenu.items.active.text.color: #ffffff\nmenu.border.color: %s\nmenu.separator.color: %s\n"
        "osd.bg.color: %s\nosd.border.color: %s\nosd.border.width: 1\nosd.label.text.color: %s\n"
        "osd.window-switcher.style-thumbnail.padding: 12\nosd.window-switcher.style-thumbnail.item.width: 260\nosd.window-switcher.style-thumbnail.item.height: 190\n"
        "osd.window-switcher.style-thumbnail.item.padding: 10\nosd.window-switcher.style-thumbnail.item.active.border.width: 2\n"
        "osd.window-switcher.style-thumbnail.item.active.border.color: %s\n"
        "osd.workspace-switcher.boxes.width: 22\nosd.workspace-switcher.boxes.height: 22\n"
        "snapping.overlay.region.bg.enabled: yes\nsnapping.overlay.region.border.enabled: yes\n"
        "snapping.overlay.region.bg.color: %s50\nsnapping.overlay.edge.bg.color: %s50\n"
        "snapping.overlay.region.border.width: 2\nsnapping.overlay.region.border.color: %s\n"
        "snapping.overlay.edge.border.width: 2\nsnapping.overlay.edge.border.color: %s\n",
        line, line, bar, back, text, dim, text, dim,
        dock() ? 22 : 28, dock() ? 22 : 26, dock() ? 0 : 4, popover, text, accent(), line, line,
        popover, line, text, accent(), accent(), accent(), accent(), accent());
    put("labwc/themerc-override", css);
}

/* "de", "us(intl)" -> layout "de,us", variant ",intl". */
static void environment(void)
{
    g_auto(GStrv) layouts = g_settings_get_strv(session_settings(), "keyboard-layouts");
    g_autoptr(GString) layout = g_string_new(NULL), variant = g_string_new(NULL), out = g_string_new(NULL);
    int n = 0;
    for (char **l = layouts; *l && n < 4; l++) {
        const char *open = strchr(*l, '(');
        /* These end up in an environment file: letters, digits and a few signs only. */
        if (!**l || strspn(*l, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-()") != strlen(*l))
            continue;
        g_string_append_printf(layout, "%s%.*s", n ? "," : "", open ? (int)(open - *l) : (int)strlen(*l), *l);
        g_string_append_printf(variant, "%s%.*s", n ? "," : "", open ? (int)strcspn(open + 1, ")") : 0, open ? open + 1 : "");
        n++;
    }
    if (!n) {
        const char *l = g_getenv("XKB_DEFAULT_LAYOUT"), *v = g_getenv("XKB_DEFAULT_VARIANT");
        g_string_assign(layout, l ? l : "us");
        g_string_assign(variant, v ? v : "");
        n = strchr(layout->str, ',') ? 2 : 1;
    }
    g_string_append_printf(out, "XKB_DEFAULT_LAYOUT=%s\nXKB_DEFAULT_VARIANT=%s\nXKB_DEFAULT_OPTIONS=%s\n", layout->str, variant->str,
                           n > 1 ? "grp:win_space_toggle" : "");
    g_string_append_printf(out, "XCURSOR_THEME=Andesite\nXCURSOR_SIZE=%d\n", g_settings_get_int(session_settings(), "cursor-size"));
    put("labwc/environment", out->str);
}

void config_write_labwc(void)
{
    rc();
    colors();
    environment();
    /* The desktop's own menu is the shell's; this one is for title bars. */
    put("labwc/menu.xml", "<?xml version=\"1.0\"?>\n<openbox_menu>\n  <menu id=\"client-menu\">\n"
        "    <item label=\"Minimize\"><action name=\"Iconify\"/></item>\n    <item label=\"Maximize\"><action name=\"ToggleMaximize\"/></item>\n"
        "    <item label=\"Full screen\"><action name=\"ToggleFullscreen\"/></item>\n    <item label=\"Always on top\"><action name=\"ToggleAlwaysOnTop\"/></item>\n"
        "    <separator/>\n    <item label=\"Move to the workspace on the left\"><action name=\"SendToDesktop\" to=\"left\"/></item>\n"
        "    <item label=\"Move to the workspace on the right\"><action name=\"SendToDesktop\" to=\"right\"/></item>\n"
        "    <separator/>\n    <item label=\"Close\"><action name=\"Close\"/></item>\n  </menu>\n  <menu id=\"root-menu\"></menu>\n</openbox_menu>\n");
}

void config_write_foot(void)
{
    char size[G_ASCII_DTOSTR_BUF_SIZE];
    g_ascii_formatd(size, sizeof size, "%.1f", 11 * g_settings_get_double(session_settings(), "text-scale"));
    g_autofree char *text = g_strdup_printf(
        "# Written by andesite-session. Your own ~/.config/foot/foot.ini is used instead when it exists.\n"
        "title=Terminal\n"
        "font=JetBrains Mono:size=%s, Symbols Nerd Font:size=%s\npad=12x10 center\ndpi-aware=no\ninitial-window-size-pixels=900x560\n"
        "initial-color-theme=%s\n\n"
        "[scrollback]\nlines=10000\n\n[cursor]\nstyle=beam\nblink=yes\n\n[mouse]\nhide-when-typing=yes\n\n"
        "[colors-dark]\nforeground=d5dbe5\nbackground=14171c\ncursor=14171c %s\nselection-foreground=ffffff\nselection-background=3d4757\nurls=7aa8d8\n"
        "regular0=1c2027\nregular1=e5646e\nregular2=8fbf7f\nregular3=e6c26a\nregular4=7aa8d8\nregular5=b896d6\nregular6=74bcc0\nregular7=c6cfdd\n"
        "bright0=5a6476\nbright1=f28b93\nbright2=abd69c\nbright3=f3d68d\nbright4=9dc3ea\nbright5=cfb3e8\nbright6=97d4d7\nbright7=ffffff\n\n"
        "[colors-light]\nforeground=1b2027\nbackground=fbfcfd\ncursor=ffffff %s\nselection-foreground=1b2027\nselection-background=c9d6e6\nurls=1f5da8\n"
        "regular0=1b2027\nregular1=b02a39\nregular2=33702a\nregular3=7d5900\nregular4=1f5da8\nregular5=6d3fa6\nregular6=0d6a70\nregular7=8a94a3\n"
        "bright0=5a6476\nbright1=cf4452\nbright2=4a8b3b\nbright3=a87a10\nbright4=3a78c9\nbright5=8659bd\nbright6=1f8a91\nbright7=4a566c\n",
        size, size, session_is_dark() ? "dark" : "light", accent() + 1, accent() + 1);
    put("foot.ini", text);
}

void config_apply_displays(void)
{
    g_autoptr(GVariant) scales = g_settings_get_value(session_settings(), "display-scale");
    g_autoptr(GVariant) modes = g_settings_get_value(session_settings(), "display-mode");
    g_autoptr(GHashTable) names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    GVariantIter it;
    const char *name, *mode;
    double scale;
    g_variant_iter_init(&it, scales);
    while (g_variant_iter_next(&it, "{&sd}", &name, &scale))
        g_hash_table_add(names, g_strdup(name));
    g_variant_iter_init(&it, modes);
    while (g_variant_iter_next(&it, "{&s&s}", &name, &mode))
        g_hash_table_add(names, g_strdup(name));
    GHashTableIter h;
    gpointer key;
    g_hash_table_iter_init(&h, names);
    while (g_hash_table_iter_next(&h, &key, NULL)) {
        g_autoptr(GPtrArray) argv = g_ptr_array_new_with_free_func(g_free);
        g_ptr_array_add(argv, g_strdup("wlr-randr"));
        g_ptr_array_add(argv, g_strdup("--output"));
        g_ptr_array_add(argv, g_strdup(key));
        if (g_variant_lookup(modes, key, "&s", &mode)) {
            g_ptr_array_add(argv, g_strdup("--mode"));
            g_ptr_array_add(argv, g_strdup(mode));
        }
        if (g_variant_lookup(scales, key, "d", &scale) && scale >= 0.5 && scale <= 4) {
            char text[G_ASCII_DTOSTR_BUF_SIZE];
            g_ptr_array_add(argv, g_strdup("--scale"));
            g_ptr_array_add(argv, g_strdup(g_ascii_formatd(text, sizeof text, "%.3f", scale)));
        }
        g_ptr_array_add(argv, NULL);
        /* A display that is not connected now is no error. */
        g_autoptr(GSubprocess) p = g_subprocess_newv((const char *const *)argv->pdata, G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
    }
}
