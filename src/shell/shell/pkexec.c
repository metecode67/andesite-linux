/* pkexec: programs for other systems start themselves with it when they need the administrator.
 *
 * This one starts nothing itself and has no rights. It passes the name on to andesited, which has a
 * list of the programs that it starts so; the shell asks for the password. */
#include <gio/gdesktopappinfo.h>
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <xcb/xcb.h>

enum { CANCELLED = 126, REFUSED = 127 }; /* as from the real one */

/* A connection of its own to the compositor, which the program gets: it need not find, or be let into, the user's directory. */
static int compositor(void)
{
    const char *dir = g_getenv("XDG_RUNTIME_DIR"), *name = g_getenv("WAYLAND_DISPLAY");
    struct sockaddr_un to = { .sun_family = AF_UNIX };
    g_autofree char *path = name && *name == '/' ? g_strdup(name) : dir ? g_build_filename(dir, name ? name : "wayland-0", NULL) : NULL;
    if (!path || g_strlcpy(to.sun_path, path, sizeof to.sun_path) >= sizeof to.sun_path)
        return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd >= 0 && connect(fd, (struct sockaddr *)&to, sizeof to)) {
        close(fd);
        fd = -1;
    }
    return fd;
}

/* Some programs, like GParted before 1.7, know only X11. Xwayland lets in nobody but the user, so root is
 * added, which could come in anyway. The connection stays open for a while, because the server forgets
 * this with its last one. */
static const char *x_server(void)
{
    static const char who[] = "localuser\0root";
    const char *name = g_getenv("DISPLAY");
    xcb_connection_t *x = name && *name ? xcb_connect(name, NULL) : NULL;
    if (!x)
        return "";
    xcb_generic_error_t *error = xcb_connection_has_error(x) ? NULL
        : xcb_request_check(x, xcb_change_hosts_checked(x, XCB_HOST_MODE_INSERT, XCB_FAMILY_SERVER_INTERPRETED, sizeof who - 1, (const uint8_t *)who));
    int broken = xcb_connection_has_error(x);
    gboolean ok = !broken && !error;
    if (!ok)
        fprintf(stderr, "pkexec: X11 programs cannot be shown (connection %d, error %d)\n", broken, error ? error->error_code : 0);
    free(error);
    return ok ? name : "";
}

static gboolean start(GDBusConnection *bus, const char *name, const char *x11, GError **error)
{
    int fd = compositor();
    if (fd < 0) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "There is no desktop to open it on");
        return FALSE;
    }
    g_autoptr(GUnixFDList) fds = g_unix_fd_list_new_from_array(&fd, 1); /* and closes it */
    g_autoptr(GVariant) r = g_dbus_connection_call_with_unix_fd_list_sync(
        bus, "org.andesite.System1", "/org/andesite/System1", "org.andesite.System1.Programs", "Start", g_variant_new("(shs)", name, 0, x11), NULL,
        G_DBUS_CALL_FLAGS_NONE, -1, fds, NULL, NULL, error);
    return r != NULL;
}

/* On the live system nobody is asked for a password. */
static gboolean is_unlocked(GDBusConnection *bus)
{
    gboolean yes = FALSE;
    g_autoptr(GVariant) r = g_dbus_connection_call_sync(bus, "org.andesite.System1", "/org/andesite/System1", "org.andesite.System1.Auth", "IsUnlocked", NULL,
                                                        G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
    if (r)
        g_variant_get(r, "(b)", &yes);
    return yes;
}

static gboolean is_remote(const GError *error, const char *name)
{
    g_autofree char *remote = error ? g_dbus_error_get_remote_error(error) : NULL;
    return !g_strcmp0(remote, name);
}

/* Pressed in a window, nobody would see why nothing happens. */
static void tell(GDBusConnection *session, const char *name, const char *text)
{
    fprintf(stderr, "pkexec: %s: %s\n", name, text);
    if (!session)
        return;
    g_autofree char *title = g_strdup_printf("%s was not opened", name), *body = g_markup_escape_text(text, -1);
    g_autoptr(GVariant) r = g_dbus_connection_call_sync(
        session, "org.freedesktop.Notifications", "/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify",
        g_variant_new("(susssasa{sv}i)", "", 0, "system-lock-screen-symbolic", title, body, NULL, NULL, -1), NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, 3000, NULL, NULL);
}

int main(int argc, char **argv)
{
    int i = 1;
    for (; i < argc && argv[i][0] == '-'; i++)
        if (!strcmp(argv[i], "--user") && i + 1 < argc && strcmp(argv[++i], "root")) {
            fprintf(stderr, "pkexec: only root is possible\n");
            return REFUSED;
        }
    if (i >= argc) {
        fprintf(stderr, "usage: pkexec [--disable-internal-agent] PROGRAM\nAndesite decides which programs can be opened as the administrator.\n");
        return REFUSED;
    }
    g_autofree char *name = g_path_get_basename(argv[i]), *entry = g_strconcat(name, ".desktop", NULL), *reason = NULL;
    g_autoptr(GDesktopAppInfo) info = g_desktop_app_info_new(entry);
    const char *title = info ? g_app_info_get_display_name(G_APP_INFO(info)) : name;
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &error);
    g_autoptr(GDBusConnection) session = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    const char *x11 = bus && is_unlocked(bus) ? x_server() : "";
    if (bus && !start(bus, name, x11, &error) && is_remote(error, "org.andesite.Error.AuthRequired") && session) {
        gboolean granted = FALSE;
        g_clear_error(&error);
        reason = g_strdup_printf("Open %s as the administrator", title);
        g_autoptr(GVariant) r = g_dbus_connection_call_sync(
            session, "org.andesite.Shell1", "/org/andesite/Shell1", "org.andesite.Shell1", "Authenticate",
            g_variant_new("(ss)", g_dbus_connection_get_unique_name(bus), reason), G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, G_MAXINT, NULL, &error);
        if (r)
            g_variant_get(r, "(b)", &granted);
        if (r && !granted)
            return CANCELLED;
        if (granted) {
            x11 = x_server();
            start(bus, name, x11, &error);
        }
    }
    if (!error) {
        sleep(*x11 ? 10 : 0); /* see x_server() */
        return 0;
    }
    g_dbus_error_strip_remote_error(error);
    tell(session, title, error->message);
    return REFUSED;
}
