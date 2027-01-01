/* Only Settings thumbnails, not the desktop wallpaper itself. */
#pragma once
#include <gio/gio.h>
#include <gdk-pixbuf/gdk-pixbuf.h>

/* Keep previews small even if a compressed source expands dramatically.
 * Allow normal 4K and 5K pictures; larger pictures remain selectable. */
#define WALLPAPER_PREVIEW_PIXELS (16u * 1024u * 1024u)
#define WALLPAPER_PREVIEW_BYTES (16u * 1024u * 1024u)
GdkPixbuf *wallpaper_preview(const char *path, GCancellable *cancel, GError **error);
/* Main-thread requests; only one worker and a bounded number waiting. */
#define WALLPAPER_PREVIEW_QUEUE 32u
void wallpaper_preview_async(const char *path, GCancellable *cancel,
                             GAsyncReadyCallback callback, gpointer data);
GdkPixbuf *wallpaper_preview_finish(GAsyncResult *result, GError **error);
