/* SPDX-License-Identifier: MIT */
/* Exercise the upstream display parser and DRM opening path without any
 * physical devices. The only open/close and VA/DRM calls are inert fixtures. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <va/va_drm.h>
#include <xf86drm.h>
#include "va_display.h"

extern const char *g_device_name;
static const char *opened[4];
static unsigned open_count, close_count, version_count;
static bool skip_first, wayland_available;
static int wayland_display, drm_display;
static drmVersion drm_version = { .name = "i915" };

int __wrap_open(const char *path, int flags, ...)
{
    assert(flags == O_RDWR && open_count < 4);
    opened[open_count++] = path;
    if (skip_first && strcmp(path, "/dev/dri/renderD128") == 0) {
        errno = EACCES;
        return -1;
    }
    return 42;
}

int __wrap_close(int fd)
{
    assert(fd == 42);
    ++close_count;
    return 0;
}

drmVersionPtr drmGetVersion(int fd)
{
    assert(fd == 42);
    ++version_count;
    return &drm_version;
}

void drmFreeVersion(drmVersionPtr version)
{
    assert(version == &drm_version);
}

VADisplay vaGetDisplayDRM(int fd)
{
    assert(fd == 42);
    return &drm_display;
}

static VADisplay open_wayland(void)
{
    return wayland_available ? &wayland_display : NULL;
}

const VADisplayHooks va_display_hooks_wayland = {
    .name = "wayland", .open_display = open_wayland,
};

static void test_case(const char *description, char **argv, int argc,
                      const char *device, bool remaining_all,
                      bool have_wayland, bool first_unavailable,
                      const char *first, const char *second)
{
    printf("%s\n", description);
    /* vainfo is a one-shot process; reset this exported value between cases. */
    g_device_name = NULL;
    open_count = close_count = version_count = 0;
    skip_first = first_unavailable;
    wayland_available = have_wayland;
    va_init_display_args(&argc, argv);
    VADisplay display = va_open_display();
    if (((device == NULL) != (g_device_name == NULL)) ||
        (device && strcmp(device, g_device_name) != 0)) {
        fprintf(stderr, "%s: expected device %s, got %s; opened %s\n", description,
                device ? device : "(default)",
                g_device_name ? g_device_name : "(default)",
                open_count ? opened[0] : "(none)");
        exit(1);
    }
    assert(argc == (remaining_all ? 2 : 1));
    if (remaining_all)
        assert(strcmp(argv[1], "--all") == 0);
    assert(display == (first ? &drm_display : &wayland_display));
    assert(open_count == (first ? (second ? 2u : 1u) : 0u));
    if (first)
        assert(strcmp(opened[0], first) == 0);
    if (second)
        assert(strcmp(opened[1], second) == 0);
    assert(version_count == (first && !device ? 1u : 0u));
    va_close_display(display);
    assert(close_count == (first ? 1u : 0u));
}

#define ARGS(name, ...) char *name[] = { "vainfo", __VA_ARGS__, NULL }
#define RUN(desc, args, ...) test_case(desc, args, (int)(sizeof args / sizeof args[0]) - 1, __VA_ARGS__)

int main(void)
{
    ARGS(display_first, "--display", "drm", "--device", "/dev/dri/renderD129");
    RUN("display then device", display_first, "/dev/dri/renderD129", false, false, false, "/dev/dri/renderD129", NULL);
    ARGS(device_first, "--device", "/dev/dri/renderD129", "--display", "drm");
    RUN("device then display", device_first, "/dev/dri/renderD129", false, false, false, "/dev/dri/renderD129", NULL);
    ARGS(extra, "--device", "/dev/dri/by-path/mock render", "--display", "drm", "--all");
    RUN("device before display with --all", extra, "/dev/dri/by-path/mock render", true, false, false, "/dev/dri/by-path/mock render", NULL);
    ARGS(duplicate, "--device", "/dev/dri/renderD128", "--display", "drm", "--device", "/dev/dri/renderD129");
    RUN("last explicit device wins", duplicate, "/dev/dri/renderD129", false, false, false, "/dev/dri/renderD129", NULL);
    ARGS(default_drm, "--display", "drm");
    RUN("explicit DRM without device", default_drm, NULL, false, false, false, "/dev/dri/renderD128", NULL);
    ARGS(default_drm_fallback, "--display", "drm");
    RUN("DRM default fallback", default_drm_fallback, NULL, false, false, true, "/dev/dri/renderD128", "/dev/dri/card0");
    ARGS(explicit_wayland, "--display", "wayland");
    RUN("explicit Wayland", explicit_wayland, NULL, false, true, false, NULL, NULL);
    char *default_display[] = { "vainfo", NULL };
    RUN("default Wayland", default_display, NULL, false, true, false, NULL, NULL);
    char *default_display_fallback[] = { "vainfo", NULL };
    RUN("default Wayland unavailable", default_display_fallback, NULL, false, false, false, "/dev/dri/renderD128", NULL);
    puts("display/device selection: 9 tests passed");
    return 0;
}
