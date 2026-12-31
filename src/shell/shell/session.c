/* andesite-session: starts the desktop and keeps it running.
 *
 *   andesite-session                      the whole session; ends when the user logs out
 *   andesite-session call METHOD [ARG]    a method of org.andesite.Shell1, for key bindings
 *   andesite-session open APP [URI]       start a program by its desktop ID
 *   andesite-session browser              the default web browser
 *   andesite-session terminal [ARG...]    the terminal with the desktop's colours
 *   andesite-session displays             apply the display settings (after a screen was connected)
 *   andesite-session power-button | suspend
 *   andesite-session screen-reader [on | off]   without a word, the other one
 *   andesite-session greeter PROGRAM [ARG...]   the login screen's session; ends with the program
 */
#include "session.h"
#include "portal.h"
#include <errno.h>
#include <fcntl.h>
#include <gio/gdesktopappinfo.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <pwd.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static GMainLoop *loop;
static GSettings *gnome, *gnome_windows, *applications;
static guint reconfigure_id, scheme_timer_id;
static int configured_dark = -1;
/* All of one synchronous config refresh uses the same resolved scheme. */
static int refreshing_dark = -1;

GSettings *session_settings(void)
{
    static GSettings *s;
    if (!s)
        s = g_settings_new("org.andesite.desktop");
    return s;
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

gboolean session_is_dark(void)
{
    if (refreshing_dark != -1)
        return refreshing_dark;
    g_autofree char *scheme = g_settings_get_string(session_settings(), "color-scheme");
    if (!g_str_equal(scheme, "auto"))
        return g_str_equal(scheme, "dark");
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    int hour = g_date_time_get_hour(now);
    return hour < 7 || hour >= 19;
}

/* --- Children ------------------------------------------------------------- */

typedef struct {
    const char *name;
    const char *const *argv;
    gboolean (*ready)(void);  /* what has to be there first */
    const char *key;          /* runs only while this setting is on */
    gint64 started;
    int quick_deaths, waited;
    GPid pid;
    gboolean stopping;
    guint kill_id;
} Service;

static GDBusConnection *session_bus;
static Service reader;

static gboolean gpu_cache_probe(gpointer data);

static void child_setup(gpointer data)
{
    prctl(PR_SET_PDEATHSIG, SIGTERM); /* nothing outlives the session */
    signal(SIGPIPE, SIG_DFL);
}

static gboolean service_start(gpointer data);
static Service *pulse_service; /* does not notice that PipeWire was started anew */

static gboolean pipewire_answers(void)
{
    struct sockaddr_un a = { .sun_family = AF_UNIX };
    g_snprintf(a.sun_path, sizeof a.sun_path, "%s/pipewire-0", g_get_user_runtime_dir());
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    gboolean ok = fd >= 0 && !connect(fd, (struct sockaddr *)&a, sizeof a);
    if (fd >= 0)
        close(fd);
    return ok;
}

/* The compositor gives a screen reader the keys for its commands, but only if it offers that when the reader starts. */
static gboolean reader_can_start(void)
{
    g_autoptr(GVariant) reply = g_dbus_connection_call_sync(session_bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus",
        "NameHasOwner", g_variant_new("(s)", "org.freedesktop.a11y.Manager"), G_VARIANT_TYPE("(b)"), G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL);
    gboolean has = FALSE;
    if (reply)
        g_variant_get(reply, "(b)", &has);
    return has && pipewire_answers();
}

static gboolean service_wanted(Service *s) { return !s->key || g_settings_get_boolean(session_settings(), s->key); }

static void service_exited(GPid pid, int status, gpointer data)
{
    Service *s = data;
    const char *compositor = g_getenv("LABWC_PID");
    gboolean stopped = s->stopping;
    g_spawn_close_pid(pid);
    s->pid = 0;
    s->stopping = FALSE;
    g_clear_handle_id(&s->kill_id, g_source_remove);
    if (compositor && kill(atoi(compositor), 0) && errno == ESRCH) { /* logging out */
        g_main_loop_quit(loop);
        return;
    }
    if (!service_wanted(s))
        return;
    if (stopped) { /* turned off and on again before it was gone */
        service_start(s);
        return;
    }
    if (s == &reader && WIFEXITED(status) && !WEXITSTATUS(status)) { /* the user ended it, with its own command for that */
        g_settings_set_boolean(session_settings(), s->key, FALSE);
        return;
    }
    s->quick_deaths = g_get_monotonic_time() - s->started < 10 * G_USEC_PER_SEC ? s->quick_deaths + 1 : 0;
    guint wait = s->quick_deaths < 3 ? 200 : s->quick_deaths < 8 ? 3000 : 20000;
    g_warning("%s ended (%s %d); starting it again in %u ms", s->name, WIFSIGNALED(status) ? "signal" : "status",
              WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status), wait);
    g_timeout_add(wait, service_start, s);
    if (g_str_equal(s->name, "pipewire") && pulse_service && pulse_service->pid)
        kill(pulse_service->pid, SIGTERM);
}

static gboolean service_start(gpointer data)
{
    Service *s = data;
    g_autoptr(GError) error = NULL;
    GPid pid;
    g_autofree char *found = g_find_program_in_path(s->argv[0]);
    if (!found || s->pid || !service_wanted(s))
        return G_SOURCE_REMOVE; /* not installed: sound is optional */
    if (s->ready && !s->ready() && s->waited++ < 300) {
        g_timeout_add(100, service_start, s);
        return G_SOURCE_REMOVE;
    }
    s->waited = 0;
    s->started = g_get_monotonic_time();
    if (!g_spawn_async(NULL, (char **)s->argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD, child_setup, NULL, &pid, &error)) {
        g_warning("%s: %s", s->name, error->message);
        return G_SOURCE_REMOVE;
    }
    s->pid = pid;
    g_child_watch_add(pid, service_exited, s);
    return G_SOURCE_REMOVE;
}

static gboolean service_kill(gpointer data)
{
    Service *s = data;
    s->kill_id = 0;
    kill(s->pid, SIGKILL);
    return G_SOURCE_REMOVE;
}

static void service_stop(Service *s)
{
    if (!s->pid || s->stopping)
        return;
    s->stopping = TRUE;
    s->kill_id = g_timeout_add_seconds(5, service_kill, s); /* it says goodbye first, unless it hangs */
    kill(s->pid, SIGTERM);
}

static const char *const pipewire[] = { "pipewire", NULL }, *const wireplumber[] = { "wireplumber", NULL },
    *const pulse[] = { "pipewire-pulse", NULL }, *const shell[] = { "andesite-shell", NULL }, *const orca[] = { "orca", "--replace", NULL };
static Service reader = { "orca", orca, reader_can_start, "screen-reader" };

static void on_reader(void)
{
    if (service_wanted(&reader))
        service_start(&reader);
    else
        service_stop(&reader);
}

/* --- Programs that start with the session ---------------------------------- */

static void autostart(void)
{
    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_autoptr(GPtrArray) dirs = g_ptr_array_new_with_free_func(g_free);
    g_ptr_array_add(dirs, g_build_filename(g_get_user_config_dir(), "autostart", NULL));
    for (const char *const *d = g_get_system_config_dirs(); *d; d++)
        g_ptr_array_add(dirs, g_build_filename(*d, "autostart", NULL));
    for (guint i = 0; i < dirs->len; i++) {
        g_autoptr(GDir) dir = g_dir_open(dirs->pdata[i], 0, NULL);
        const char *name;
        while (dir && (name = g_dir_read_name(dir))) {
            /* A file in the home directory replaces the system's one of the same name. */
            if (!g_str_has_suffix(name, ".desktop") || !g_hash_table_add(seen, g_strdup(name)))
                continue;
            g_autofree char *path = g_build_filename(dirs->pdata[i], name, NULL);
            g_autoptr(GDesktopAppInfo) app = g_desktop_app_info_new_from_filename(path); /* checks TryExec */
            g_autoptr(GError) error = NULL;
            if (!app || g_desktop_app_info_get_is_hidden(app) || !g_desktop_app_info_get_show_in(app, "Andesite"))
                continue;
            if (!g_app_info_launch(G_APP_INFO(app), NULL, NULL, &error))
                g_warning("%s: %s", name, error->message);
        }
    }
}

static void on_shell(GDBusConnection *bus, const char *name, const char *owner, gpointer data)
{
    static gboolean once;
    if (!once)
        autostart();
    once = TRUE;
}

/* --- Settings that other programs read elsewhere ---------------------------- */

static void mirror(void)
{
    /* Web pages, among others, are only described while this is on. */
    if (applications)
        g_settings_set_boolean(applications, "screen-reader-enabled", g_settings_get_boolean(session_settings(), "screen-reader"));
    if (!gnome)
        return;
    static const struct { const char *nick, *gnome; } accents[] = {
        { "ember", "orange" }, { "blue", "blue" }, { "teal", "teal" }, { "green", "green" }, { "yellow", "yellow" },
        { "red", "red" }, { "pink", "pink" }, { "purple", "purple" }, { "slate", "slate" } };
    GSettings *s = session_settings();
    g_autoptr(GSettingsSchema) schema = NULL;
    g_object_get(gnome, "settings-schema", &schema, NULL);
    g_settings_set_string(gnome, "color-scheme", session_is_dark() ? "prefer-dark" : "prefer-light");
    portal_write_gtk3(session_is_dark());
    g_settings_set_double(gnome, "text-scaling-factor", g_settings_get_double(s, "text-scale"));
    g_settings_set_boolean(gnome, "enable-animations", g_settings_get_boolean(s, "animations"));
    g_settings_set_string(gnome, "cursor-theme", "Andesite");
    g_settings_set_int(gnome, "cursor-size", g_settings_get_int(s, "cursor-size"));
    g_settings_set_string(gnome, "font-name", "Inter 10.5");
    g_settings_set_string(gnome, "monospace-font-name", "JetBrains Mono 11");
    if (gnome_windows)
        g_settings_set_string(gnome_windows, "button-layout",
                              g_settings_get_enum(s, "desktop-style") == 1 ? "close,minimize,maximize:" : "icon:minimize,maximize,close");
    if (g_settings_schema_has_key(schema, "accent-color")) {
        g_autofree char *nick = g_settings_get_string(s, "accent");
        for (gsize i = 0; i < G_N_ELEMENTS(accents); i++)
            if (g_str_equal(nick, accents[i].nick))
                g_settings_set_string(gnome, "accent-color", accents[i].gnome);
    }
}

/* Terminals that are open change colour on a signal. */
static void tell_terminals(void)
{
    g_autoptr(GDir) proc = g_dir_open("/proc", 0, NULL);
    const char *name;
    while (proc && (name = g_dir_read_name(proc))) {
        g_autofree char *path = g_build_filename("/proc", name, NULL), *comm = g_build_filename(path, "comm", NULL), *text = NULL;
        GStatBuf st;
        if (g_ascii_isdigit(*name) && g_stat(path, &st) == 0 && st.st_uid == getuid() &&
            g_file_get_contents(comm, &text, NULL, NULL) && g_str_equal(g_strchomp(text), "foot"))
            kill(atoi(name), session_is_dark() ? SIGUSR1 : SIGUSR2);
    }
}

static gboolean reconfigure(gpointer data)
{
    reconfigure_id = 0;
    gboolean dark = session_is_dark();
    refreshing_dark = dark;
    config_write_labwc();
    config_write_foot();
    mirror();
    if (configured_dark != -1 && configured_dark != dark)
        tell_terminals();
    if (configured_dark != -1) {
        g_autoptr(GSubprocess) p = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL, "labwc", "--reconfigure", NULL);
    }
    configured_dark = dark;
    refreshing_dark = -1;
    return G_SOURCE_REMOVE;
}

/* Only the automatic scheme is time-dependent. Keep the minute check in
 * automatic mode so local clock changes and resume are reflected as before. */
static gboolean on_scheme_tick(gpointer data)
{
    /* A queued settings refresh also applies the current automatic scheme. */
    if (!reconfigure_id && configured_dark != session_is_dark())
        reconfigure(NULL);
    return G_SOURCE_CONTINUE;
}

static void update_scheme_timer(void)
{
    g_clear_handle_id(&scheme_timer_id, g_source_remove);
    g_autofree char *scheme = g_settings_get_string(session_settings(), "color-scheme");
    if (g_str_equal(scheme, "auto"))
        scheme_timer_id = g_timeout_add_seconds(60, on_scheme_tick, NULL);
}

static void on_setting(GSettings *s, const char *key, gpointer data)
{
    static const char *const relevant[] = { "desktop-style", "color-scheme", "accent", "text-scale", "cursor-size", "animations", "workspaces", "keyboard-",
        "pointer-", "mouse-", "touchpad-", "left-handed", "screen-reader" };
    if (g_str_has_prefix(key, "display-")) {
        config_apply_displays();
        return;
    }
    if (g_str_equal(key, "screen-reader"))
        on_reader();
    if (g_str_equal(key, "color-scheme"))
        update_scheme_timer();
    for (gsize i = 0; i < G_N_ELEMENTS(relevant); i++)
        if (g_str_has_prefix(key, relevant[i]) && !reconfigure_id)
            reconfigure_id = g_timeout_add(120, reconfigure, NULL); /* a slider sends many */
}

static gboolean on_term(gpointer data)
{
    g_main_loop_quit(loop);
    return G_SOURCE_REMOVE;
}

static GSettings *settings_if_installed(const char *id)
{
    g_autoptr(GSettingsSchema) schema = g_settings_schema_source_lookup(g_settings_schema_source_get_default(), id, TRUE);
    return schema ? g_settings_new_full(schema, NULL, NULL) : NULL;
}

/* Programs that the bus starts need to know about the compositor. */
static gboolean open_bus(void)
{
    static const char *const names[] = { "WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP", "XDG_SESSION_TYPE", "XDG_RUNTIME_DIR", "DISPLAY",
        "GSETTINGS_BACKEND", "XCURSOR_THEME", "XCURSOR_SIZE", "PATH", "LANG", "WLR_RENDERER", "WLR_NO_HARDWARE_CURSORS", "GSK_RENDERER",
        "LIBGL_ALWAYS_SOFTWARE" };
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
    if (!bus) {
        g_printerr("andesite-session: %s\n", error->message);
        return FALSE;
    }
    g_auto(GVariantBuilder) env = G_VARIANT_BUILDER_INIT(G_VARIANT_TYPE("a{ss}"));
    for (gsize i = 0; i < G_N_ELEMENTS(names); i++)
        if (g_getenv(names[i]))
            g_variant_builder_add(&env, "{ss}", names[i], g_getenv(names[i]));
    g_dbus_connection_call(bus, "org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "UpdateActivationEnvironment",
                           g_variant_new("(a{ss})", &env), NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
    session_bus = g_steal_pointer(&bus);
    loop = g_main_loop_new(NULL, FALSE);
    applications = settings_if_installed("org.gnome.desktop.a11y.applications");
    return TRUE;
}

/* Inside the compositor. */
static int inside(void)
{
    if (!open_bus())
        return 1;
    gnome = settings_if_installed("org.gnome.desktop.interface");
    gnome_windows = settings_if_installed("org.gnome.desktop.wm.preferences");
    reconfigure(NULL);
    if (gnome)
        portal_start(session_bus, gnome);
    config_apply_displays();
    g_signal_connect(session_settings(), "changed", G_CALLBACK(on_setting), NULL);
    update_scheme_timer();

    static Service services[] = { { "pipewire", pipewire }, { "wireplumber", wireplumber, pipewire_answers },
        { "pipewire-pulse", pulse, pipewire_answers }, { "andesite-shell", shell } };
    for (gsize i = 0; i < G_N_ELEMENTS(services); i++)
        service_start(&services[i]);
    pulse_service = &services[2];
    service_start(&reader);
    g_bus_watch_name_on_connection(session_bus, "org.andesite.Shell1", G_BUS_NAME_WATCHER_FLAGS_NONE, on_shell, NULL, NULL, NULL);
    g_unix_signal_add(SIGTERM, on_term, NULL);
    g_unix_signal_add(SIGINT, on_term, NULL);
    g_main_loop_run(loop);
    g_clear_handle_id(&scheme_timer_id, g_source_remove);
    g_clear_handle_id(&reconfigure_id, g_source_remove);
    return 0;
}

/* --- The login screen ------------------------------------------------------- */

static int greeter_status;

static void program_exited(GPid pid, int status, gpointer data)
{
    greeter_status = WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    g_main_loop_quit(loop);
}

/* Sound is only for the screen reader, which keeps it for as long as the login screen lives. */
static void on_greeter_reader(void)
{
    static Service services[] = { { "pipewire", pipewire, NULL, "screen-reader" }, { "wireplumber", wireplumber, pipewire_answers, "screen-reader" },
        { "pipewire-pulse", pulse, pipewire_answers, "screen-reader" } }; /* this one has a silent output for computers without any; speech would hang */
    for (gsize i = 0; service_wanted(&reader) && i < G_N_ELEMENTS(services); i++)
        service_start(&services[i]);
    mirror();
    on_reader();
}

static int greeter(char **argv)
{
    g_autoptr(GError) error = NULL;
    GPid pid;
    if (!open_bus())
        return 1;
    g_signal_connect(session_settings(), "changed::screen-reader", G_CALLBACK(on_greeter_reader), NULL);
    on_greeter_reader();
    if (!g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_DO_NOT_REAP_CHILD | G_SPAWN_CHILD_INHERITS_STDIN,
                       child_setup, NULL, &pid, &error)) {
        g_printerr("andesite-session: %s\n", error->message);
        return 1;
    }
    g_child_watch_add(pid, program_exited, NULL);
    g_unix_signal_add(SIGTERM, on_term, NULL);
    g_unix_signal_add(SIGINT, on_term, NULL);
    /* The login screen is drawn; leave the session its answer for the GPU probe. */
    g_timeout_add_seconds(1, gpu_cache_probe, NULL);
    g_main_loop_run(loop);
    return greeter_status;
}

/* --- The outer process ----------------------------------------------------- */

static gboolean gpu_probe(void)
{
    static const char *const probe[] = { "/usr/lib/andesite/gpu-check", NULL };
    int status = 1;
    return g_spawn_sync(NULL, (char **)probe, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                        NULL, NULL, NULL, NULL, &status, NULL) && status == 0;
}

/* Virtual cards have unreliable cursor planes. */
static void graphics_cursors(void)
{
    static const char *const virtual[] = { "simple-framebuffer", "simpledrm", "bochs-drm", "bochs", "cirrus", "cirrus-qemu", "qxl",
        "virtio_gpu", "virtio-pci", "vmwgfx", "hyperv_drm", "vboxvideo", NULL };
    g_autoptr(GDir) drm = g_dir_open("/sys/class/drm", 0, NULL);
    const char *name;
    while (drm && (name = g_dir_read_name(drm))) {
        g_autofree char *link = g_build_filename("/sys/class/drm", name, "device/driver", NULL), *driver = g_file_read_link(link, NULL);
        g_autofree char *base = driver ? g_path_get_basename(driver) : NULL;
        if (base && g_strv_contains(virtual, base))
            g_setenv("WLR_NO_HARDWARE_CURSORS", "1", FALSE);
    }
}

static void graphics_renderer(gboolean render)
{
    if (!render) {
        g_setenv("WLR_RENDERER", "pixman", FALSE);
        g_setenv("GSK_RENDERER", "cairo", FALSE);
        g_setenv("LIBGL_ALWAYS_SOFTWARE", "1", FALSE);
    }
}

/* The greeting screen and the session have separate environments, so the login screen leaves the answer of its
 * GPU probe in the shared lock directory. Only a file of the greeter user, from this boot and for these graphics
 * programs and devices, is believed. The probe is a program of its own, so a crash in a driver is an answer too. */
#ifndef GPU_CACHE
#define GPU_CACHE "/run/lock/andesite-gpu-probe"
#endif
#define GPU_ANSWER_FILE "gpu-probe"

static gboolean greeter_uid(uid_t *uid)
{
    static gboolean tried, found;
    static uid_t value;
    if (!tried) {
        tried = TRUE;
        struct passwd *p = getpwnam("greeter");
        if (p) {
            value = p->pw_uid;
            found = TRUE;
        }
    }
    if (found && uid)
        *uid = value;
    return found;
}

static int by_name(gconstpointer a, gconstpointer b) { return g_strcmp0(*(char *const *)a, *(char *const *)b); }

static char *gpu_probe_key(void)
{
    g_autofree char *boot = NULL;
    if (!g_file_get_contents("/proc/sys/kernel/random/boot_id", &boot, NULL, NULL))
        return NULL;
    g_strchomp(boot);
    g_autoptr(GString) s = g_string_new(boot);
    static const char *const files[] = { "/usr/lib/andesite/gpu-check", "/usr/lib/libEGL.so.1", "/usr/lib/libgbm.so.1" };
    for (gsize i = 0; i < G_N_ELEMENTS(files); i++) {
        GStatBuf st;
        if (!g_stat(files[i], &st))
            g_string_append_printf(s, "|%s:%" G_GINT64_FORMAT ":%" G_GINT64_FORMAT, files[i], (gint64)st.st_mtime,
                                   (gint64)st.st_size);
    }
    g_autoptr(GDir) dri = g_dir_open("/dev/dri", 0, NULL);
    g_autoptr(GPtrArray) nodes = g_ptr_array_new_with_free_func(g_free);
    const char *name;
    while (dri && (name = g_dir_read_name(dri)))
        if (g_str_has_prefix(name, "renderD"))
            g_ptr_array_add(nodes, g_strdup(name));
    g_ptr_array_sort(nodes, by_name);
    for (guint i = 0; i < nodes->len; i++) {
        const char *node = nodes->pdata[i];
        g_autofree char *link = g_strdup_printf("/sys/class/drm/%s/device/driver", node), *driver = g_file_read_link(link, NULL);
        g_string_append_printf(s, "|%s:%s", node, driver ? driver : "");
    }
    return g_compute_checksum_for_string(G_CHECKSUM_SHA256, s->str, -1);
}

static gboolean gpu_cache_read(gboolean *render)
{
    uid_t uid;
    if (!greeter_uid(&uid))
        return FALSE;
    g_autofree char *key = gpu_probe_key();
    if (!key)
        return FALSE;
    int fd = open(GPU_CACHE, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        return FALSE;
    GStatBuf st;
    char buf[256];
    ssize_t n = 0;
    gboolean ok = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_uid == uid && !(st.st_mode & 0022);
    if (ok)
        n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (!ok || n <= 0)
        return FALSE;
    buf[n] = 0;
    g_autofree char *prefix = g_strdup_printf("%s ", key);
    gsize len = strlen(prefix);
    if (!g_str_has_prefix(buf, prefix) || (buf[len] != '0' && buf[len] != '1') || (buf[len + 1] != '\n' && buf[len + 1] != 0))
        return FALSE;
    if (render)
        *render = buf[len] == '1';
    return TRUE;
}

static gboolean gpu_probe_child(void)
{
    pid_t probe = fork();
    int status = 1;
    if (probe == 0) {
        int fd = open("/dev/null", O_RDWR);
        if (fd >= 0) {
            dup2(fd, 0);
            dup2(fd, 1);
            dup2(fd, 2);
            if (fd > 2)
                close(fd);
        }
        execl("/usr/lib/andesite/gpu-check", "gpu-check", (char *)NULL);
        _exit(1);
    }
    if (probe > 0)
        while (waitpid(probe, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* Runs the probe detached from the login screen and leaves the answer for the session. */
static gboolean gpu_cache_probe_start(void)
{
    uid_t uid;
    gboolean render;
    if (!greeter_uid(&uid) || geteuid() != uid || gpu_cache_read(&render))
        return TRUE;
    g_autofree char *key = gpu_probe_key();
    if (!key)
        return FALSE;
    g_autofree char *tmp = g_strconcat(GPU_CACHE, ".XXXXXX", NULL);
    int fd = g_mkstemp(tmp);
    if (fd < 0)
        return FALSE;
    char line[256];
    int len = g_snprintf(line, sizeof line, "%s 0\n", key);
    if (fchmod(fd, 0644)) {
        close(fd);
        g_unlink(tmp);
        return FALSE;
    }
    pid_t a = fork();
    if (a < 0) {
        close(fd);
        g_unlink(tmp);
        return FALSE;
    }
    if (a == 0) {
        pid_t b = fork();
        if (b < 0)
            _exit(1);
        if (b > 0)
            _exit(0);
        /* Detached from the screen and the bus. Use only system calls here, after a fork of GLib. */
        line[len - 2] = gpu_probe_child() ? '1' : '0';
        gboolean ok = write(fd, line, (size_t)len) == (ssize_t)len;
        if (close(fd))
            ok = FALSE;
        if (!ok || rename(tmp, GPU_CACHE))
            unlink(tmp);
        _exit(0);
    }
    int status;
    while (waitpid(a, &status, 0) < 0 && errno == EINTR) {}
    close(fd);
    if (!WIFEXITED(status) || WEXITSTATUS(status)) {
        g_unlink(tmp);
        return FALSE;
    }
    return TRUE;
}

static gboolean gpu_cache_probe(gpointer data)
{
    gpu_cache_probe_start();
    return G_SOURCE_REMOVE;
}

/* Gives the session the login screen's answer when there is one; otherwise it probes for itself. */
static void gpu_cache_load(void)
{
    g_autofree char *path = g_build_filename(session_dir(), GPU_ANSWER_FILE, NULL);
    gboolean render;
    if (gpu_cache_read(&render))
        g_file_set_contents(path, render ? "1" : "0", 1, NULL);
    else
        g_unlink(path);
}

static gboolean gpu_probe_wait(void)
{
    g_autofree char *path = g_build_filename(session_dir(), GPU_ANSWER_FILE, NULL), *answer = NULL;
    gboolean have = g_file_get_contents(path, &answer, NULL, NULL);
    g_unlink(path);
    if (!have || !answer || (strcmp(answer, "0") && strcmp(answer, "1")))
        return gpu_probe();
    return answer[0] == '1';
}

static int outer(char **argv)
{
    if (g_getenv("WAYLAND_DISPLAY")) {
        g_printerr("andesite-session: a desktop is already running here\n");
        return 1;
    }
    if (!g_getenv("XDG_RUNTIME_DIR")) {
        g_autofree char *dir = g_strdup_printf("/run/user/%u", getuid());
        g_setenv("XDG_RUNTIME_DIR", dir, TRUE);
        g_mkdir_with_parents(dir, 0700);
    }
    GStatBuf st;
    if (g_stat(g_getenv("XDG_RUNTIME_DIR"), &st) || st.st_uid != getuid()) {
        g_printerr("andesite-session: %s is missing or belongs to somebody else\n", g_getenv("XDG_RUNTIME_DIR"));
        return 1;
    }
    if (!g_getenv("ANDESITE_SESSION")) {
        /* Everything below, and the whole session, gets a D-Bus of its own and a log. */
        g_autofree char *state = g_build_filename(g_get_user_state_dir(), "andesite", NULL);
        g_autofree char *log = g_build_filename(state, "session.log", NULL), *old = g_strconcat(log, ".old", NULL);
        g_mkdir_with_parents(state, 0700);
        g_rename(log, old);
        g_setenv("ANDESITE_SESSION", "1", TRUE);
        g_setenv("GSETTINGS_BACKEND", "keyfile", FALSE);
        g_setenv("XDG_SESSION_TYPE", "wayland", TRUE);
        g_setenv("XDG_CURRENT_DESKTOP", "Andesite", TRUE);
        g_setenv("XCURSOR_THEME", "Andesite", FALSE);
        /* Wayland first. Programs from elsewhere that can only do X11 get Xwayland: labwc listens for
         * them, and starts it for the first one. It need not be installed yet when the session starts. */
        g_setenv("GDK_BACKEND", "wayland,x11", FALSE);
        g_setenv("QT_QPA_PLATFORM", "wayland;xcb", FALSE);
        g_setenv("SDL_VIDEODRIVER", "wayland,x11", FALSE);
        g_setenv("ELECTRON_OZONE_PLATFORM_HINT", "auto", FALSE);
        g_setenv("WLR_XWAYLAND", "/usr/bin/Xwayland", FALSE);
        /* Qt's programs take colours, fonts and file dialogs from GTK. Programs made with libadwaita read the
         * settings themselves, which takes less time than asking the session's portal. */
        g_setenv("QT_QPA_PLATFORMTHEME", "gtk3", FALSE);
        g_setenv("ADW_DISABLE_PORTAL", "1", FALSE);
        g_setenv("MOZ_ENABLE_WAYLAND", "1", FALSE);
        gpu_cache_load();
        int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
        if (fd >= 0 && !g_getenv("ANDESITE_SESSION_STDERR")) {
            dup2(fd, 1);
            dup2(fd, 2);
        }
        execlp("dbus-run-session", "dbus-run-session", "--", argv[0], NULL);
        g_printerr("andesite-session: dbus-run-session: %s\n", g_strerror(errno));
        return 1;
    }
    config_write_labwc();
    config_write_foot();
    g_autofree char *dir = g_build_filename(session_dir(), "labwc", NULL);
    /* labwc reads the keyboard layout from its environment file only on reconfigure. */
    g_autofree char *file = g_build_filename(dir, "environment", NULL), *text = NULL;
    if (g_file_get_contents(file, &text, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
        for (char **l = lines; *l; l++) {
            char *eq = strchr(*l, '=');
            if (eq) {
                *eq = 0;
                g_setenv(*l, eq + 1, TRUE);
            }
        }
    }
    graphics_cursors();
    graphics_renderer(gpu_probe_wait());
    g_autofree char *self = g_find_program_in_path(argv[0]), *quoted = g_shell_quote(self ? self : argv[0]);
    g_autofree char *command = g_strconcat(quoted, " inside", NULL);
    const char *const labwc[] = { "labwc", "-C", dir, "-s", command, NULL };
    g_autoptr(GError) error = NULL;
    int status = 0;
    if (!g_spawn_sync(NULL, (char **)labwc, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_CHILD_INHERITS_STDIN, child_setup, NULL, NULL, NULL, &status, &error)) {
        g_printerr("andesite-session: labwc: %s\n", error->message);
        return 1;
    }
    g_autofree char *marker = g_build_filename(g_get_user_runtime_dir(), "andesite-locked", NULL);
    g_unlink(marker);
    /* andesited looks at this directory to know whether a session handles the power button. */
    static const char *const files[] = { "rc.xml", "menu.xml", "environment", "themerc-override" };
    for (gsize i = 0; i < G_N_ELEMENTS(files); i++) {
        g_autofree char *path = g_build_filename(dir, files[i], NULL);
        g_unlink(path);
    }
    g_rmdir(dir);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

/* --- Small commands -------------------------------------------------------- */

static int call(int argc, char **argv)
{
    static const struct { const char *method, *type; } methods[] = {
        { "ToggleStart", NULL }, { "ToggleSearch", NULL }, { "ToggleQuickSettings", NULL }, { "ToggleNotifications", NULL }, { "ShowRun", NULL }, { "ShowPowerMenu", NULL },
        { "ShowDesktop", NULL }, { "Lock", NULL }, { "LogOut", NULL }, { "Screenshot", "s" }, { "AdjustVolume", "d" }, { "AdjustBrightness", "d" } };
    for (gsize i = 0; argc > 0 && i < G_N_ELEMENTS(methods); i++) {
        if (!g_str_equal(argv[0], methods[i].method))
            continue;
        if (argc != (methods[i].type ? 2 : 1))
            break;
        g_autoptr(GError) error = NULL;
        g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, &error);
        GVariant *params = !methods[i].type ? NULL : *methods[i].type == 's' ? g_variant_new("(s)", argv[1]) : g_variant_new("(d)", g_ascii_strtod(argv[1], NULL));
        g_autoptr(GVariant) reply = bus ? g_dbus_connection_call_sync(bus, "org.andesite.Shell1", "/org/andesite/Shell1", "org.andesite.Shell1",
            argv[0], params, NULL, G_DBUS_CALL_FLAGS_NO_AUTO_START, G_MAXINT, NULL, &error) : NULL;
        if (!reply) {
            g_printerr("andesite-session: %s\n", error->message);
            return 1;
        }
        return 0;
    }
    g_printerr("usage: andesite-session call METHOD [ARGUMENT]\nMethods:");
    for (gsize i = 0; i < G_N_ELEMENTS(methods); i++)
        g_printerr(" %s", methods[i].method);
    g_printerr("\n");
    return 2;
}

static int open_app(int argc, char **argv)
{
    if (argc < 1 || argc > 2) {
        g_printerr("usage: andesite-session open APP [URI]\n");
        return 2;
    }
    g_autofree char *id = g_str_has_suffix(argv[0], ".desktop") ? g_strdup(argv[0]) : g_strconcat(argv[0], ".desktop", NULL);
    g_autoptr(GDesktopAppInfo) app = g_desktop_app_info_new(id);
    g_autoptr(GError) error = NULL;
    g_autoptr(GList) uris = argc > 1 ? g_list_append(NULL, argv[1]) : NULL;
    if (!app || !g_app_info_launch_uris(G_APP_INFO(app), uris, NULL, &error)) {
        g_printerr("andesite-session: %s: %s\n", id, app ? error->message : "not installed");
        return 1;
    }
    return 0;
}

static int terminal(int argc, char **argv)
{
    g_autofree char *own = g_build_filename(g_get_user_config_dir(), "foot", "foot.ini", NULL);
    g_autofree char *ours = g_build_filename(session_dir(), "foot.ini", NULL), *config = g_strconcat("--config=", ours, NULL);
    g_autoptr(GPtrArray) a = g_ptr_array_new();
    g_ptr_array_add(a, "foot");
    g_ptr_array_add(a, "--app-id=org.andesite.Terminal");
    if (!g_file_test(own, G_FILE_TEST_EXISTS) && g_file_test(ours, G_FILE_TEST_EXISTS))
        g_ptr_array_add(a, config);
    for (int i = 0; i < argc; i++)
        g_ptr_array_add(a, argv[i]);
    g_ptr_array_add(a, NULL);
    execvp("foot", (char **)a->pdata);
    g_printerr("andesite-session: foot: %s\n", g_strerror(errno));
    return 1;
}

static int system_power(const char *method)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, &error);
    g_autoptr(GVariant) reply = bus ? g_dbus_connection_call_sync(bus, "org.andesite.System1", "/org/andesite/System1", "org.andesite.System1.Power",
        method, NULL, NULL, G_DBUS_CALL_FLAGS_NONE, -1, NULL, &error) : NULL;
    if (!reply)
        g_printerr("andesite-session: %s\n", error->message);
    return reply ? 0 : 1;
}

static int power_button(void)
{
    g_autofree char *action = g_settings_get_string(session_settings(), "power-button");
    char *menu[] = { (char *)"ShowPowerMenu", NULL };
    return g_str_equal(action, "suspend") ? system_power("Suspend") : g_str_equal(action, "power-off") ? system_power("PowerOff")
         : g_str_equal(action, "nothing") ? 0 : call(1, menu);
}

static int screen_reader(int argc, char **argv)
{
    gboolean now = g_settings_get_boolean(session_settings(), "screen-reader");
    gboolean on = argc ? g_str_equal(argv[0], "on") : !now;
    g_autofree char *found = g_find_program_in_path("orca");
    if (argc > 1 || (argc && !on && !g_str_equal(argv[0], "off"))) {
        g_printerr("usage: andesite-session screen-reader [on | off]\n");
        return 2;
    }
    if (on && !found) {
        g_printerr("andesite-session: the screen reader is not installed; its package is orca\n");
        return 1;
    }
    g_settings_set_boolean(session_settings(), "screen-reader", on);
    g_settings_sync();
    return 0;
}

int main(int argc, char **argv)
{
    g_setenv("GSETTINGS_BACKEND", "keyfile", FALSE);
    if (argc < 2)
        return outer(argv);
    if (g_str_equal(argv[1], "inside")) return inside();
    if (g_str_equal(argv[1], "call")) return call(argc - 2, argv + 2);
    if (g_str_equal(argv[1], "open")) return open_app(argc - 2, argv + 2);
    if (g_str_equal(argv[1], "browser")) {
        g_autoptr(GAppInfo) app = g_app_info_get_default_for_uri_scheme("https");
        char *id = app ? (char *)g_app_info_get_id(app) : (char *)"org.andesite.Browser";
        return open_app(1, &id);
    }
    if (g_str_equal(argv[1], "terminal")) return terminal(argc - 2, argv + 2);
    if (g_str_equal(argv[1], "displays")) return config_apply_displays(), 0;
    if (g_str_equal(argv[1], "power-button")) return power_button();
    if (g_str_equal(argv[1], "suspend")) return system_power("Suspend");
    if (g_str_equal(argv[1], "screen-reader")) return screen_reader(argc - 2, argv + 2);
    if (g_str_equal(argv[1], "greeter") && argc > 2) return greeter(argv + 2);
    g_printerr("usage: andesite-session [call METHOD [ARG] | open APP [URI] | browser | terminal [ARG...] | displays | power-button | suspend |\n"
               "                         screen-reader [on | off] | greeter PROGRAM [ARG...]]\n");
    return argc > 1 && g_str_equal(argv[1], "--help") ? 0 : 2;
}
