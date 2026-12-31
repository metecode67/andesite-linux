#include "screenshot-file.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>

int screenshot_file_create(const char *dir, const char *stem, char **path, GError **error)
{
    *path = NULL;
    if (g_mkdir_with_parents(dir, 0755) == 0) {
        for (guint i = 1; i != 0; i++) {
            g_autofree char *name = i == 1 ? g_strdup_printf("%s.png", stem)
                                           : g_strdup_printf("%s (%u).png", stem, i);
            g_autofree char *candidate = g_build_filename(dir, name, NULL);
            int fd = g_open(candidate, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
            if (fd >= 0) {
                *path = g_steal_pointer(&candidate);
                return fd;
            }
            if (errno != EEXIST)
                break;
        }
    }
    int err = errno;
    g_set_error(error, G_IO_ERROR, g_io_error_from_errno(err),
                "Cannot create screenshot in %s: %s", dir, g_strerror(err));
    return -1;
}
