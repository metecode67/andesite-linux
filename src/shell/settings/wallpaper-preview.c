#include "wallpaper-preview.h"
#include <gio/gunixinputstream.h>
#include <errno.h>
#include <fcntl.h>
#include <png.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* PNGs are decoded row by row below, so a large picture never allocates its
 * full raster. Other formats use loaders which honor set_size(0, 0) before
 * allocating their raster; the bundled XPM loader, for example, does not.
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
    GInputStream *stream;
    GCancellable *cancel;
    GError *io_error;
    GdkPixbuf *pixbuf;
    guchar *rows[2];
    gsize bytes;
    gboolean cancelled, too_large, oom;
    char message[160];
} PngJob;

static void png_read_error(png_structp png, png_const_charp message)
{
    PngJob *job = png_get_error_ptr(png);
    if (job && !job->message[0])
        g_strlcpy(job->message, message ? message : "Cannot read PNG", sizeof job->message);
    longjmp(png_jmpbuf(png), 1);
}

static void png_read_warning(png_structp png, png_const_charp message)
{
    (void)png;
    (void)message;
}

static void png_read_data(png_structp png, png_bytep out, png_size_t length)
{
    PngJob *job = png_get_io_ptr(png);
    gsize done = 0;
    while (done < length) {
        if (job->cancel && g_cancellable_is_cancelled(job->cancel)) {
            job->cancelled = TRUE;
            png_error(png, "Cancelled");
        }
        if (job->bytes >= WALLPAPER_PREVIEW_BYTES) {
            job->too_large = TRUE;
            png_error(png, "Picture too large to preview");
        }
        gsize take = MIN((gsize)length - done, (gsize)WALLPAPER_PREVIEW_BYTES - job->bytes);
        gsize got = 0;
        g_autoptr(GError) error = NULL;
        if (!g_input_stream_read_all(job->stream, out + done, take, &got, job->cancel, &error) || got < take) {
            if (error) {
                if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
                    job->cancelled = TRUE;
                else
                    job->io_error = g_error_copy(error);
            }
            png_error(png, got < take ? "Truncated PNG" : "Cannot read PNG");
        }
        done += got;
        job->bytes += got;
    }
}

static GdkPixbuf *png_preview(GInputStream *stream, GCancellable *cancel, GError **error)
{
    PngJob *job = g_new0(PngJob, 1);
    job->stream = stream;
    job->cancel = cancel;
    png_structp png = png_create_read_struct(PNG_LIBPNG_VER_STRING, job, png_read_error, png_read_warning);
    if (!png) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot initialize PNG");
        g_free(job);
        return NULL;
    }
    png_infop info = png_create_info_struct(png);
    if (!info) {
        png_destroy_read_struct(&png, NULL, NULL);
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot initialize PNG");
        g_free(job);
        return NULL;
    }
    if (setjmp(png_jmpbuf(png))) {
        png_destroy_read_struct(&png, &info, NULL);
        g_clear_object(&job->pixbuf);
        g_free(job->rows[0]);
        g_free(job->rows[1]);
        if (job->cancelled || (cancel && g_cancellable_is_cancelled(cancel)))
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
        else if (job->too_large)
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE, "Picture too large to preview");
        else if (job->io_error) {
            g_propagate_error(error, job->io_error);
            job->io_error = NULL;
        } else if (job->oom)
            g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot allocate picture preview");
        else
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA, "%s",
                        job->message[0] ? job->message : "Cannot read picture preview");
        g_clear_error(&job->io_error);
        g_free(job);
        return NULL;
    }
    png_set_read_fn(png, job, png_read_data);
    png_read_info(png, info);
    png_uint_32 width, height;
    int bit_depth, color_type, interlace;
    png_get_IHDR(png, info, &width, &height, &bit_depth, &color_type, &interlace, NULL, NULL);
    if (!width || !height || width > 16384 || height > 16384 ||
        (guint64)width * height > WALLPAPER_PREVIEW_PIXELS) {
        job->too_large = TRUE;
        png_error(png, "Picture too large to preview");
    }
    if (interlace != PNG_INTERLACE_NONE)
        png_error(png, "Interlaced PNG");
    if (bit_depth == 16)
        png_set_strip_16(png);
    if (color_type == PNG_COLOR_TYPE_PALETTE)
        png_set_palette_to_rgb(png);
    if (color_type == PNG_COLOR_TYPE_GRAY && bit_depth < 8)
        png_set_expand_gray_1_2_4_to_8(png);
    if (png_get_valid(png, info, PNG_INFO_tRNS))
        png_set_tRNS_to_alpha(png);
    if (color_type == PNG_COLOR_TYPE_GRAY || color_type == PNG_COLOR_TYPE_GRAY_ALPHA)
        png_set_gray_to_rgb(png);
    png_read_update_info(png, info);
    int channels = png_get_channels(png, info);
    gsize rowbytes = png_get_rowbytes(png, info);
    if ((channels != 3 && channels != 4) || rowbytes != (gsize)width * channels)
        png_error(png, "Unsupported PNG format");
    double scale = MIN(340.0 / width, 220.0 / height);
    int out_w = MAX(1, (int)(width * scale + 0.5)), out_h = MAX(1, (int)(height * scale + 0.5));
    job->rows[0] = g_malloc(rowbytes);
    job->rows[1] = g_malloc(rowbytes);
    job->pixbuf = gdk_pixbuf_new(GDK_COLORSPACE_RGB, channels == 4, 8, out_w, out_h);
    if (!job->rows[0] || !job->rows[1] || !job->pixbuf) {
        job->oom = TRUE;
        png_error(png, "Out of memory");
    }
    guchar *next = job->rows[0], *last = job->rows[1];
    int last_y = -1;
    guchar *pixels = gdk_pixbuf_get_pixels(job->pixbuf);
    int rowstride = gdk_pixbuf_get_rowstride(job->pixbuf);
    for (int oy = 0; oy < out_h; oy++) {
        if (cancel && g_cancellable_is_cancelled(cancel)) {
            job->cancelled = TRUE;
            png_error(png, "Cancelled");
        }
        double fy = ((double)(2 * oy + 1) * height) / (2.0 * out_h) - 0.5;
        if (fy < 0)
            fy = 0;
        if (fy > height - 1)
            fy = height - 1;
        int y0 = (int)fy, y1 = y0 + 1 < (int)height ? y0 + 1 : y0;
        double wy = y1 == y0 ? 0 : fy - y0;
        while (last_y < y1) {
            if (cancel && g_cancellable_is_cancelled(cancel)) {
                job->cancelled = TRUE;
                png_error(png, "Cancelled");
            }
            png_read_row(png, next, NULL);
            guchar *swap = last;
            last = next;
            next = swap;
            last_y++;
        }
        const guchar *r0 = y0 == y1 ? last : next;
        guchar *out = pixels + (gsize)oy * rowstride;
        for (int ox = 0; ox < out_w; ox++) {
            double fx = ((double)(2 * ox + 1) * width) / (2.0 * out_w) - 0.5;
            if (fx < 0)
                fx = 0;
            if (fx > width - 1)
                fx = width - 1;
            int x0 = (int)fx, x1 = x0 + 1 < (int)width ? x0 + 1 : x0;
            double wx = x1 == x0 ? 0 : fx - x0;
            const guchar *a = r0 + (gsize)x0 * channels, *b = r0 + (gsize)x1 * channels;
            const guchar *c = last + (gsize)x0 * channels, *d = last + (gsize)x1 * channels;
            guchar *dst = out + (gsize)ox * channels;
            for (int k = 0; k < channels; k++) {
                double top = a[k] + (b[k] - a[k]) * wx;
                double bottom = c[k] + (d[k] - c[k]) * wx;
                dst[k] = (guchar)(top + (bottom - top) * wy + 0.5);
            }
        }
    }
    png_read_end(png, NULL);
    png_destroy_read_struct(&png, &info, NULL);
    GdkPixbuf *result = job->pixbuf;
    job->pixbuf = NULL;
    g_free(job->rows[0]);
    g_free(job->rows[1]);
    g_free(job);
    return result;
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
    gssize peek;
    do {
        peek = pread(fd, buf, sizeof buf, 0);
    } while (peek < 0 && errno == EINTR);
    if (peek < 0) {
        int saved = errno;
        g_set_error(error, G_IO_ERROR, g_io_error_from_errno(saved), "%s", g_strerror(saved));
        return NULL;
    }
    const char *type = preview_type(buf, (gsize)peek);
    if (!type) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "No preview for this picture format");
        return NULL;
    }
    /* The PNG loader cannot scale before allocating; decode those row by row. */
    if (g_str_equal(type, "png") && ((gsize)peek < 29 || buf[28] == 0))
        return png_preview(stream, cancel, error);
    gsize n;
    if (!g_input_stream_read_all(stream, buf, sizeof buf, &n, cancel, error))
        return NULL;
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
