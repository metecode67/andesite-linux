/* Wayland protocols that GTK does not expose. They share GDK's connection, so GDK's
 * event loop delivers their events. */
#include "shell.h"
#include "wl.h"
#include "ext-idle-notify-v1-client.h"
#include "wlr-gamma-control-unstable-v1-client.h"
#include "wlr-output-power-management-unstable-v1-client.h"
#include <math.h>
#include <sys/mman.h>
#include <unistd.h>

static struct ext_idle_notifier_v1 *idle_notifier;
static struct zwlr_gamma_control_manager_v1 *gamma_manager;
static struct zwlr_output_power_manager_v1 *power_manager;
static int temperature = 6500;

struct wl_display *wl_native_display(void)
{
    return gdk_wayland_display_get_wl_display(GDK_WAYLAND_DISPLAY(gdk_display_get_default()));
}

struct wl_seat *wl_native_seat(void)
{
    return gdk_wayland_seat_get_wl_seat(GDK_WAYLAND_SEAT(gdk_display_get_default_seat(gdk_display_get_default())));
}

static void on_global(void *data, struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version)
{
    if (g_str_equal(interface, ext_idle_notifier_v1_interface.name))
        idle_notifier = wl_registry_bind(registry, name, &ext_idle_notifier_v1_interface, 1);
    else if (g_str_equal(interface, zwlr_gamma_control_manager_v1_interface.name))
        gamma_manager = wl_registry_bind(registry, name, &zwlr_gamma_control_manager_v1_interface, 1);
    else if (g_str_equal(interface, zwlr_output_power_manager_v1_interface.name))
        power_manager = wl_registry_bind(registry, name, &zwlr_output_power_manager_v1_interface, 1);
    else
        windows_bind(registry, name, interface, version);
}

static void on_global_remove(void *data, struct wl_registry *registry, uint32_t name) {}
static const struct wl_registry_listener registry_listener = { on_global, on_global_remove };

/* --- Night light ---------------------------------------------------------- */

typedef struct { struct zwlr_gamma_control_v1 *control; uint32_t size; } Gamma;

/* The colour of a black body, after Tanner Helland's fit, normalized to 6500 K. */
static void white_point(int kelvin, double rgb[3])
{
    double t = kelvin / 100.0;
    rgb[0] = t <= 66 ? 1 : 1.292936 * pow(t - 60, -0.1332047592);
    rgb[1] = t <= 66 ? 0.39008158 * log(t) - 0.63184144 : 1.129890 * pow(t - 60, -0.0755148492);
    rgb[2] = t >= 66 ? 1 : t <= 19 ? 0 : 0.543206789 * log(t - 10) - 1.19625408;
    for (int i = 0; i < 3; i++)
        rgb[i] = CLAMP(rgb[i], 0, 1);
}

static void gamma_apply(Gamma *g)
{
    if (!g->control || !g->size)
        return;
    gsize bytes = (gsize)g->size * 3 * sizeof(uint16_t);
    int fd = memfd_create("andesite-gamma", MFD_CLOEXEC);
    if (fd < 0 || ftruncate(fd, bytes) < 0) {
        if (fd >= 0)
            close(fd);
        return;
    }
    uint16_t *table = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (table != MAP_FAILED) {
        double rgb[3];
        white_point(temperature, rgb);
        for (int c = 0; c < 3; c++)
            for (uint32_t i = 0; i < g->size; i++)
                table[c * g->size + i] = (uint16_t)(65535.0 * i / MAX(g->size - 1, 1) * rgb[c] + 0.5);
        munmap(table, bytes);
        zwlr_gamma_control_v1_set_gamma(g->control, fd);
    }
    close(fd);
}

static void gamma_size(void *data, struct zwlr_gamma_control_v1 *control, uint32_t size)
{
    Gamma *g = data;
    g->size = size;
    gamma_apply(g);
}

static void gamma_failed(void *data, struct zwlr_gamma_control_v1 *control)
{
    Gamma *g = data;
    zwlr_gamma_control_v1_destroy(g->control);
    g->control = NULL;
}

static const struct zwlr_gamma_control_v1_listener gamma_listener = { gamma_size, gamma_failed };

static void gamma_free(gpointer data)
{
    Gamma *g = data;
    if (g->control)
        zwlr_gamma_control_v1_destroy(g->control);
    g_free(g);
}

static void gamma_for_monitor(GdkMonitor *monitor)
{
    if (!gamma_manager)
        return;
    if (temperature >= 6500) { /* destroying the control restores the screen */
        g_object_set_data(G_OBJECT(monitor), "andesite-gamma", NULL);
        return;
    }
    Gamma *g = g_object_get_data(G_OBJECT(monitor), "andesite-gamma");
    if (g) {
        gamma_apply(g);
        return;
    }
    g = g_new0(Gamma, 1);
    g->control = zwlr_gamma_control_manager_v1_get_gamma_control(gamma_manager,
        gdk_wayland_monitor_get_wl_output(monitor));
    zwlr_gamma_control_v1_add_listener(g->control, &gamma_listener, g);
    g_object_set_data_full(G_OBJECT(monitor), "andesite-gamma", g, gamma_free);
}

gboolean wl_set_temperature(int kelvin)
{
    temperature = kelvin;
    if (!gamma_manager)
        return FALSE;
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    for (guint i = 0; i < g_list_model_get_n_items(monitors); i++) {
        g_autoptr(GdkMonitor) m = g_list_model_get_item(monitors, i);
        gamma_for_monitor(m);
    }
    return TRUE;
}

/* --- Screens on and off --------------------------------------------------- */

void wl_screens_power(gboolean on)
{
    if (!power_manager)
        return;
    GListModel *monitors = gdk_display_get_monitors(gdk_display_get_default());
    for (guint i = 0; i < g_list_model_get_n_items(monitors); i++) {
        g_autoptr(GdkMonitor) m = g_list_model_get_item(monitors, i);
        struct zwlr_output_power_v1 *p = zwlr_output_power_manager_v1_get_output_power(power_manager,
            gdk_wayland_monitor_get_wl_output(m));
        zwlr_output_power_v1_set_mode(p, on ? ZWLR_OUTPUT_POWER_V1_MODE_ON : ZWLR_OUTPUT_POWER_V1_MODE_OFF);
        zwlr_output_power_v1_destroy(p);
    }
    wl_display_flush(wl_native_display());
}

/* --- Idle ----------------------------------------------------------------- */

struct IdleTimer { struct ext_idle_notification_v1 *n; IdleFunc fn; gpointer data; };

static void idle_idled(void *data, struct ext_idle_notification_v1 *n)
{
    IdleTimer *t = data;
    t->fn(TRUE, t->data);
}

static void idle_resumed(void *data, struct ext_idle_notification_v1 *n)
{
    IdleTimer *t = data;
    t->fn(FALSE, t->data);
}

static const struct ext_idle_notification_v1_listener idle_listener = { idle_idled, idle_resumed };

IdleTimer *wl_idle_add(guint ms, IdleFunc fn, gpointer data)
{
    if (!idle_notifier)
        return NULL;
    IdleTimer *t = g_new0(IdleTimer, 1);
    t->fn = fn;
    t->data = data;
    t->n = ext_idle_notifier_v1_get_idle_notification(idle_notifier, ms, wl_native_seat());
    ext_idle_notification_v1_add_listener(t->n, &idle_listener, t);
    return t;
}

void wl_idle_remove(IdleTimer *t)
{
    if (!t)
        return;
    ext_idle_notification_v1_destroy(t->n);
    g_free(t);
}

void wl_init(void)
{
    struct wl_registry *registry = wl_display_get_registry(wl_native_display());
    wl_registry_add_listener(registry, &registry_listener, NULL);
    wl_display_roundtrip(wl_native_display());
    monitors_each(gamma_for_monitor);
}
