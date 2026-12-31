#include "screenshot-file.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <unistd.h>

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

static gboolean write_all(int fd, const char *data, gsize size, GError **error)
{
    while (size) {
        ssize_t n = write(fd, data, MIN(size, (gsize)SSIZE_MAX));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            g_set_error(error, G_IO_ERROR, g_io_error_from_errno(errno),
                        "Cannot write screenshot: %s", g_strerror(errno));
            return FALSE;
        }
        data += n;
        size -= (gsize)n;
    }
    return TRUE;
}

gboolean screenshot_file_write(const char *dir, const char *stem, GBytes *bytes, char **path, GError **error)
{
    int fd = screenshot_file_create(dir, stem, path, error);
    if (fd < 0)
        return FALSE;
    gsize size;
    const char *data = g_bytes_get_data(bytes, &size);
    g_autoptr(GError) local = NULL;
    gboolean ok = write_all(fd, data, size, &local);
    if (close(fd) != 0 && ok) {
        int err = errno;
        g_set_error(&local, G_IO_ERROR, g_io_error_from_errno(err),
                    "Cannot write screenshot: %s", g_strerror(err));
        ok = FALSE;
    }
    if (!ok) {
        g_unlink(*path);
        g_clear_pointer(path, g_free);
        g_propagate_error(error, g_steal_pointer(&local));
        return FALSE;
    }
    return TRUE;
}
