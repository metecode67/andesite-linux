/* Archives, through tar, unzip and zip. */
#pragma once
#include <gio/gio.h>

gboolean archive_supported(const char *path);
/* Unpack next to the archive (or into `dir`): a single top-level item keeps its name, several go into
 * a new folder. Nothing existing is overwritten. The result is the path that was created. */
void  archive_extract_async(const char *archive, const char *dir, GCancellable *c, GAsyncReadyCallback cb, gpointer data);
/* Pack items of one folder into dir/name, whose extension chooses the format. */
void  archive_create_async(const char *dir, const char *const *names, const char *archive_name,
                           GCancellable *c, GAsyncReadyCallback cb, gpointer data);
char *archive_finish(GAsyncResult *res, GError **error);
