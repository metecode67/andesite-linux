/* The Settings part of xdg-desktop-portal: dark or light, accent colour and fonts for programs that do not use
 * Andesite's settings themselves. Browsers, LibreOffice and most programs of other toolkits ask here. It lives in
 * the session, which has the settings open anyway, so it needs no process of its own. */
#include "portal.h"
#include <string.h>

#define APPEARANCE "org.freedesktop.appearance"
#define INTERFACE "org.gnome.desktop.interface"

static const char xml[] =
    "<node><interface name='org.freedesktop.portal.Settings'>"
    "<method name='ReadAll'><arg type='as' direction='in'/><arg type='a{sa{sv}}' direction='out'/></method>"
    "<method name='Read'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/></method>"
    "<method name='ReadOne'><arg type='s' direction='in'/><arg type='s' direction='in'/><arg type='v' direction='out'/></method>"
    "<signal name='SettingChanged'><arg type='s'/><arg type='s'/><arg type='v'/></signal>"
    "<property name='version' type='u' access='read'/></interface></node>";

static GDBusConnection *bus;
static GSettings *settings; /* org.gnome.desktop.interface, which the session keeps up to date */
static GSettingsSchema *schema;

static GVariant *read_appearance(const char *key)
{
    if (g_str_equal(key, "color-scheme")) {
        g_autofree char *v = g_settings_get_string(settings, "color-scheme");
        return g_variant_new_uint32(g_str_equal(v, "prefer-dark") ? 1 : g_str_equal(v, "prefer-light") ? 2 : 0);
    }
    if (g_str_equal(key, "accent-color") && g_settings_schema_has_key(schema, "accent-color")) {
        /* as libadwaita draws them */
        static const struct { const char *name; guint32 rgb; } colors[] = {
            { "blue", 0x3584e4 }, { "teal", 0x2190a4 }, { "green", 0x3a944a }, { "yellow", 0xc88800 }, { "orange", 0xed5b00 },
            { "red", 0xe62d42 }, { "pink", 0xd56199 }, { "purple", 0x9141ac }, { "slate", 0x6f8396 } };
        g_autofree char *v = g_settings_get_string(settings, "accent-color");
        for (gsize i = 0; i < G_N_ELEMENTS(colors); i++)
            if (g_str_equal(v, colors[i].name))
                return g_variant_new("(ddd)", (colors[i].rgb >> 16) / 255.0, (colors[i].rgb >> 8 & 255) / 255.0, (colors[i].rgb & 255) / 255.0);
    }
    return NULL;
}

static GVariant *read_one(const char *group, const char *key)
{
    if (g_str_equal(group, APPEARANCE))
        return read_appearance(key);
    if (g_str_equal(group, INTERFACE) && g_settings_schema_has_key(schema, key))
        return g_settings_get_value(settings, key);
    return NULL;
}

/* A program asks for names such as "org.gnome.*"; none at all means everything. */
static gboolean wanted(const char *const *patterns, const char *group)
{
    gboolean any = FALSE;
    for (; *patterns; patterns++)
        if (**patterns) {
            any = TRUE;
            gsize n = strlen(*patterns);
            if (g_str_has_suffix(*patterns, "*") ? !strncmp(*patterns, group, n - 1) : g_str_equal(*patterns, group))
                return TRUE;
        }
    return !any;
}

static GVariant *read_all(const char *const *patterns)
{
    static const char *const appearance[] = { "color-scheme", "accent-color", NULL };
    g_auto(GStrv) interface = g_settings_schema_list_keys(schema);
    const struct { const char *name; const char *const *keys; } groups[] = {
        { APPEARANCE, appearance }, { INTERFACE, (const char *const *)interface } };
    GVariantBuilder all = G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE("a{sa{sv}}"));
    for (gsize i = 0; i < G_N_ELEMENTS(groups); i++) {
        if (!wanted(patterns, groups[i].name))
            continue;
        g_variant_builder_open(&all, G_VARIANT_TYPE("{sa{sv}}"));
        g_variant_builder_add(&all, "s", groups[i].name);
        g_variant_builder_open(&all, G_VARIANT_TYPE("a{sv}"));
        for (const char *const *k = groups[i].keys; *k; k++) {
            GVariant *v = read_one(groups[i].name, *k);
            if (v)
                g_variant_builder_add(&all, "{sv}", *k, v);
        }
        g_variant_builder_close(&all);
        g_variant_builder_close(&all);
    }
    return g_variant_new("(a{sa{sv}})", &all);
}

static void on_call(GDBusConnection *c G_GNUC_UNUSED, const char *sender G_GNUC_UNUSED, const char *path G_GNUC_UNUSED,
                    const char *iface G_GNUC_UNUSED, const char *method, GVariant *args, GDBusMethodInvocation *call, gpointer data G_GNUC_UNUSED)
{
    if (g_str_equal(method, "ReadAll")) {
        g_autofree const char **patterns = NULL;
        g_variant_get(args, "(^a&s)", &patterns);
        g_dbus_method_invocation_return_value(call, read_all(patterns));
        return;
    }
    const char *group, *key;
    g_variant_get(args, "(&s&s)", &group, &key);
    GVariant *v = read_one(group, key);
    if (!v)
        g_dbus_method_invocation_return_dbus_error(call, "org.freedesktop.portal.Error.NotFound", "Requested setting not found");
    else /* the older of the two wraps the value twice, and programs rely on that */
        g_dbus_method_invocation_return_value(call, g_variant_new("(v)", g_str_equal(method, "Read") ? g_variant_new_variant(v) : v));
}

static GVariant *on_property(GDBusConnection *c G_GNUC_UNUSED, const char *sender G_GNUC_UNUSED, const char *path G_GNUC_UNUSED,
                             const char *iface G_GNUC_UNUSED, const char *name G_GNUC_UNUSED, GError **error G_GNUC_UNUSED, gpointer data G_GNUC_UNUSED)
{
    return g_variant_new_uint32(2);
}

static void tell(const char *group, const char *key)
{
    GVariant *v = read_one(group, key);
    if (v)
        g_dbus_connection_emit_signal(bus, NULL, "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Settings", "SettingChanged",
                                      g_variant_new("(ssv)", group, key, v), NULL);
}

static void on_changed(GSettings *s G_GNUC_UNUSED, const char *key, gpointer data G_GNUC_UNUSED)
{
    tell(APPEARANCE, key);
    tell(INTERFACE, key);
}

void portal_start(GDBusConnection *connection, GSettings *interface)
{
    static const GDBusInterfaceVTable table = { on_call, on_property, NULL, { NULL } };
    g_autoptr(GDBusNodeInfo) info = g_dbus_node_info_new_for_xml(xml, NULL);
    bus = connection;
    settings = interface;
    g_object_get(settings, "settings-schema", &schema, NULL);
    if (!g_dbus_connection_register_object(bus, "/org/freedesktop/portal/desktop", info->interfaces[0], &table, NULL, NULL, NULL))
        return;
    g_signal_connect(settings, "changed", G_CALLBACK(on_changed), NULL);
    /* Somebody who installs the whole portal gets that one instead. */
    g_bus_own_name_on_connection(bus, "org.freedesktop.portal.Desktop", G_BUS_NAME_OWNER_FLAGS_ALLOW_REPLACEMENT, NULL, NULL, NULL, NULL);
}

/* GTK 3 knows no portal outside of a sandbox, and has only this file for dark and light. */
void portal_write_gtk3(gboolean dark)
{
    g_autofree char *path = g_build_filename(g_get_user_config_dir(), "gtk-3.0", "settings.ini", NULL), *dir = g_path_get_dirname(path);
    g_autoptr(GKeyFile) file = g_key_file_new();
    g_autoptr(GError) error = NULL;
    if (!g_key_file_load_from_file(file, path, G_KEY_FILE_KEEP_COMMENTS, &error) && !g_error_matches(error, G_FILE_ERROR, G_FILE_ERROR_NOENT))
        return; /* not ours to repair */
    if (!error && g_key_file_get_boolean(file, "Settings", "gtk-application-prefer-dark-theme", NULL) == dark)
        return;
    g_key_file_set_boolean(file, "Settings", "gtk-application-prefer-dark-theme", dark);
    g_mkdir_with_parents(dir, 0700);
    g_key_file_save_to_file(file, path, NULL);
}
