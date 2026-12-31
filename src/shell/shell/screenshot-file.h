#pragma once
#include <gio/gio.h>

/* Open a new private file; on success the caller owns its fd and path. */
int screenshot_file_create(const char *dir, const char *stem, char **path, GError **error);
/* Write all of bytes to a new private file in dir; on success *path is its name. */
gboolean screenshot_file_write(const char *dir, const char *stem, GBytes *bytes, char **path, GError **error);
