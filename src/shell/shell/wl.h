/* Between wl.c and windows.c only. */
#pragma once
#include <wayland-client.h>
struct wl_display *wl_native_display(void);
struct wl_seat *wl_native_seat(void);
void windows_bind(struct wl_registry *registry, uint32_t name, const char *interface, uint32_t version);
