/* Screenshots with grim, and small pictures of windows for the taskbar. */
#include "shell.h"
#include "screenshot-file.h"
#include <gio/gunixoutputstream.h>
#include <glib/gstdio.h>

typedef struct { ShotFunc done; gpointer data; char *path; GdkTexture *full; } Shot;

static GtkWindow *chooser;
static Shot *choosing;
static double from_x, from_y, to_x, to_y;
static gboolean dragging;

static void shot_finish(Shot *s, gboolean ok)
{
    if (!ok && s->path)
        g_unlink(s->path); /* only paths we exclusively created */
    s->done(ok ? s->path : NULL, s->data);
    g_free(s->path);
    g_clear_object(&s->full);
    g_free(s);
}

static void on_notification(const char *action, gpointer path)
{
    g_autoptr(GFile) file = g_file_new_for_path(path), dir = g_file_get_parent(file);
    g_autofree char *uri = g_file_get_uri(g_str_equal(action, "folder") ? dir : file);
    g_autoptr(GdkAppLaunchContext) context = gdk_display_get_app_launch_context(gdk_display_get_default());
    if (g_str_equal(action, "delete")) {
        g_file_trash(file, NULL, NULL);
        return;
    }
    g_app_info_launch_default_for_uri(uri, G_APP_LAUNCH_CONTEXT(context), NULL);
}

static void saved(Shot *s)
{
    static const char *const actions[] = { "default", "Open", "open", "Open", "folder", "Show in folder", "delete", "Delete", NULL };
    g_autofree char *name = g_path_get_basename(s->path);
    /* wl-copy keeps serving the picture after this process is done with it. */
    g_autoptr(GFile) file = g_file_new_for_path(s->path);
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_set_stdin_file_path(launcher, s->path);
    g_autoptr(GSubprocess) copy = g_subprocess_launcher_spawn(launcher, NULL, "wl-copy", "--type", "image/png", NULL);
    GtkRecentManager *recent = gtk_recent_manager_get_default();
    g_autofree char *uri = g_file_get_uri(file);
    gtk_recent_manager_add_item(recent, uri);
    notify_send("screenshot", s->path, "Screenshot saved and copied", name, actions, FALSE, on_notification, g_strdup(s->path), g_free);
    shot_finish(s, TRUE);
}

static void failed(Shot *s, const char *why)
{
    notify_send("screenshot", "dialog-error-symbolic", "The screenshot failed", why, NULL, FALSE, NULL, NULL, NULL);
    shot_finish(s, FALSE);
}

static int open_output(Shot *s, GError **error)
{
    const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    g_autofree char *fallback = g_build_filename(g_get_home_dir(), "Pictures", NULL);
    g_autofree char *dir = g_build_filename(pictures ? pictures : fallback, "Screenshots", NULL);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    g_autofree char *stem = g_date_time_format(now, "Screenshot %Y-%m-%d %H-%M-%S");
    return screenshot_file_create(dir, stem, &s->path, error);
}

/* --- Choosing an area ------------------------------------------------------ */

static void chooser_close(void)
{
    if (chooser)
        gtk_window_destroy(chooser);
    chooser = NULL;
    choosing = NULL;
}

static void on_draw(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer data)
{
    double x = MIN(from_x, to_x), y = MIN(from_y, to_y), rw = ABS(to_x - from_x), rh = ABS(to_y - from_y);
    cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
    cairo_rectangle(cr, 0, 0, w, h);
    if (dragging)
        cairo_rectangle(cr, x, y, rw, rh);
    cairo_set_source_rgba(cr, 0.04, 0.05, 0.07, 0.55);
    cairo_fill(cr);
    if (!dragging)
        return;
    GdkRGBA c;
    gdk_rgba_parse(&c, andesite_accent_hex());
    gdk_cairo_set_source_rgba(cr, &c);
    cairo_set_line_width(cr, 2);
    cairo_rectangle(cr, x - 1, y - 1, rw + 2, rh + 2);
    cairo_stroke(cr);
}

typedef struct { Shot *s; int x, y, w, h; } Crop; /* in pixels of the picture */

/* Packing a large picture as PNG takes a second. */
static void crop_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
    Crop *c = data;
    Shot *s = c->s;
    int tw = gdk_texture_get_width(s->full), th = gdk_texture_get_height(s->full);
    int px = c->x, py = c->y, pw = c->w, ph = c->h;
    gsize stride = (gsize)tw * 4;
    guchar *pixels = g_malloc(stride * th);
    gdk_texture_download(s->full, pixels, stride);
    guchar *part = g_malloc((gsize)pw * 4 * ph);
    for (int row = 0; row < ph; row++)
        memcpy(part + (gsize)row * pw * 4, pixels + (gsize)(py + row) * stride + (gsize)px * 4, (gsize)pw * 4);
    g_free(pixels);
    g_autoptr(GBytes) bytes = g_bytes_new_take(part, (gsize)pw * 4 * ph);
    g_autoptr(GdkTexture) out = gdk_memory_texture_new(pw, ph, GDK_MEMORY_DEFAULT, bytes, (gsize)pw * 4);
    g_autoptr(GBytes) png = gdk_texture_save_to_png_bytes(out);
    if (!png) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "The picture could not be encoded.");
        return;
    }
    GError *error = NULL;
    int fd = open_output(s, &error);
    if (fd < 0) {
        g_task_return_error(task, error);
        return;
    }
    g_autoptr(GOutputStream) stream = g_unix_output_stream_new(fd, TRUE);
    gsize size;
    const void *encoded = g_bytes_get_data(png, &size);
    if (!g_output_stream_write_all(stream, encoded, size, NULL, NULL, &error) ||
        !g_output_stream_close(stream, NULL, &error))
        g_task_return_error(task, error);
    else
        g_task_return_boolean(task, TRUE);
}

static void on_cropped(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(GError) error = NULL;
    if (g_task_propagate_boolean(G_TASK(result), &error)) saved(data);
    else failed(data, error->message);
}

static void crop(Shot *s, double x, double y, double w, double h, double shown_w, double shown_h)
{
    int tw = gdk_texture_get_width(s->full), th = gdk_texture_get_height(s->full);
    double sx = tw / shown_w, sy = th / shown_h;
    Crop *c = g_new0(Crop, 1);
    c->s = s;
    c->x = CLAMP((int)(x * sx), 0, tw - 1);
    c->y = CLAMP((int)(y * sy), 0, th - 1);
    c->w = CLAMP((int)(w * sx + 0.5), 1, tw - c->x);
    c->h = CLAMP((int)(h * sy + 0.5), 1, th - c->y);
    g_autoptr(GTask) task = g_task_new(NULL, NULL, on_cropped, s);
    g_task_set_task_data(task, c, g_free);
    g_task_run_in_thread(task, crop_thread);
}

static void drag_begin(GtkGestureDrag *g, double x, double y, GtkWidget *area)
{
    from_x = to_x = x;
    from_y = to_y = y;
    dragging = TRUE;
    gtk_widget_queue_draw(area);
}

static void drag_update(GtkGestureDrag *g, double dx, double dy, GtkWidget *area)
{
    to_x = CLAMP(from_x + dx, 0, gtk_widget_get_width(area));
    to_y = CLAMP(from_y + dy, 0, gtk_widget_get_height(area));
    gtk_widget_queue_draw(area);
}

static void drag_end(GtkGestureDrag *g, double dx, double dy, GtkWidget *area)
{
    double w = ABS(to_x - from_x), h = ABS(to_y - from_y), aw = gtk_widget_get_width(area), ah = gtk_widget_get_height(area);
    dragging = FALSE;
    if (w < 4 || h < 4) { /* a click, not an area */
        gtk_widget_queue_draw(area);
        return;
    }
    Shot *s = choosing;
    chooser_close();
    crop(s, MIN(from_x, to_x), MIN(from_y, to_y), w, h, aw, ah);
}

static gboolean chooser_key(GtkEventControllerKey *c, guint key, guint code, GdkModifierType mods, GtkWidget *area)
{
    Shot *s = choosing;
    double w = gtk_widget_get_width(area), h = gtk_widget_get_height(area);
    if (key == GDK_KEY_Escape) {
        chooser_close();
        shot_finish(s, FALSE);
    } else if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter) {
        chooser_close();
        crop(s, 0, 0, w, h, w, h);
    } else {
        return FALSE;
    }
    return TRUE;
}

static void choose(Shot *s)
{
    choosing = s;
    dragging = FALSE;
    chooser = layer_window_new("screenshot", "Choose what the picture shows", GTK_LAYER_SHELL_LAYER_OVERLAY, NULL);
    for (int e = 0; e < GTK_LAYER_SHELL_EDGE_ENTRY_NUMBER; e++)
        gtk_layer_set_anchor(chooser, e, TRUE);
    gtk_layer_set_exclusive_zone(chooser, -1);
    gtk_layer_set_keyboard_mode(chooser, GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    GtkWidget *overlay = gtk_overlay_new(), *picture = gtk_picture_new_for_paintable(GDK_PAINTABLE(s->full)), *area = gtk_drawing_area_new();
    gtk_picture_set_content_fit(GTK_PICTURE(picture), GTK_CONTENT_FIT_FILL);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), picture);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(area), on_draw, NULL, NULL);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), area);
    GtkWidget *hint = gtk_label_new("Drag over the area to keep.  Enter: whole screen.  Esc: cancel.");
    gtk_widget_add_css_class(hint, "shell-card");
    gtk_widget_add_css_class(hint, "open");
    gtk_widget_add_css_class(hint, "hint");
    gtk_widget_set_halign(hint, GTK_ALIGN_CENTER);
    gtk_widget_set_valign(hint, GTK_ALIGN_START);
    gtk_widget_set_can_target(hint, FALSE);
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), hint);
    GtkGesture *drag = gtk_gesture_drag_new();
    g_signal_connect(drag, "drag-begin", G_CALLBACK(drag_begin), area);
    g_signal_connect(drag, "drag-update", G_CALLBACK(drag_update), area);
    g_signal_connect(drag, "drag-end", G_CALLBACK(drag_end), area);
    gtk_widget_add_controller(area, GTK_EVENT_CONTROLLER(drag));
    GtkEventController *key = gtk_event_controller_key_new();
    g_signal_connect(key, "key-pressed", G_CALLBACK(chooser_key), area);
    gtk_widget_add_controller(GTK_WIDGET(chooser), key);
    gtk_widget_set_cursor_from_name(area, "crosshair");
    gtk_window_set_child(chooser, overlay);
    gtk_window_present(chooser);
}

/* --- Taking it ------------------------------------------------------------ */

static void on_grim(GObject *source, GAsyncResult *result, gpointer data)
{
    Shot *s = data;
    g_autoptr(GError) error = NULL;
    if (!g_subprocess_wait_check_finish(G_SUBPROCESS(source), result, &error)) {
        failed(s, error->message);
        return;
    }
    GStatBuf st;
    if (g_stat(s->path, &st) != 0 || st.st_size == 0)
        failed(s, "No picture was written.");
    else
        saved(s);
}

GdkTexture *texture_shrink(GdkTexture *t, int size)
{
    int w = gdk_texture_get_width(t), h = gdk_texture_get_height(t);
    if (w <= size && h <= size)
        return g_object_ref(t);
    g_autoptr(GdkTextureDownloader) d = gdk_texture_downloader_new(t);
    gdk_texture_downloader_set_format(d, GDK_MEMORY_R8G8B8A8);
    gsize stride;
    g_autoptr(GBytes) bytes = gdk_texture_downloader_download_bytes(d, &stride);
    g_autoptr(GdkPixbuf) full = gdk_pixbuf_new_from_bytes(bytes, GDK_COLORSPACE_RGB, TRUE, 8, w, h, (int)stride);
    double scale = size / (double)MAX(w, h);
    g_autoptr(GdkPixbuf) small = gdk_pixbuf_scale_simple(full, MAX((int)(w * scale), 1), MAX((int)(h * scale), 1), GDK_INTERP_BILINEAR);
    g_autoptr(GBytes) pixels = gdk_pixbuf_read_pixel_bytes(small);
    return gdk_memory_texture_new(gdk_pixbuf_get_width(small), gdk_pixbuf_get_height(small), GDK_MEMORY_R8G8B8A8, pixels,
                                  gdk_pixbuf_get_rowstride(small));
}

static void decode_thread(GTask *task, gpointer source, gpointer png, GCancellable *cancellable)
{
    int size = GPOINTER_TO_INT(g_task_get_source_tag(task));
    GError *error = NULL;
    g_autoptr(GdkTexture) t = gdk_texture_new_from_bytes(png, &error);
    if (t) g_task_return_pointer(task, size ? texture_shrink(t, size) : g_object_ref(t), g_object_unref);
    else g_task_return_error(task, error);
}

/* `png` goes to a thread; `fn` gets the texture, at most `size` pixels wide and high, or as it is with 0. */
static void decode(GBytes *png, int size, GCancellable *cancellable, GAsyncReadyCallback fn, gpointer data)
{
    g_autoptr(GTask) task = g_task_new(NULL, cancellable, fn, data);
    g_task_set_source_tag(task, GINT_TO_POINTER(size));
    g_task_set_task_data(task, g_bytes_ref(png), (GDestroyNotify)g_bytes_unref);
    g_task_run_in_thread(task, decode_thread);
}

static void on_area_decoded(GObject *source, GAsyncResult *result, gpointer data)
{
    Shot *s = data;
    g_autoptr(GError) error = NULL;
    s->full = g_task_propagate_pointer(G_TASK(result), &error);
    if (!s->full) failed(s, error->message);
    else if (chooser) shot_finish(s, FALSE);
    else choose(s);
}

static void on_area(GObject *source, GAsyncResult *result, gpointer data)
{
    Shot *s = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GBytes) png = NULL;
    if (!g_subprocess_communicate_finish(G_SUBPROCESS(source), result, &png, NULL, &error) ||
        !g_subprocess_wait_check(G_SUBPROCESS(source), NULL, &error)) {
        failed(s, error->message);
        return;
    }
    decode(png, 0, NULL, on_area_decoded, s);
}

void screenshot_take(const char *mode, ShotFunc done, gpointer data)
{
    Shot *s = g_new0(Shot, 1);
    s->done = done;
    s->data = data;
    const char *window = NULL;
    if (g_str_equal(mode, "window")) {
        GListModel *list = windows_list();
        for (guint i = 0; i < g_list_model_get_n_items(list); i++) {
            g_autoptr(ShellWindow) w = g_list_model_get_item(list, i);
            if (shell_window_is_active(w))
                window = shell_window_identifier(w);
        }
        if (!window)
            mode = "area"; /* the compositor cannot take single windows */
    }
    if (lock_is_locked()) {
        shot_finish(s, FALSE);
        return;
    }
    g_autoptr(GError) error = NULL;
    /* The complete area preview stays in memory, even if cancelled. For a
     * whole screen or window, let grim stream straight to our exclusive fd. */
    gboolean area = g_str_equal(mode, "area");
    g_autoptr(GSubprocessLauncher) launcher = g_subprocess_launcher_new(area ? G_SUBPROCESS_FLAGS_STDOUT_PIPE : G_SUBPROCESS_FLAGS_NONE);
    if (!area) {
        int fd = open_output(s, &error);
        if (fd < 0) {
            failed(s, error->message);
            return;
        }
        g_subprocess_launcher_take_stdout_fd(launcher, fd);
    }
    g_autoptr(GSubprocess) p = window
        ? g_subprocess_launcher_spawn(launcher, &error, "grim", "-T", window, "-", NULL)
        : area ? g_subprocess_launcher_spawn(launcher, &error, "grim", "-l", "0", "-", NULL) /* nobody keeps this one: do not pack it */
        : g_subprocess_launcher_spawn(launcher, &error, "grim", "-", NULL);
    if (!p) {
        failed(s, error->message);
        return;
    }
    if (area)
        g_subprocess_communicate_async(p, NULL, NULL, on_area, s);
    else
        g_subprocess_wait_check_async(p, NULL, on_grim, s);
}

typedef struct { ThumbnailFunc fn; gpointer data; GCancellable *cancellable; int size; } Thumb;

static void thumb_free(Thumb *t)
{
    g_clear_object(&t->cancellable);
    g_free(t);
}
G_DEFINE_AUTOPTR_CLEANUP_FUNC(Thumb, thumb_free)

static void on_thumb_decoded(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(Thumb) t = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(GdkTexture) texture = g_task_propagate_pointer(G_TASK(result), &error);
    if (!g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED))
        t->fn(texture, t->data);
}

static void on_thumb(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autoptr(Thumb) t = data;
    g_autoptr(GBytes) out = NULL;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_communicate_finish(G_SUBPROCESS(source), result, &out, NULL, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_subprocess_force_exit(G_SUBPROCESS(source));
        return; /* the receiver is gone */
    }
    if (ok && out && g_bytes_get_size(out)) {
        decode(out, t->size, t->cancellable, on_thumb_decoded, t);
        g_steal_pointer(&t);
    } else {
        t->fn(NULL, t->data);
    }
}

void screenshot_window(ShellWindow *window, int size, GCancellable *cancellable, ThumbnailFunc fn, gpointer data)
{
    const char *id = shell_window_identifier(window);
    g_autoptr(GSubprocess) p = id && !shell_window_is_minimized(window)
        ? g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "grim", "-T", id, "-l", "0", "-", NULL) : NULL;
    if (!p) {
        fn(NULL, data);
        return;
    }
    Thumb *t = g_new0(Thumb, 1);
    *t = (Thumb){ fn, data, cancellable ? g_object_ref(cancellable) : NULL, size };
    g_subprocess_communicate_async(p, NULL, cancellable, on_thumb, t);
}
