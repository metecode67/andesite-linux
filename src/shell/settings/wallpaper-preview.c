#include "wallpaper-preview.h"
#include <gio/gunixinputstream.h>
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Restrict the preview to loaders which honor set_size(0, 0) before
 * allocating their raster. The bundled XPM loader, for example, does not.
 * Animated WebP can cache every frame; preview only its static variants.
 * This does not constrain which image can be selected as the wallpaper. */
static const char *preview_type(const guchar *b, gsize n)
{
    if (n >= 8 && !memcmp(b, "\x89PNG\r\n\x1a\n", 8))
        return "png";
    if (n >= 3 && !memcmp(b, "\xff\xd8\xff", 3))
        return "jpeg";
    if (n >= 4 && (!memcmp(b, "II*\0", 4) || !memcmp(b, "MM\0*", 4)))
        return "tiff";
    if (n >= 30 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4) &&
        (!memcmp(b + 12, "VP8 ", 4) || !memcmp(b + 12, "VP8L", 4) ||
         (!memcmp(b + 12, "VP8X", 4) && !(b[20] & 2))))
        return "webp";
    return NULL;
}

typedef struct {
    GCancellable *cancel;
    gboolean limited, stopped;
} Preview;

static void size_prepared(GdkPixbufLoader *loader, int width, int height, gpointer data)
{
    Preview *p = data;
    if (width <= 0 || height <= 0 || width > 16384 || height > 16384 || (guint64)width * height > WALLPAPER_PREVIEW_PIXELS) {
        p->limited = TRUE;
        gdk_pixbuf_loader_set_size(loader, 0, 0);
    } else if (p->stopped || g_cancellable_is_cancelled(p->cancel)) {
        gdk_pixbuf_loader_set_size(loader, 0, 0);
    } else {
        double scale = MIN(340.0 / width, 220.0 / height);
        gdk_pixbuf_loader_set_size(loader, MAX(1, (int)(width * scale + 0.5)),
                                    MAX(1, (int)(height * scale + 0.5)));
    }
}

GdkPixbuf *wallpaper_preview(const char *path, GCancellable *cancel, GError **error)
{
    if (g_cancellable_set_error_if_cancelled(cancel, error))
        return NULL;
    /* Nonblocking open also avoids waiting for a FIFO named like a picture.
     * One opened regular file supplies both identification and image bytes. */
    int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved), "%s", g_strerror(saved));
        return NULL;
    }
    g_autoptr(GInputStream) stream = g_unix_input_stream_new(fd, TRUE);
    struct stat st;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Not a regular picture");
        return NULL;
    }
    if (st.st_size > WALLPAPER_PREVIEW_BYTES) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE, "Picture too large to preview");
        return NULL;
    }

    guchar buf[4096];
    gsize n;
    if (!g_input_stream_read_all(stream, buf, sizeof buf, &n, cancel, error))
        return NULL;
    const char *type = preview_type(buf, n);
    if (!type) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "No preview for this picture format");
        return NULL;
    }
    g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new_with_type(type, error);
    if (!loader)
        return NULL;
    Preview p = { .cancel = cancel };
    g_signal_connect(loader, "size-prepared", G_CALLBACK(size_prepared), &p);
    g_autoptr(GError) failure = NULL;
    gsize total = n;
    gboolean ok = gdk_pixbuf_loader_write(loader, buf, n, &failure);

    while (ok && !p.limited) {
        /* Bound the bytes even when another process extends the open file. */
        gssize got = g_input_stream_read(stream, buf, MIN(sizeof buf, WALLPAPER_PREVIEW_BYTES - total + 1), cancel, &failure);
        if (got < 0) {
            ok = FALSE;
            break;
        }
        if (!got)
            break;
        if ((gsize)got > WALLPAPER_PREVIEW_BYTES - total) {
            p.limited = TRUE;
            break;
        }
        total += got;
        ok = gdk_pixbuf_loader_write(loader, buf, got, &failure);
    }
    p.stopped = !ok || p.limited;
    /* TIFF may not report its dimensions until close; honor the same limit
     * then. Never leave an unclosed loader, even after cancellation. */
    gboolean closed = gdk_pixbuf_loader_close(loader, !p.stopped ? &failure : NULL);
    if (g_cancellable_set_error_if_cancelled(cancel, error))
        return NULL;
    if (p.limited) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE, "Picture too large to preview");
        return NULL;
    }
    if (failure) {
        g_propagate_error(error, g_steal_pointer(&failure));
        return NULL;
    }
    GdkPixbuf *pixbuf = ok && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : NULL;
    if (!pixbuf || gdk_pixbuf_get_width(pixbuf) > 340 || gdk_pixbuf_get_height(pixbuf) > 220) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "Cannot read picture preview");
        return NULL;
    }
    return g_object_ref(pixbuf);
}

typedef struct {
    char *path;
    GAsyncReadyCallback callback;
    gpointer data;
    gboolean running;
} PreviewJob;

static GQueue pending = G_QUEUE_INIT;
static gboolean busy;

static void job_free(gpointer data)
{
    PreviewJob *job = data;
    g_free(job->path);
    g_free(job);
}

static void preview_worker(GTask *task, gpointer source, gpointer task_data, GCancellable *cancel)
{
    PreviewJob *job = task_data;
    g_autoptr(GError) error = NULL;
    GdkPixbuf *pixbuf = wallpaper_preview(job->path, cancel, &error);
    if (pixbuf)
        g_task_return_pointer(task, pixbuf, g_object_unref);
    else
        g_task_return_error(task, g_steal_pointer(&error));
}

static void start_next(void)
{
    if (busy)
        return;
    while (!g_queue_is_empty(&pending)) {
        g_autoptr(GTask) task = g_queue_pop_head(&pending);
        if (g_task_return_error_if_cancelled(task))
            continue;
        PreviewJob *job = g_task_get_task_data(task);
        job->running = busy = TRUE;
        /* A cancelled running task still occupies the slot until the decoder
         * has actually stopped, not merely until its caller stops waiting. */
        g_task_set_return_on_cancel(task, FALSE);
        g_task_run_in_thread(task, preview_worker);
        return;
    }
}

static void preview_done(GObject *source, GAsyncResult *result, gpointer unused)
{
    PreviewJob *job = g_task_get_task_data(G_TASK(result));
    job->callback(source, result, job->data);
    if (job->running) {
        busy = FALSE;
        start_next();
    }
}

void wallpaper_preview_async(const char *path, GCancellable *cancel,
                             GAsyncReadyCallback callback, gpointer data)
{
    PreviewJob *job = g_new0(PreviewJob, 1);
    job->path = g_strdup(path);
    job->callback = callback;
    job->data = data;
    g_autoptr(GTask) task = g_task_new(NULL, cancel, preview_done, NULL);
    g_task_set_task_data(task, job, job_free);
    if (g_task_return_error_if_cancelled(task))
        return;

    /* Style changes remove buttons and cancel their obsolete requests. */
    for (GList *l = pending.head, *next; l; l = next) {
        next = l->next;
        GTask *old = l->data;
        if (g_task_return_error_if_cancelled(old)) {
            g_queue_delete_link(&pending, l);
            g_object_unref(old);
        }
    }
    if (g_queue_get_length(&pending) >= WALLPAPER_PREVIEW_QUEUE) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_BUSY, "Too many previews waiting");
        return;
    }
    g_queue_push_tail(&pending, g_steal_pointer(&task));
    start_next();
}

GdkPixbuf *wallpaper_preview_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
