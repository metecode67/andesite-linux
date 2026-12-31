/* Screenshots with grim, and small pictures of windows for the taskbar. */
#include "shell.h"
#include "screenshot-file.h"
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

static void output_dir_stem(char **dir, char **stem)
{
    const char *pictures = g_get_user_special_dir(G_USER_DIRECTORY_PICTURES);
    g_autofree char *fallback = g_build_filename(g_get_home_dir(), "Pictures", NULL);
    *dir = g_build_filename(pictures ? pictures : fallback, "Screenshots", NULL);
    g_autoptr(GDateTime) now = g_date_time_new_now_local();
    *stem = g_date_time_format(now, "Screenshot %Y-%m-%d %H-%M-%S");
}

static int open_output(Shot *s, GError **error)
{
    g_autofree char *dir = NULL, *stem = NULL;
    output_dir_stem(&dir, &stem);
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

typedef struct { GdkTexture *full; int px, py, pw, ph; char *dir, *stem; } Crop;

static void crop_free(gpointer data)
{
    Crop *job = data;
    g_clear_object(&job->full);
    g_free(job->dir);
    g_free(job->stem);
    g_free(job);
}

static void crop_thread(GTask *task, gpointer source, gpointer data, GCancellable *c)
{
    Crop *job = data;
    int tw = gdk_texture_get_width(job->full), th = gdk_texture_get_height(job->full);
    gsize stride = (gsize)tw * 4;
    guchar *pixels = g_malloc(stride * th);
    gdk_texture_download(job->full, pixels, stride);
    guchar *part = g_malloc((gsize)job->pw * 4 * job->ph);
    for (int row = 0; row < job->ph; row++)
        memcpy(part + (gsize)row * job->pw * 4, pixels + (gsize)(job->py + row) * stride + (gsize)job->px * 4, (gsize)job->pw * 4);
    g_free(pixels);
    g_autoptr(GBytes) bytes = g_bytes_new_take(part, (gsize)job->pw * 4 * job->ph);
    g_autoptr(GdkTexture) out = gdk_memory_texture_new(job->pw, job->ph, GDK_MEMORY_DEFAULT, bytes, (gsize)job->pw * 4);
    g_autoptr(GBytes) png = gdk_texture_save_to_png_bytes(out);
    if (!png) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "The picture could not be encoded.");
        return;
    }
    char *path = NULL;
    g_autoptr(GError) error = NULL;
    if (!screenshot_file_write(job->dir, job->stem, png, &path, &error)) {
        g_task_return_error(task, g_steal_pointer(&error));
        return;
    }
    g_task_return_pointer(task, path, g_free);
}

static void on_cropped(GObject *source, GAsyncResult *result, gpointer data)
{
    Shot *s = data;
    g_autoptr(GError) error = NULL;
    char *path = g_task_propagate_pointer(G_TASK(result), &error);
    if (!path) {
        failed(s, error ? error->message : "The picture could not be saved.");
        return;
    }
    s->path = path;
    saved(s);
}

static void crop(Shot *s, double x, double y, double w, double h, double shown_w, double shown_h)
{
    int tw = gdk_texture_get_width(s->full), th = gdk_texture_get_height(s->full);
    double sx = tw / shown_w, sy = th / shown_h;
    Crop *job = g_new0(Crop, 1);
    job->full = g_object_ref(s->full);
    job->px = CLAMP((int)(x * sx), 0, tw - 1);
    job->py = CLAMP((int)(y * sy), 0, th - 1);
    job->pw = CLAMP((int)(w * sx + 0.5), 1, tw - job->px);
    job->ph = CLAMP((int)(h * sy + 0.5), 1, th - job->py);
    output_dir_stem(&job->dir, &job->stem);
    g_autoptr(GTask) task = g_task_new(NULL, NULL, on_cropped, s);
    g_task_set_task_data(task, job, crop_free);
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

static void on_decoded(GObject *source, GAsyncResult *result, gpointer data)
{
    Shot *s = data;
    g_autoptr(GError) error = NULL;
    GdkTexture *texture = g_task_propagate_pointer(G_TASK(result), &error);
    if (!texture) {
        failed(s, error ? error->message : "The picture could not be decoded.");
        return;
    }
    s->full = texture;
    if (chooser)
        shot_finish(s, FALSE);
    else
        choose(s);
}

static void decode_thread(GTask *task, gpointer source, gpointer data, GCancellable *c)
{
    GBytes *png = data;
    g_autoptr(GError) error = NULL;
    GdkTexture *texture = gdk_texture_new_from_bytes(png, &error);
    if (texture)
        g_task_return_pointer(task, texture, g_object_unref);
    else
        g_task_return_error(task, g_steal_pointer(&error));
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
    if (chooser) {
        shot_finish(s, FALSE);
        return;
    }
    g_autoptr(GTask) task = g_task_new(NULL, NULL, on_decoded, s);
    g_task_set_task_data(task, g_steal_pointer(&png), (GDestroyNotify)g_bytes_unref);
    g_task_run_in_thread(task, decode_thread);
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

typedef struct { ThumbnailFunc fn; gpointer data; } Thumb;

static void on_thumb(GObject *source, GAsyncResult *result, gpointer data)
{
    g_autofree Thumb *t = data;
    g_autoptr(GBytes) out = NULL;
    g_autoptr(GError) error = NULL;
    gboolean ok = g_subprocess_communicate_finish(G_SUBPROCESS(source), result, &out, NULL, &error);
    if (g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
        g_subprocess_force_exit(G_SUBPROCESS(source));
        return; /* the receiver is gone */
    }
    g_autoptr(GdkTexture) texture = ok && out && g_bytes_get_size(out) ? gdk_texture_new_from_bytes(out, NULL) : NULL;
    t->fn(texture, t->data);
}

void screenshot_window(ShellWindow *window, GCancellable *cancellable, ThumbnailFunc fn, gpointer data)
{
    const char *id = shell_window_identifier(window);
    g_autoptr(GSubprocess) p = id && !shell_window_is_minimized(window)
        ? g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL, "grim", "-T", id, "-l", "0", "-", NULL) : NULL;
    if (!p) {
        fn(NULL, data);
        return;
    }
    Thumb *t = g_new0(Thumb, 1);
    *t = (Thumb){ fn, data };
    g_subprocess_communicate_async(p, NULL, cancellable, on_thumb, t);
}
