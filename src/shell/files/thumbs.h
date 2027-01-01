/* Thumbnails, after the freedesktop.org specification (~/.cache/thumbnails/large). */
#pragma once
#include <gtk/gtk.h>

typedef void (*ThumbFunc)(GdkTexture *texture, gpointer user_data);

gboolean    thumbs_supported(GFileInfo *info);
/* Already in memory? Borrowed. */
GdkTexture *thumbs_peek(const char *path, gint64 mtime);
/* Calls fn in the main thread, only on success and unless cancelled.
 * user_data is the GtkWidget to update; work waits while it is not mapped. */
void        thumbs_request(const char *path, gint64 mtime, GCancellable *cancellable, ThumbFunc fn, gpointer user_data);
