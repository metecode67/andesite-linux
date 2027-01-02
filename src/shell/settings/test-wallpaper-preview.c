#include "wallpaper-preview.h"
#include <glib/gstdio.h>
#include <png.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

/* Generate a real solid large PNG without first allocating its entire raster. */
static void solid_png(const char *path, int width, int height)
{
    FILE *file = g_fopen(path, "wb");
    g_assert_nonnull(file);
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    g_assert_nonnull(png);
    png_infop info = png_create_info_struct(png);
    g_assert_nonnull(info);
    if (setjmp(png_jmpbuf(png)))
        g_error("Could not generate PNG fixture");
    png_init_io(png, file);
    png_set_compression_level(png, 1);
    png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png, info);
    g_autofree guchar *row = g_malloc0((gsize)width * 3);
    for (int i = 0; i < width; i++) {
        row[i * 3] = 37;
        row[i * 3 + 1] = 82;
        row[i * 3 + 2] = 113;
    }
    for (int y = 0; y < height; y++)
        png_write_row(png, row);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    g_assert_cmpint(fclose(file), ==, 0);
}

static char *directory(void)
{
    g_autofree char *dir = g_dir_make_tmp("andesite-wallpaper-XXXXXX", NULL);
    g_assert_nonnull(dir);
    return g_steal_pointer(&dir);
}

static void assert_preview(const char *path, int w, int h)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(GdkPixbuf) p = wallpaper_preview(path, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(p);
    g_assert_cmpint(gdk_pixbuf_get_width(p), ==, w);
    g_assert_cmpint(gdk_pixbuf_get_height(p), ==, h);
    const guchar *pixel = gdk_pixbuf_read_pixels(p);
    g_assert_cmpint(abs((int)pixel[0] - 37), <=, 5);
    g_assert_cmpint(abs((int)pixel[1] - 82), <=, 5);
    g_assert_cmpint(abs((int)pixel[2] - 113), <=, 5);
}

static void test_png(void)
{
    g_autofree char *dir = directory(), *path = g_build_filename(dir, "picture.png", NULL);
    solid_png(path, 3840, 2160);
    assert_preview(path, 340, 191);
    solid_png(path, 8000, 6000);
    g_autoptr(GError) error = NULL;
    g_assert_null(wallpaper_preview(path, NULL, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}


static void solid_rgba_png(const char *path, int width, int height)
{
    FILE *file = g_fopen(path, "wb");
    g_assert_nonnull(file);
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    g_assert_nonnull(png);
    png_infop info = png_create_info_struct(png);
    g_assert_nonnull(info);
    if (setjmp(png_jmpbuf(png)))
        g_error("Could not generate PNG fixture");
    png_init_io(png, file);
    png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGBA,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png, info);
    g_autofree guchar *row = g_malloc0((gsize)width * 4);
    for (int x = 0; x < width; x++) {
        row[x * 4] = 37;
        row[x * 4 + 1] = 82;
        row[x * 4 + 2] = 113;
        row[x * 4 + 3] = 128;
    }
    for (int y = 0; y < height; y++)
        png_write_row(png, row);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    g_assert_cmpint(fclose(file), ==, 0);
}

static void solid_palette_png(const char *path, int width, int height)
{
    FILE *file = g_fopen(path, "wb");
    g_assert_nonnull(file);
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    g_assert_nonnull(png);
    png_infop info = png_create_info_struct(png);
    g_assert_nonnull(info);
    if (setjmp(png_jmpbuf(png)))
        g_error("Could not generate PNG fixture");
    png_init_io(png, file);
    png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_PALETTE,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_color palette[] = { { 37, 82, 113 }, { 255, 0, 0 } };
    png_set_PLTE(png, info, palette, 2);
    png_byte alpha[] = { 128, 255 };
    png_set_tRNS(png, info, alpha, 2, NULL);
    png_write_info(png, info);
    g_autofree guchar *row = g_malloc0((gsize)width);
    for (int y = 0; y < height; y++)
        png_write_row(png, row);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    g_assert_cmpint(fclose(file), ==, 0);
}


static void solid_gray_png(const char *path, int width, int height)
{
    FILE *file = g_fopen(path, "wb");
    g_assert_nonnull(file);
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    g_assert_nonnull(png);
    png_infop info = png_create_info_struct(png);
    g_assert_nonnull(info);
    if (setjmp(png_jmpbuf(png)))
        g_error("Could not generate PNG fixture");
    png_init_io(png, file);
    png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_GRAY,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_BASE, PNG_FILTER_TYPE_BASE);
    png_write_info(png, info);
    g_autofree guchar *row = g_malloc0((gsize)width);
    memset(row, 82, (gsize)width);
    for (int y = 0; y < height; y++)
        png_write_row(png, row);
    png_write_end(png, info);
    png_destroy_write_struct(&png, &info);
    g_assert_cmpint(fclose(file), ==, 0);
}

static void test_png_modes(void)
{
    g_autofree char *dir = directory(), *path = g_build_filename(dir, "picture.png", NULL);
    g_autoptr(GError) error = NULL;
    solid_rgba_png(path, 640, 360);
    g_autoptr(GdkPixbuf) p = wallpaper_preview(path, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(p);
    g_assert_cmpint(gdk_pixbuf_get_width(p), ==, 340);
    g_assert_cmpint(gdk_pixbuf_get_height(p), ==, 191);
    g_assert_cmpint(gdk_pixbuf_get_n_channels(p), ==, 4);
    const guchar *px = gdk_pixbuf_read_pixels(p);
    g_assert_cmpint(abs((int)px[0] - 37), <=, 5);
    g_assert_cmpint(abs((int)px[1] - 82), <=, 5);
    g_assert_cmpint(abs((int)px[2] - 113), <=, 5);
    g_assert_cmpint(abs((int)px[3] - 128), <=, 5);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_clear_object(&p);

    solid_palette_png(path, 500, 300);
    p = wallpaper_preview(path, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(p);
    g_assert_cmpint(gdk_pixbuf_get_width(p), ==, 340);
    g_assert_cmpint(gdk_pixbuf_get_height(p), ==, 204);
    g_assert_cmpint(gdk_pixbuf_get_n_channels(p), ==, 4);
    px = gdk_pixbuf_read_pixels(p);
    g_assert_cmpint(abs((int)px[0] - 37), <=, 5);
    g_assert_cmpint(abs((int)px[1] - 82), <=, 5);
    g_assert_cmpint(abs((int)px[2] - 113), <=, 5);
    g_assert_cmpint(abs((int)px[3] - 128), <=, 5);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_clear_object(&p);

    solid_gray_png(path, 800, 600);
    p = wallpaper_preview(path, NULL, &error);
    g_assert_no_error(error);
    g_assert_nonnull(p);
    g_assert_cmpint(gdk_pixbuf_get_width(p), ==, 293);
    g_assert_cmpint(gdk_pixbuf_get_height(p), ==, 220);
    g_assert_cmpint(gdk_pixbuf_get_n_channels(p), ==, 3);
    px = gdk_pixbuf_read_pixels(p);
    g_assert_cmpint(abs((int)px[0] - 82), <=, 5);
    g_assert_cmpint(abs((int)px[1] - 82), <=, 5);
    g_assert_cmpint(abs((int)px[2] - 82), <=, 5);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_format(gconstpointer data)
{
    const char *format = data;
    g_autofree char *dir = directory(), *path = g_build_filename(dir, "picture", NULL);
    g_autoptr(GdkPixbuf) p = gdk_pixbuf_new(GDK_COLORSPACE_RGB, FALSE, 8, 680, 440);
    gdk_pixbuf_fill(p, 0x255271ff);
    g_autoptr(GError) error = NULL;
    if (!gdk_pixbuf_save(p, path, format, &error, NULL)) {
        g_assert_true(g_error_matches(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_UNSUPPORTED_OPERATION) ||
                      g_error_matches(error, GDK_PIXBUF_ERROR, GDK_PIXBUF_ERROR_UNKNOWN_TYPE));
        g_test_skip("Host does not have this image saver");
    } else {
        assert_preview(path, 340, 220);
        g_assert_cmpint(g_unlink(path), ==, 0);
    }
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

static void test_placeholder(void)
{
    g_autofree char *dir = directory(), *path = g_build_filename(dir, "picture", NULL);
    g_autoptr(GError) error = NULL;
    const char xpm[] = "/* XPM */\nstatic char *p[]={\"1 1 1 1\",\"x c #000000\",\"x\"};";
    g_assert_true(g_file_set_contents(path, xpm, -1, NULL));
    g_assert_null(wallpaper_preview(path, NULL, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error(&error);
    /* Animated WebP retains a raster per frame in the current module. */
    static const guchar animation[] = {
        0x52, 0x49, 0x46, 0x46, 0xaa, 0x00, 0x00, 0x00, 0x57, 0x45, 0x42, 0x50,
        0x56, 0x50, 0x38, 0x58, 0x0a, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
        0x03, 0x00, 0x00, 0x03, 0x00, 0x00, 0x41, 0x4e, 0x49, 0x4d, 0x06, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x4e, 0x4d, 0x46,
        0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00,
        0x00, 0x03, 0x00, 0x00, 0x64, 0x00, 0x00, 0x02, 0x56, 0x50, 0x38, 0x20,
        0x28, 0x00, 0x00, 0x00, 0x30, 0x01, 0x00, 0x9d, 0x01, 0x2a, 0x04, 0x00,
        0x04, 0x00, 0x01, 0x40, 0x26, 0x25, 0x90, 0x00, 0x03, 0x70, 0x00, 0xfe,
        0xf4, 0x88, 0x87, 0xff, 0x6a, 0x7e, 0xf6, 0x7e, 0x13, 0xf4, 0x1f, 0xff,
        0x8b, 0x7e, 0xd1, 0xfd, 0xed, 0xb1, 0x00, 0x00, 0x41, 0x4e, 0x4d, 0x46,
        0x36, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x03, 0x00,
        0x00, 0x03, 0x00, 0x00, 0x64, 0x00, 0x00, 0x00, 0x56, 0x50, 0x38, 0x20,
        0x1e, 0x00, 0x00, 0x00, 0x34, 0x01, 0x00, 0x9d, 0x01, 0x2a, 0x04, 0x00,
        0x04, 0x00, 0x00, 0x00, 0x26, 0x25, 0x9c, 0x00, 0x03, 0x70, 0x00, 0xfe,
        0xfc, 0xcb, 0xe3, 0x88, 0xed, 0x7b, 0x82, 0x00, 0x00, 0x00
    };
    g_assert_true(g_file_set_contents(path, (const char *)animation, sizeof animation, NULL));
    g_assert_null(wallpaper_preview(path, NULL, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error(&error);
    int fd = g_open(path, O_WRONLY, 0);
    g_assert_cmpint(fd, >=, 0);
    g_assert_cmpint(ftruncate(fd, WALLPAPER_PREVIEW_BYTES + 1), ==, 0);
    g_assert_cmpint(close(fd), ==, 0);
    g_assert_null(wallpaper_preview(path, NULL, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_MESSAGE_TOO_LARGE);
    g_clear_error(&error);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(mkfifo(path, 0600), ==, 0);
    g_assert_null(wallpaper_preview(path, NULL, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED);
    g_clear_error(&error);
    g_autoptr(GCancellable) cancel = g_cancellable_new();
    g_cancellable_cancel(cancel);
    g_assert_null(wallpaper_preview(path, cancel, &error));
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

typedef struct {
    GMainLoop *loop;
    guint remaining, succeeded, cancelled, rejected, last;
} Results;

typedef struct {
    Results *results;
    guint index;
} Request;

static void done(GObject *source, GAsyncResult *result, gpointer data)
{
    Request *request = data;
    Results *r = request->results;
    g_autoptr(GError) error = NULL;
    g_autoptr(GdkPixbuf) p = wallpaper_preview_finish(result, &error);
    if (p) {
        g_assert_cmpuint(request->index, >, r->last);
        r->last = request->index;
        r->succeeded++;
    } else if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        r->cancelled++;
    else {
        g_assert_error(error, G_IO_ERROR, G_IO_ERROR_BUSY);
        r->rejected++;
    }
    if (!--r->remaining)
        g_main_loop_quit(r->loop);
}

static void test_queue(void)
{
    g_autofree char *dir = directory(), *path = g_build_filename(dir, "picture.png", NULL);
    solid_png(path, 680, 440);
    g_autoptr(GMainLoop) loop = g_main_loop_new(NULL, FALSE);
    Results results = { .loop = loop, .remaining = WALLPAPER_PREVIEW_QUEUE + 3 };
    Request requests[WALLPAPER_PREVIEW_QUEUE + 3];
    g_autoptr(GCancellable) first = g_cancellable_new(), second = g_cancellable_new();
    /* One worker, a full queue, one rejected. Do not dispatch the active
     * completion yet; cancelling queued work makes a slot for a new job. */
    for (guint i = 0; i < G_N_ELEMENTS(requests) - 1; i++) {
        requests[i] = (Request){ &results, i };
        wallpaper_preview_async(path, i == 0 ? first : i == 1 ? second : NULL, done, &requests[i]);
    }
    g_cancellable_cancel(first);
    g_cancellable_cancel(second);
    guint last = G_N_ELEMENTS(requests) - 1;
    requests[last] = (Request){ &results, last };
    wallpaper_preview_async(path, NULL, done, &requests[last]);
    g_main_loop_run(loop);
    g_assert_cmpuint(results.succeeded, ==, WALLPAPER_PREVIEW_QUEUE);
    g_assert_cmpuint(results.cancelled, ==, 2);
    g_assert_cmpuint(results.rejected, ==, 1);
    g_assert_cmpint(g_unlink(path), ==, 0);
    g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/wallpaper/4k-and-oversize", test_png);
    g_test_add_func("/wallpaper/png-modes", test_png_modes);
    g_test_add_data_func("/wallpaper/jpeg", "jpeg", test_format);
    g_test_add_data_func("/wallpaper/tiff", "tiff", test_format);
    g_test_add_data_func("/wallpaper/webp", "webp", test_format);
    g_test_add_func("/wallpaper/placeholder", test_placeholder);
    g_test_add_func("/wallpaper/queue", test_queue);
    return g_test_run();
}
