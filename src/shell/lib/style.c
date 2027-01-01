/* One look for every program, following org.andesite.desktop live. */
#include "private.h"

static const struct { const char *nick, *bg, *on_dark, *on_light, *fg; } accents[] = {
    /* bg: filled controls; fg: text on bg (WCAG AA >= 4.5:1); on_*: text and icons on dark and light surfaces */
    { "ember",  "#d9691f", "#f59a55", "#a94a0c", "#000000" },
    { "blue",   "#3a78c9", "#83b4ee", "#1f5da8", "#000000" },
    { "teal",   "#1f8a91", "#67c4c9", "#0d6a70", "#000000" },
    { "green",  "#4a8b3b", "#92ca83", "#33702a", "#000000" },
    { "yellow", "#a87a10", "#e6c26a", "#7d5900", "#000000" },
    { "red",    "#cf4452", "#f08a93", "#b02a39", "#ffffff" },
    { "pink",   "#c44f8c", "#ee92bd", "#a23270", "#000000" },
    { "purple", "#8659bd", "#c0a0e8", "#6d3fa6", "#ffffff" },
    { "slate",  "#62708a", "#a9b4c6", "#4a566c", "#ffffff" },
};

static GtkCssProvider *colors, *dock;
static guint scheme_timer;

static int accent_index(void)
{
    int i = g_settings_get_enum(andesite_settings(), "accent");
    return i >= 0 && i < (int)G_N_ELEMENTS(accents) ? i : 0;
}

const char *andesite_accent_hex(void) { return accents[accent_index()].bg; }
gboolean andesite_is_dock_style(void) { return g_settings_get_enum(andesite_settings(), "desktop-style") == 1; }

static void define(GString *css, gboolean vars, const char *name, const char *value)
{
    if (vars) { /* GTK 4.16 and later: libadwaita reads custom properties */
        g_autofree char *dashed = g_strdelimit(g_strdup(name), "_", '-');
        g_string_append_printf(css, ":root { --%s: %s; }\n", dashed, value);
    }
    g_string_append_printf(css, "@define-color %s %s;\n", name, value);
}

static void update_colors(void)
{
    gboolean dark = adw_style_manager_get_dark(adw_style_manager_get_default());
    gboolean vars = gtk_get_minor_version() >= 16;
    int a = accent_index();
    g_autoptr(GString) css = g_string_new(NULL);

    define(css, vars, "accent_bg_color", accents[a].bg);
    define(css, vars, "accent_fg_color", accents[a].fg);
    /* Interaction tints move the fill away from its pure black/white foreground. */
    define(css, vars, "andesite_accent_feedback_color",
           g_str_equal(accents[a].fg, "#ffffff") ? "#000000" : "#ffffff");
    define(css, vars, "accent_color", dark ? accents[a].on_dark : accents[a].on_light);
    static const char *const scheme[][5] = {
        /* name, dark, light; the same with the dock: neutral greys */
        { "window_bg_color",          "#14171c", "#f3f5f8", "#1e1e20", "#f5f5f6" }, { "window_fg_color",    "#e3e8f0", "#1b2027", "#ececee", "#1d1d1f" },
        { "view_bg_color",            "#1a1e25", "#ffffff", "#19191b", "#ffffff" }, { "view_fg_color",      "#e3e8f0", "#1b2027", "#ececee", "#1d1d1f" },
        { "headerbar_bg_color",       "#1a1e25", "#e9edf2", "#2a2a2d", "#ebebed" }, { "headerbar_fg_color", "#e3e8f0", "#1b2027", "#ececee", "#1d1d1f" },
        { "headerbar_backdrop_color", "#14171c", "#f3f5f8", "#232325", "#f5f5f6" },
        { "sidebar_bg_color",         "#1a1e25", "#e9edf2", "#28282b", "#e9e9ec" }, { "sidebar_fg_color",   "#e3e8f0", "#1b2027", "#ececee", "#1d1d1f" },
        { "sidebar_backdrop_color",   "#171b21", "#eef1f5", "#242427", "#efeff1" },
        { "card_bg_color",            "#20252d", "#ffffff", "#2b2b2e", "#ffffff" }, { "card_fg_color",      "#e3e8f0", "#1b2027", "#ececee", "#1d1d1f" },
        { "dialog_bg_color",          "#20252d", "#f8f9fb", "#2b2b2e", "#f8f8f9" }, { "dialog_fg_color",    "#e3e8f0", "#1b2027", "#ececee", "#1d1d1f" },
        { "popover_bg_color",         "#262c35", "#ffffff", "#303033", "#ffffff" }, { "popover_fg_color",   "#e3e8f0", "#1b2027", "#ececee", "#1d1d1f" },
    };
    for (gsize i = 0; i < G_N_ELEMENTS(scheme); i++)
        define(css, vars, scheme[i][0], scheme[i][(dark ? 1 : 2) + (andesite_is_dock_style() ? 2 : 0)]);
    gtk_css_provider_load_from_string(colors, css->str);
}

/* "auto" is light from 7:00 to 19:00. */
static gboolean want_dark(void)
{
    g_autofree char *scheme = g_settings_get_string(andesite_settings(), "color-scheme");
    if (g_str_equal(scheme, "auto")) {
        g_autoptr(GDateTime) now = g_date_time_new_now_local();
        int hour = now ? g_date_time_get_hour(now) : 12;
        return hour < 7 || hour >= 19;
    }
    return g_str_equal(scheme, "dark");
}

static void update_scheme(void)
{
    adw_style_manager_set_color_scheme(adw_style_manager_get_default(),
                                       want_dark() ? ADW_COLOR_SCHEME_FORCE_DARK : ADW_COLOR_SCHEME_FORCE_LIGHT);
}

/* Seconds until the next 07:00 or 19:00 change, rechecked within one minute so a
 * clock that was set or came back from suspend is followed. */
guint andesite_scheme_wait_seconds(gint hour, gint minute, gint second)
{
    gint now = hour * 3600 + minute * 60 + second;
    gint next = now < 7 * 3600 ? 7 * 3600 : now < 19 * 3600 ? 19 * 3600 : 7 * 3600 + 24 * 3600;
    return MIN((guint)(next - now), 60u);
}

static void update_scheme_timer(void);

static gboolean on_scheme_timer(gpointer data)
{
    scheme_timer = 0;
    update_scheme();
    update_scheme_timer();
    return G_SOURCE_REMOVE;
}

static void update_scheme_timer(void)
{
    g_clear_handle_id(&scheme_timer, g_source_remove);
    g_autofree char *scheme = g_settings_get_string(andesite_settings(), "color-scheme");
    if (!g_str_equal(scheme, "auto"))
        return;
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    guint wait = now ? andesite_scheme_wait_seconds(g_date_time_get_hour(now), g_date_time_get_minute(now),
                                                   g_date_time_get_second(now)) : 60;
    scheme_timer = g_timeout_add_seconds(wait, on_scheme_timer, NULL);
}

static void update_gtk(void)
{
    GtkSettings *gtk = gtk_settings_get_default();
    GSettings *s = andesite_settings();
    if (!gtk)
        return;
    g_object_set(gtk,
                 "gtk-font-name", "Inter 10.5",
                 "gtk-xft-dpi", (int)(96 * 1024 * g_settings_get_double(s, "text-scale")),
                 "gtk-enable-animations", g_settings_get_boolean(s, "animations"),
                 "gtk-cursor-theme-size", g_settings_get_int(s, "cursor-size"),
                 "gtk-decoration-layout", andesite_is_dock_style() ? "close,minimize,maximize:" : "icon:minimize,maximize,close",
                 NULL);
}

static void update_dock(void)
{
    if (andesite_is_dock_style()) gtk_css_provider_load_from_resource(dock, "/org/andesite/style/dock.css");
    else gtk_css_provider_load_from_string(dock, "");
}

static void on_setting(GSettings *s, const char *key, gpointer data)
{
    if (g_str_equal(key, "desktop-style")) {
        update_dock();
        update_colors();
        update_gtk();
    } else if (g_str_equal(key, "accent"))
        update_colors();
    else if (g_str_equal(key, "color-scheme")) {
        update_scheme();
        update_scheme_timer();
    } else if (g_str_equal(key, "text-scale") || g_str_equal(key, "animations") || g_str_equal(key, "cursor-size"))
        update_gtk();
}

void andesite_init(void)
{
    static gboolean done;
    if (done)
        return;
    done = TRUE;
    adw_init();

    GdkDisplay *display = gdk_display_get_default();
    gtk_icon_theme_add_search_path(gtk_icon_theme_get_for_display(display), ANDESITE_DATADIR "/andesite/icons");

    g_autoptr(GtkCssProvider) css = gtk_css_provider_new();
    gtk_css_provider_load_from_resource(css, "/org/andesite/style/style.css");
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 1);
    dock = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(dock), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 1);
    colors = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(colors), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION - 2);

    g_signal_connect(andesite_settings(), "changed", G_CALLBACK(on_setting), NULL);
    g_signal_connect(adw_style_manager_get_default(), "notify::dark", G_CALLBACK(update_colors), NULL);
    update_scheme();
    update_gtk();
    update_dock();
    update_colors();
    update_scheme_timer();
}
