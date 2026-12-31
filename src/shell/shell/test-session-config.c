/* What andesite-session writes for the compositor and the terminal. */
#include "session.h"
#include <glib/gstdio.h>
#include <string.h>

static GSettings *settings;

GSettings *session_settings(void)
{
    if (!settings)
        settings = g_settings_new("org.andesite.desktop");
    return settings;
}

gboolean session_is_dark(void)
{
    g_autofree char *scheme = g_settings_get_string(session_settings(), "color-scheme");
    return !g_str_equal(scheme, "light");
}

const char *session_dir(void)
{
    static char *dir;
    if (!dir) {
        dir = g_build_filename(g_get_user_runtime_dir(), "andesite", NULL);
        g_mkdir_with_parents(dir, 0700);
    }
    return dir;
}

static char *read_config(const char *name)
{
    g_autofree char *path = g_build_filename(session_dir(), name, NULL), *text = NULL;
    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    return g_steal_pointer(&text);
}

static void expect(const char *text, const char *needle)
{
    if (!strstr(text, needle))
        g_error("missing from generated configuration: %s", needle);
}

int main(void)
{
    g_autofree char *tmp = g_dir_make_tmp("andesite-session-test-XXXXXX", NULL);
    g_assert_nonnull(tmp);
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    g_setenv("XDG_RUNTIME_DIR", tmp, TRUE);
    GSettings *s = session_settings();

    config_write_labwc();
    g_autofree char *rc = read_config("labwc/rc.xml");
    expect(rc, "<keybind key=\"W-C-Left\"><action name=\"GoToDesktop\" to=\"left\" wrap=\"no\"/></keybind>");
    expect(rc, "<keybind key=\"W-C-Right\"><action name=\"GoToDesktop\" to=\"right\" wrap=\"no\"/></keybind>");
    expect(rc, "<keybind key=\"W-C-S-Left\"><action name=\"SendToDesktop\" to=\"left\" wrap=\"no\"/></keybind>");
    expect(rc, "<keybind key=\"W-C-S-Right\"><action name=\"SendToDesktop\" to=\"right\" wrap=\"no\"/></keybind>");
    expect(rc, "<keybind key=\"W-4\"><action name=\"GoToDesktop\" to=\"4\"/></keybind>");
    expect(rc, "<keybind key=\"W-S-4\"><action name=\"SendToDesktop\" to=\"4\" follow=\"no\"/></keybind>");
    g_assert_null(strstr(rc, "<keybind key=\"W-space\">")); /* taskbar has no hidden search */

    g_settings_set_enum(s, "desktop-style", 1);
    g_settings_set_int(s, "workspaces", 6);
    config_write_labwc();
    g_clear_pointer(&rc, g_free);
    rc = read_config("labwc/rc.xml");
    expect(rc, "<keybind key=\"W-space\"><action name=\"Execute\" command=\"andesite-session call ToggleSearch\"/></keybind>");
    expect(rc, "<keybind key=\"W-comma\"><action name=\"Execute\" command=\"andesite-session open org.andesite.Settings\"/></keybind>");
    expect(rc, "<keybind key=\"W-6\"><action name=\"GoToDesktop\" to=\"6\"/></keybind>");
    g_assert_null(strstr(rc, "<keybind key=\"W-7\">"));

    config_write_foot();
    g_autofree char *foot = read_config("foot.ini");
    expect(foot, "cursor=14171c d9691f");

    g_autofree char *labwc = g_build_filename(session_dir(), "labwc", NULL);
    g_autofree char *foot_path = g_build_filename(session_dir(), "foot.ini", NULL);
    const char *files[] = { "rc.xml", "menu.xml", "environment", "themerc-override", NULL };
    for (int i = 0; files[i]; i++) {
        g_autofree char *p = g_build_filename(labwc, files[i], NULL);
        g_unlink(p);
    }
    g_unlink(foot_path);
    g_rmdir(labwc);
    g_rmdir(session_dir());
    g_rmdir(tmp);
    g_print("ok\n");
    return 0;
}
