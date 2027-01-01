/* The settings portal on a bus of its own, and GTK 3's file. */
#include "portal.h"
#include <string.h>

static GDBusConnection *bus;

typedef struct { GMainLoop *loop; GAsyncResult *result; } Answer;

static void on_answer(GObject *o G_GNUC_UNUSED, GAsyncResult *r, gpointer data)
{
    Answer *a = data;
    a->result = g_object_ref(r);
    g_main_loop_quit(a->loop);
}

/* Caller and portal are the same process here, so the call must not block. */
static GVariant *ask(const char *method, GVariant *args, const char *type)
{
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    g_autoptr(GError) error = NULL;
    Answer a = { loop, NULL };
    g_dbus_connection_call(bus, g_dbus_connection_get_unique_name(bus), "/org/freedesktop/portal/desktop",
                           g_str_equal(method, "Get") ? "org.freedesktop.DBus.Properties" : "org.freedesktop.portal.Settings", method, args,
                           type ? G_VARIANT_TYPE(type) : NULL, G_DBUS_CALL_FLAGS_NONE, 5000, NULL, on_answer, &a);
    g_main_loop_run(loop);
    GVariant *v = g_dbus_connection_call_finish(bus, a.result, &error);
    g_object_unref(a.result);
    g_assert_true(!v || type);
    return v;
}

static void on_signal(GDBusConnection *c G_GNUC_UNUSED, const char *a G_GNUC_UNUSED, const char *b G_GNUC_UNUSED, const char *d G_GNUC_UNUSED,
                      const char *e G_GNUC_UNUSED, GVariant *args, gpointer data)
{
    const char *group;
    g_variant_get_child(args, 0, "&s", &group);
    g_string_append_printf(data, "%s ", group);
}

static void test_portal(void)
{
    g_autoptr(GSettings) s = g_settings_new("org.gnome.desktop.interface");
    g_settings_set_string(s, "color-scheme", "prefer-dark");
    portal_start(bus, s);
    g_autoptr(GVariant) one = ask("ReadOne", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"), "(v)");
    g_autoptr(GVariant) old = ask("Read", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"), "(v)");
    g_autofree char *a = g_variant_print(one, TRUE), *b = g_variant_print(old, TRUE);
    g_assert_cmpstr(a, ==, "(<uint32 1>,)");
    g_assert_cmpstr(b, ==, "(<<uint32 1>>,)");
    g_assert_null(ask("ReadOne", g_variant_new("(ss)", "org.freedesktop.appearance", "contrast-of-no-name"), NULL));
    g_assert_null(ask("ReadOne", g_variant_new("(ss)", "org.gnome.desktop.interface", "no-such-key"), NULL));
    g_autoptr(GVariant) version = ask("Get", g_variant_new("(ss)", "org.freedesktop.portal.Settings", "version"), "(v)");
    g_assert_nonnull(version);

    static const struct { const char *pattern; gboolean appearance, interface; } sets[] = {
        { "", TRUE, TRUE }, { "org.freedesktop.*", TRUE, FALSE }, { "org.gnome.desktop.interface", FALSE, TRUE }, { "org.other", FALSE, FALSE } };
    for (gsize i = 0; i < G_N_ELEMENTS(sets); i++) {
        const char *patterns[] = { sets[i].pattern, NULL };
        g_autoptr(GVariant) all = ask("ReadAll", g_variant_new("(^as)", patterns), "(a{sa{sv}})"), groups = g_variant_get_child_value(all, 0);
        g_autoptr(GVariant) x = g_variant_lookup_value(groups, "org.freedesktop.appearance", NULL), y = g_variant_lookup_value(groups, "org.gnome.desktop.interface", NULL);
        g_assert_cmpint(!!x, ==, sets[i].appearance);
        g_assert_cmpint(!!y, ==, sets[i].interface);
    }

    g_autoptr(GString) heard = g_string_new("");
    g_dbus_connection_signal_subscribe(bus, NULL, "org.freedesktop.portal.Settings", "SettingChanged", NULL, NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_signal, heard, NULL);
    g_settings_set_string(s, "color-scheme", "prefer-light");
    g_autoptr(GVariant) light = ask("ReadOne", g_variant_new("(ss)", "org.freedesktop.appearance", "color-scheme"), "(v)");
    g_autofree char *c = g_variant_print(light, TRUE);
    g_assert_cmpstr(c, ==, "(<uint32 2>,)");
    while (!strstr(heard->str, "org.gnome.desktop.interface "))
        g_main_context_iteration(NULL, TRUE);
    g_assert_cmpstr(heard->str, ==, "org.freedesktop.appearance org.gnome.desktop.interface ");
}

static void test_gtk3(void)
{
    g_autofree char *dir = g_build_filename(g_get_user_config_dir(), "gtk-3.0", NULL), *path = g_build_filename(dir, "settings.ini", NULL), *text = NULL;
    portal_write_gtk3(TRUE);
    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, "[Settings]\ngtk-application-prefer-dark-theme=true\n");
    /* What somebody wrote there stays. */
    g_assert_true(g_file_set_contents(path, "# mine\n[Settings]\ngtk-theme-name=Mine\ngtk-application-prefer-dark-theme=true\n", -1, NULL));
    portal_write_gtk3(FALSE);
    g_free(text);
    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, "# mine\n[Settings]\ngtk-theme-name=Mine\ngtk-application-prefer-dark-theme=false\n");
    g_assert_true(g_file_set_contents(path, "not a settings file", -1, NULL));
    portal_write_gtk3(TRUE);
    g_free(text);
    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    g_assert_cmpstr(text, ==, "not a settings file");
}

int main(int argc, char **argv)
{
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    g_test_init(&argc, &argv, G_TEST_OPTION_ISOLATE_DIRS, NULL);
    GSettingsSchemaSource *source = g_settings_schema_source_get_default();
    g_autoptr(GSettingsSchema) schema = source ? g_settings_schema_source_lookup(source, "org.gnome.desktop.interface", TRUE) : NULL;
    if (!schema) {
        g_print("no org.gnome.desktop.interface here\n");
        return 77;
    }
    GTestDBus *daemon = g_test_dbus_new(G_TEST_DBUS_NONE); /* ends with this process */
    g_test_dbus_up(daemon);
    bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    g_test_add_func("/portal/settings", test_portal);
    g_test_add_func("/portal/gtk3", test_gtk3);
    return g_test_run();
}
