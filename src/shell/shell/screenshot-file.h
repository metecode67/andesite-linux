#pragma once
#include <gio/gio.h>

/* Open a new private file; on success the caller owns its fd and path. */
int screenshot_file_create(const char *dir, const char *stem, char **path, GError **error);
