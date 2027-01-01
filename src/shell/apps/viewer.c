/* Andesite Image Viewer. */
#include "andesite.h"
#include <math.h>
#include <string.h>

/* --- Canvas: draws one texture with zoom, pan and rotation ---------------- */

#define TYPE_CANVAS (canvas_get_type())
G_DECLARE_FINAL_TYPE(Canvas, canvas, VIEWER, CANVAS, GtkWidget)
struct _Canvas {
  GtkWidget parent_instance;
  GdkTexture *texture;
  int turns;            /* quarter turns clockwise */
  double zoom;          /* 0: fit the window */
  double x, y;          /* offset of the picture's centre from the middle */
  double start_zoom, start_x, start_y, px, py;
  gboolean pointer_inside;
  void (*changed)(gpointer);
  gpointer data;
};
G_DEFINE_FINAL_TYPE(Canvas, canvas, GTK_TYPE_WIDGET)

static void picture_size(Canvas *c, double *w, double *h)
{
  double scale = gtk_widget_get_scale_factor(GTK_WIDGET(c));
  *w = c->texture ? gdk_texture_get_width(c->texture) / scale : 1;
  *h = c->texture ? gdk_texture_get_height(c->texture) / scale : 1;
  if (c->turns & 1) {
    double t = *w;
    *w = *h;
    *h = t;
  }
}

static double fit_zoom(Canvas *c)
{
  double w, h;
  picture_size(c, &w, &h);
  double z = MIN(gtk_widget_get_width(GTK_WIDGET(c)) / w, gtk_widget_get_height(GTK_WIDGET(c)) / h);
  return z > 1 || z <= 0 ? 1 : z;   /* small pictures are not blown up */
}

static double canvas_zoom(Canvas *c) { return c->zoom ? c->zoom : fit_zoom(c); }

static void keep_inside(Canvas *c)
{
  double w, h, z = canvas_zoom(c);
  picture_size(c, &w, &h);
  double mx = MAX(0, (w * z - gtk_widget_get_width(GTK_WIDGET(c))) / 2), my = MAX(0, (h * z - gtk_widget_get_height(GTK_WIDGET(c))) / 2);
  c->x = CLAMP(c->x, -mx, mx);
  c->y = CLAMP(c->y, -my, my);
}

static void canvas_set_zoom(Canvas *c, double zoom, double px, double py)
{
  double old = canvas_zoom(c);
  zoom = zoom ? CLAMP(zoom, MIN(0.02, fit_zoom(c)), 40) : 0;
  c->zoom = zoom;
  if (zoom) {
    /* the point under the pointer stays where it is */
    double cx = px - gtk_widget_get_width(GTK_WIDGET(c)) / 2.0, cy = py - gtk_widget_get_height(GTK_WIDGET(c)) / 2.0;
    c->x = cx - (cx - c->x) * zoom / old;
    c->y = cy - (cy - c->y) * zoom / old;
  } else {
    c->x = c->y = 0;
  }
  keep_inside(c);
  gtk_widget_queue_draw(GTK_WIDGET(c));
  c->changed(c->data);
}

static void canvas_set_texture(Canvas *c, GdkTexture *t, gboolean reset)
{
  g_set_object(&c->texture, t);
  if (reset) {
    c->turns = 0;
    c->zoom = c->x = c->y = 0;
  }
  gtk_widget_queue_draw(GTK_WIDGET(c));
}

static void canvas_snapshot(GtkWidget *w, GtkSnapshot *s)
{
  Canvas *c = VIEWER_CANVAS(w);
  int width = gtk_widget_get_width(w), height = gtk_widget_get_height(w);
  if (!c->texture)
    return;
  double z = canvas_zoom(c), scale = gtk_widget_get_scale_factor(w);
  double tw = gdk_texture_get_width(c->texture) / scale * z, th = gdk_texture_get_height(c->texture) / scale * z;
  keep_inside(c);
  gtk_snapshot_push_clip(s, &GRAPHENE_RECT_INIT(0, 0, width, height));
  gtk_snapshot_translate(s, &GRAPHENE_POINT_INIT(round(width / 2.0 + c->x), round(height / 2.0 + c->y)));
  gtk_snapshot_rotate(s, 90 * c->turns);
  gtk_snapshot_append_scaled_texture(s, c->texture, z > 2 ? GSK_SCALING_FILTER_NEAREST : GSK_SCALING_FILTER_TRILINEAR,
                                     &GRAPHENE_RECT_INIT(-tw / 2, -th / 2, tw, th));
  gtk_snapshot_pop(s);
}

static void canvas_dispose(GObject *o)
{
  g_clear_object(&VIEWER_CANVAS(o)->texture);
  G_OBJECT_CLASS(canvas_parent_class)->dispose(o);
}

static void canvas_resized(GtkWidget *w, int width, int height, int baseline) { VIEWER_CANVAS(w)->changed(VIEWER_CANVAS(w)->data); }

static void canvas_class_init(CanvasClass *k)
{
  G_OBJECT_CLASS(k)->dispose = canvas_dispose;
  GTK_WIDGET_CLASS(k)->snapshot = canvas_snapshot;
  GTK_WIDGET_CLASS(k)->size_allocate = canvas_resized;
}

static void on_motion(GtkEventControllerMotion *m, double x, double y, gpointer data)
{
  Canvas *c = data;
  c->px = x;
  c->py = y;
  c->pointer_inside = TRUE;
}

static void on_leave(GtkEventControllerMotion *m, gpointer data)
{
  Canvas *c = data;
  c->pointer_inside = FALSE;
}

/* Zoom around the pointer, or around the middle before the pointer has ever
 * entered (for example when the viewer opens under a still mouse wheel). */
static void zoom_at_pointer(Canvas *c, double factor)
{
  double x = c->pointer_inside ? c->px : gtk_widget_get_width(GTK_WIDGET(c)) / 2.0;
  double y = c->pointer_inside ? c->py : gtk_widget_get_height(GTK_WIDGET(c)) / 2.0;
  canvas_set_zoom(c, canvas_zoom(c) * factor, x, y);
}

static gboolean on_scroll(GtkEventControllerScroll *s, double dx, double dy, gpointer data)
{
  Canvas *c = data;
  if (gtk_event_controller_scroll_get_unit(s) == GDK_SCROLL_UNIT_SURFACE &&
      !(gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(s)) & GDK_CONTROL_MASK)) {
    c->x -= dx; /* two fingers on a touchpad move the picture */
    c->y -= dy;
    keep_inside(c);
    gtk_widget_queue_draw(GTK_WIDGET(c));
    return TRUE;
  }
  zoom_at_pointer(c, pow(1.2, -CLAMP(dy, -3, 3)));
  return TRUE;
}

static void on_drag_begin(GtkGestureDrag *g, double x, double y, gpointer data)
{
  Canvas *c = data;
  c->start_x = c->x;
  c->start_y = c->y;
}
static void on_drag(GtkGestureDrag *g, double dx, double dy, gpointer data)
{
  Canvas *c = data;
  c->x = c->start_x + dx;
  c->y = c->start_y + dy;
  keep_inside(c);
  gtk_widget_queue_draw(GTK_WIDGET(c));
}
static void on_pinch_begin(GtkGesture *g, GdkEventSequence *s, gpointer data) { VIEWER_CANVAS(data)->start_zoom = canvas_zoom(data); }
static void on_pinch(GtkGestureZoom *g, double scale, gpointer data)
{
  double x = 0, y = 0;
  gtk_gesture_get_bounding_box_center(GTK_GESTURE(g), &x, &y);
  canvas_set_zoom(data, VIEWER_CANVAS(data)->start_zoom * scale, x, y);
}

static void canvas_init(Canvas *c)
{
  GtkEventController *m = gtk_event_controller_motion_new(), *s = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_BOTH_AXES);
  GtkGesture *d = gtk_gesture_drag_new(), *z = gtk_gesture_zoom_new();
  g_signal_connect(m, "motion", G_CALLBACK(on_motion), c);
  g_signal_connect(m, "enter", G_CALLBACK(on_motion), c);
  g_signal_connect(m, "leave", G_CALLBACK(on_leave), c);
  g_signal_connect(s, "scroll", G_CALLBACK(on_scroll), c);
  g_signal_connect(d, "drag-begin", G_CALLBACK(on_drag_begin), c);
  g_signal_connect(d, "drag-update", G_CALLBACK(on_drag), c);
  g_signal_connect(z, "begin", G_CALLBACK(on_pinch_begin), c);
  g_signal_connect(z, "scale-changed", G_CALLBACK(on_pinch), c);
  gtk_widget_add_controller(GTK_WIDGET(c), m);
  gtk_widget_add_controller(GTK_WIDGET(c), s);
  gtk_widget_add_controller(GTK_WIDGET(c), GTK_EVENT_CONTROLLER(d));
  gtk_widget_add_controller(GTK_WIDGET(c), GTK_EVENT_CONTROLLER(z));
}

/* --- Window -------------------------------------------------------------- */

typedef struct {
  GtkWidget *window, *stack, *view, *status, *previous, *next, *title, *header;
  Canvas *canvas;
  GFile *file, *folder;
  GPtrArray *files;               /* basenames of the pictures in folder */
  int index;
  gint64 pending_steps;
  GCancellable *loading, *listing, *trashing;
  GdkPixbufAnimationIter *animation;
  guint frame;
  gboolean animation_visible, destroyed;
} Viewer;

typedef struct { GdkTexture *texture; GdkPixbufAnimation *animation; } Loaded;
static void loaded_free(gpointer p)
{
  Loaded *l = p;
  g_clear_object(&l->texture);
  g_clear_object(&l->animation);
  g_free(l);
}

/* The old picture stays visible while its replacement is decoded. */
static void sync_trash(Viewer *v)
{
  GAction *action = g_action_map_lookup_action(G_ACTION_MAP(v->window), "trash");
  g_simple_action_set_enabled(G_SIMPLE_ACTION(action), v->file && !v->loading && !v->trashing);
}

static void set_title(Viewer *v, const char *name)
{
  adw_window_title_set_title(ADW_WINDOW_TITLE(v->title), name);
  gtk_window_set_title(GTK_WINDOW(v->window), name);
}

static void update(gpointer data)
{
  Viewer *v = data;
  Canvas *c = v->canvas;
  gboolean many = v->files && v->files->len > 1;
  gtk_widget_set_visible(v->previous, many);
  gtk_widget_set_visible(v->next, many);
  if (v->loading || !v->file || !c->texture)
    return;
  g_autofree char *name = g_file_get_basename(v->file), *shown = g_filename_display_name(name);
  int width = gdk_texture_get_width(c->texture), height = gdk_texture_get_height(c->texture);
  if (c->turns & 1) {
    int swapped = width;
    width = height;
    height = swapped;
  }
  g_autofree char *info = g_strdup_printf("%d × %d, %.0f %%", width, height, canvas_zoom(c) * 100);
  g_autofree char *place = many && v->index >= 0 ? g_strdup_printf("%s, %d of %u", info, v->index + 1, v->files->len) : g_strdup(info);
  set_title(v, shown);
  adw_window_title_set_subtitle(ADW_WINDOW_TITLE(v->title), place);
}

/* A frame needs an immutable snapshot when the animation iterator may reuse its pixels.
 * A static pixbuf is never changed, so its texture can share the pixels instead of copying them. */
static GdkTexture *frame_texture(GdkPixbuf *p, gboolean copy)
{
  GdkMemoryFormat format = gdk_pixbuf_get_has_alpha(p) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8;
  GBytes *pixels;
  if (copy) {
    pixels = gdk_pixbuf_read_pixel_bytes(p);
  } else {
    pixels = g_bytes_new_with_free_func(gdk_pixbuf_read_pixels(p), gdk_pixbuf_get_byte_length(p),
                                        (GDestroyNotify)g_object_unref, g_object_ref(p));
  }
  g_autoptr(GBytes) hold = pixels;
  return gdk_memory_texture_new(gdk_pixbuf_get_width(p), gdk_pixbuf_get_height(p),
                                format, hold, gdk_pixbuf_get_rowstride(p));
}

static gboolean next_frame(gpointer data);

/* Andesite builds GdkPixbuf with the GIF loader and without glycin. Keep
 * the deprecated animation API confined to decoding and advancing frames. */
G_GNUC_BEGIN_IGNORE_DEPRECATIONS
static void show_frame(Viewer *v, GdkPixbufAnimation *first)
{
  if (first)
    v->animation = gdk_pixbuf_animation_get_iter(first, NULL);
  if (first || gdk_pixbuf_animation_iter_advance(v->animation, NULL)) {
    g_autoptr(GdkTexture) t = frame_texture(gdk_pixbuf_animation_iter_get_pixbuf(v->animation), TRUE);
    canvas_set_texture(v->canvas, t, first != NULL);
  }
  int delay = gdk_pixbuf_animation_iter_get_delay_time(v->animation);
  if (delay >= 0 && v->animation_visible)
    v->frame = g_timeout_add(MAX(delay, 20), next_frame, v);
}
G_GNUC_END_IGNORE_DEPRECATIONS

static gboolean next_frame(gpointer data)
{
  Viewer *v = data;
  v->frame = 0;
  show_frame(v, NULL);
  return G_SOURCE_REMOVE;
}

/* GTK may keep a minimized or occluded window mapped. Use both the canvas
 * mapping and the compositor's suspension state; never poll visibility. */
static void set_animation_visible(Viewer *v, gboolean visible)
{
  if (visible == v->animation_visible)
    return;
  v->animation_visible = visible;
  if (!visible)
    g_clear_handle_id(&v->frame, g_source_remove);
  else if (v->animation)
    show_frame(v, NULL); /* catch up to the iterator's clock, skipping unseen frames */
}

static void on_canvas_map(GtkWidget *w, gpointer data)
{
  Viewer *v = data;
  set_animation_visible(v, !gtk_window_is_suspended(GTK_WINDOW(v->window)));
}

static void on_canvas_unmap(GtkWidget *w, gpointer data)
{
  set_animation_visible(data, FALSE);
}

static void on_suspended(GObject *w, GParamSpec *p, gpointer data)
{
  Viewer *v = data;
  set_animation_visible(v, gtk_widget_get_mapped(GTK_WIDGET(v->canvas)) &&
                           !gtk_window_is_suspended(GTK_WINDOW(w)));
}

static void stop(Viewer *v)
{
  if (v->loading)
    g_cancellable_cancel(v->loading);
  g_clear_object(&v->loading);
  g_clear_handle_id(&v->frame, g_source_remove);
  g_clear_object(&v->animation);
}

/* Keep the peak near a few hundred megabytes even for RGBA pictures and a 2 GiB desktop. */
#define MAX_IMAGE_PIXELS (128 * 1000 * 1000LL)
/* The desktop renderer needs another RGBA surface for what it draws; keep that surface modest too. */
#define MAX_DISPLAY_PIXELS (10 * 1000 * 1000LL)

static gboolean display_size(int w, int h, int *out_w, int *out_h)
{
  if ((gint64)w * h <= MAX_DISPLAY_PIXELS) {
    *out_w = w;
    *out_h = h;
    return FALSE;
  }
  double scale = sqrt((double)MAX_DISPLAY_PIXELS / ((double)w * (double)h));
  *out_w = MAX(1, (int)(w * scale));
  *out_h = MAX(1, (int)(h * scale));
  return TRUE;
}

typedef struct {
  const guint8 *src;
  guint8 *dst;
  int sw, sh, sstride, n, dw, dh, dstride, y0, y1;
  const guint32 *x0, *x1;
  const guint16 *xf;
  GCancellable *cancel;
} ScalePart;

/* Bilinear downsampling, split across two worker threads. */
static gpointer scale_rows(gpointer data)
{
  ScalePart *p = data;
  const guint8 *src = p->src;
  guint8 *dst = p->dst;
  const guint32 *x0 = p->x0, *x1 = p->x1;
  const guint16 *xf = p->xf;
  int sh = p->sh, sstride = p->sstride, n = p->n, dw = p->dw, dh = p->dh, dstride = p->dstride;
  double yscale = (double)sh / dh;
  for (int y = p->y0; y < p->y1; y++) {
    double sy = (y + 0.5) * yscale - 0.5;
    int ya = sy <= 0 ? 0 : (int)sy, yb = MIN(ya + 1, sh - 1);
    double fy = sy <= 0 ? 0 : sy - floor(sy);
    if (sy >= sh - 1) { ya = yb = sh - 1; fy = 0; }
    guint32 wy = (guint32)(fy * 256.0 + 0.5), wy0 = 256 - wy;
    const guint8 *r0 = src + (gsize)ya * sstride, *r1 = src + (gsize)yb * sstride;
    guint8 *out = dst + (gsize)y * dstride;
    /* Very wide pictures can have long individual rows; check between
     * chunks, not each pixel in the hot interpolation loop. */
    for (int start = 0; start < dw;) {
      if (g_cancellable_is_cancelled(p->cancel))
        return NULL;
      int end = start + MIN(4096, dw - start);
      for (int x = start; x < end; x++, out += n) {
        guint32 wx = xf[x], wx0 = 256 - wx;
        const guint8 *a0 = r0 + x0[x] * n, *a1 = r0 + x1[x] * n;
        const guint8 *b0 = r1 + x0[x] * n, *b1 = r1 + x1[x] * n;
        if (n == 4) {
          for (int c = 0; c < 4; c++) {
            guint32 top = (guint32)a0[c] * wx0 + (guint32)a1[c] * wx;
            guint32 bot = (guint32)b0[c] * wx0 + (guint32)b1[c] * wx;
            out[c] = (guint8)((top * wy0 + bot * wy + 32768) >> 16);
          }
        } else {
          for (int c = 0; c < 3; c++) {
            guint32 top = (guint32)a0[c] * wx0 + (guint32)a1[c] * wx;
            guint32 bot = (guint32)b0[c] * wx0 + (guint32)b1[c] * wx;
            out[c] = (guint8)((top * wy0 + bot * wy + 32768) >> 16);
          }
        }
      }
      start = end;
    }
  }
  return NULL;
}

static GdkPixbuf *scale_for_display(GdkPixbuf *src, int dw, int dh, GCancellable *cancel)
{
  if (g_cancellable_is_cancelled(cancel))
    return NULL;
  int sw = gdk_pixbuf_get_width(src), sh = gdk_pixbuf_get_height(src), n = gdk_pixbuf_get_n_channels(src);
  g_autoptr(GdkPixbuf) dst = gdk_pixbuf_new(GDK_COLORSPACE_RGB, gdk_pixbuf_get_has_alpha(src), 8, dw, dh);
  if (!dst)
    return NULL;
  g_autofree guint32 *x0 = g_new(guint32, dw), *x1 = g_new(guint32, dw);
  g_autofree guint16 *xf = g_new(guint16, dw);
  double xscale = (double)sw / dw;
  for (int x = 0; x < dw; x++) {
    if ((x & 4095) == 0 && g_cancellable_is_cancelled(cancel))
      return NULL;
    double sx = (x + 0.5) * xscale - 0.5;
    int a = sx <= 0 ? 0 : (int)sx, b = MIN(a + 1, sw - 1);
    double f = sx <= 0 ? 0 : sx - floor(sx);
    if (sx >= sw - 1) { a = b = sw - 1; f = 0; }
    x0[x] = a; x1[x] = b; xf[x] = (guint16)(f * 256.0 + 0.5);
  }
  int mid = dh / 2;
  ScalePart parts[2] = {
    { gdk_pixbuf_read_pixels(src), gdk_pixbuf_get_pixels(dst), sw, sh, gdk_pixbuf_get_rowstride(src), n, dw, dh,
      gdk_pixbuf_get_rowstride(dst), 0, mid, x0, x1, xf, cancel },
    { gdk_pixbuf_read_pixels(src), gdk_pixbuf_get_pixels(dst), sw, sh, gdk_pixbuf_get_rowstride(src), n, dw, dh,
      gdk_pixbuf_get_rowstride(dst), mid, dh, x0, x1, xf, cancel },
  };
  if (dh < 64) {
    scale_rows(&parts[0]);
    parts[1].y0 = mid;
    scale_rows(&parts[1]);
  } else {
    GThread *threads[2] = { g_thread_new("picture-scale", scale_rows, &parts[0]),
                            g_thread_new("picture-scale", scale_rows, &parts[1]) };
    for (int i = 0; i < 2; i++)
      g_thread_join(threads[i]);
  }
  if (g_cancellable_is_cancelled(cancel))
    return NULL;
  return g_steal_pointer(&dst);
}

/* Some loaders (notably TIFF) learn the dimensions only when closing. Even
 * a cancelled stream must be closed, so ask the loader to skip raster
 * allocation if it has not already started. Like get_file_info(), this is
 * best effort: it cannot interrupt a decoder already inside a raster. */
static void cancel_before_pixels(GdkPixbufLoader *loader, int width, int height, GCancellable *cancel)
{
  if (g_cancellable_is_cancelled(cancel))
    gdk_pixbuf_loader_set_size(loader, 0, 0);
}

/* Decode incrementally so cancelling a superseded picture stops its work and frees its buffers. */
static gboolean load_with_loader(GFile *file, const char *path, Loaded *l, GError **error, GCancellable *cancel)
{
  int w = 0, h = 0;
  if (g_cancellable_set_error_if_cancelled(cancel, error))
    return FALSE;
  if (gdk_pixbuf_get_file_info(path, &w, &h) && (gint64)w * h > MAX_IMAGE_PIXELS) {
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_NO_SPACE, "This picture is too large (%d × %d)", w, h);
    return FALSE;
  }
  g_autoptr(GInputStream) in = G_INPUT_STREAM(g_file_read(file, cancel, error));
  if (!in)
    return FALSE;
  g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new();
  g_signal_connect(loader, "size-prepared", G_CALLBACK(cancel_before_pixels), cancel);
  guchar buf[32768];
  for (;;) {
    gssize n = g_input_stream_read(in, buf, sizeof buf, cancel, error);
    if (n < 0) {
      gdk_pixbuf_loader_close(loader, NULL);
      return FALSE;
    }
    if (n == 0)
      break;
    if (g_cancellable_set_error_if_cancelled(cancel, error)) {
      gdk_pixbuf_loader_close(loader, NULL);
      return FALSE;
    }
    if (!gdk_pixbuf_loader_write(loader, buf, n, error)) {
      gdk_pixbuf_loader_close(loader, NULL);
      return FALSE;
    }
  }
  if (!gdk_pixbuf_loader_close(loader, error))
    return FALSE;
  if (g_cancellable_set_error_if_cancelled(cancel, error))
    return FALSE;
  G_GNUC_BEGIN_IGNORE_DEPRECATIONS
  GdkPixbufAnimation *a = gdk_pixbuf_loader_get_animation(loader);
  if (a && !gdk_pixbuf_animation_is_static_image(a)) {
    l->animation = g_object_ref(a);
    return TRUE;
  }
  GdkPixbuf *p = a ? gdk_pixbuf_animation_get_static_image(a) : gdk_pixbuf_loader_get_pixbuf(loader);
  G_GNUC_END_IGNORE_DEPRECATIONS
  if (!p) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "This picture cannot be shown");
    return FALSE;
  }
  g_autoptr(GdkPixbuf) oriented = gdk_pixbuf_apply_embedded_orientation(p);
  if (!oriented) {
    g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_FAILED, "This picture cannot be shown");
    return FALSE;
  }
  if (g_cancellable_set_error_if_cancelled(cancel, error))
    return FALSE;
  int shown_w, shown_h;
  g_autoptr(GdkPixbuf) reduced = NULL;
  if (display_size(gdk_pixbuf_get_width(oriented), gdk_pixbuf_get_height(oriented), &shown_w, &shown_h))
    reduced = scale_for_display(oriented, shown_w, shown_h, cancel);
  if (g_cancellable_set_error_if_cancelled(cancel, error))
    return FALSE;
  l->texture = frame_texture(reduced ? reduced : oriented, FALSE);
  return TRUE;
}

static void load_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  g_autofree char *path = g_file_get_path(data);
  Loaded *l = g_new0(Loaded, 1);
  GError *e = NULL;
  if (!path) {
    loaded_free(l);
    g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED, "Only pictures on this computer can be shown");
    return;
  }
  if (!load_with_loader(data, path, l, &e, cancel)) {
    gboolean cancelled = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED);
    gboolean too_large = g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NO_SPACE);
    loaded_free(l);
    if (cancelled || g_cancellable_is_cancelled(cancel)) {
      if (!g_task_return_error_if_cancelled(task))
        g_task_return_error(task, g_steal_pointer(&e));
      g_clear_error(&e);
      return;
    }
    if (too_large) {
      g_task_return_error(task, e);
      return;
    }
    /* Formats that only GTK knows. */
    l = g_new0(Loaded, 1);
    GError *second = NULL;
    if (g_cancellable_set_error_if_cancelled(cancel, &second)) {
      loaded_free(l);
      g_clear_error(&e);
      g_task_return_error(task, second);
      return;
    }
    l->texture = gdk_texture_new_from_file(data, &second);
    g_clear_error(&second);
    if (l->texture) {
      g_clear_error(&e);
      if (g_cancellable_set_error_if_cancelled(cancel, &second)) {
        loaded_free(l);
        g_clear_error(&e);
        g_task_return_error(task, second);
        return;
      }
    }
  }
  if (e) {
    loaded_free(l);
    g_task_return_error(task, e);
  } else {
    g_task_return_pointer(task, l, loaded_free);
  }
}

static void on_loaded(GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr(GError) e = NULL;
  Loaded *l = g_task_propagate_pointer(G_TASK(res), &e);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  Viewer *v = data;
  g_clear_object(&v->loading);
  if (!l) {
    canvas_set_texture(v->canvas, NULL, TRUE);
    adw_status_page_set_icon_name(ADW_STATUS_PAGE(v->status), "dialog-warning-symbolic");
    adw_status_page_set_title(ADW_STATUS_PAGE(v->status), "This picture cannot be shown");
    g_autofree char *m = g_markup_escape_text(e->message, -1);
    adw_status_page_set_description(ADW_STATUS_PAGE(v->status), m);
    g_autofree char *name = g_file_get_basename(v->file), *shown = g_filename_display_name(name);
    set_title(v, shown);
    adw_window_title_set_subtitle(ADW_WINDOW_TITLE(v->title), NULL);
    gtk_stack_set_visible_child_name(GTK_STACK(v->stack), "status");
  } else {
    if (l->animation)
      show_frame(v, l->animation);
    else
      canvas_set_texture(v->canvas, l->texture, TRUE);
    loaded_free(l);
    gtk_stack_set_visible_child_name(GTK_STACK(v->stack), "picture");
  }
  update(v);
  sync_trash(v);
}

static void show(Viewer *v, GFile *f)
{
  stop(v);
  g_set_object(&v->file, f);
  v->loading = g_cancellable_new();
  sync_trash(v);
  g_autoptr(GTask) t = g_task_new(NULL, v->loading, on_loaded, v);
  g_task_set_task_data(t, g_object_ref(f), g_object_unref);
  g_task_run_in_thread(t, load_thread);
}

typedef struct { char *name, *key; } Picture;

static void clear_picture(gpointer data)
{
  Picture *p = data;
  g_free(p->name);
  g_free(p->key);
}

static int by_name(gconstpointer a, gconstpointer b)
{
  const Picture *x = a, *y = b;
  return strcmp(x->key, y->key);
}

/* Only the worker touches the list until it is sorted and the position of
 * the opened picture is known. Build each natural sort key just once. */
static void folder_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  GPtrArray *files = data;
  g_autoptr(GFile) dir = g_file_get_parent(source);
  g_autoptr(GFileEnumerator) en = dir ? g_file_enumerate_children(dir,
    "standard::name,standard::is-hidden,standard::content-type", 0, cancel, NULL) : NULL;
  g_autoptr(GArray) pictures = g_array_new(FALSE, FALSE, sizeof(Picture));
  g_array_set_clear_func(pictures, clear_picture);
  GFileInfo *info;
  while (en && (info = g_file_enumerator_next_file(en, cancel, NULL))) {
    const char *type = g_file_info_get_content_type(info);
    if (type && g_str_has_prefix(type, "image/") && !g_file_info_get_is_hidden(info)) {
      const char *name = g_file_info_get_name(info);
      g_autofree char *shown = g_filename_display_name(name);
      Picture p = { g_strdup(name), g_utf8_collate_key_for_filename(shown, -1) };
      g_array_append_val(pictures, p);
    }
    g_object_unref(info);
  }
  if (g_task_return_error_if_cancelled(task))
    return;
  g_array_sort(pictures, by_name);
  int index = -1;
  g_autofree char *current = g_file_get_basename(source);
  for (guint i = 0; i < pictures->len; i++) {
    if (g_task_return_error_if_cancelled(task))
      return;
    Picture *p = &g_array_index(pictures, Picture, i);
    if (g_str_equal(p->name, current))
      index = i;
    g_ptr_array_add(files, g_steal_pointer(&p->name));
  }
  g_task_return_int(task, index);
}

static void go(Viewer *v, gint64 by)
{
  if (v->listing) {
    v->pending_steps += by;
    return;
  }
  if (!v->files || !v->files->len)
    return;
  gint64 n = v->files->len;
  if (v->index < 0 || v->index >= n)
    v->index = by > 0 ? -1 : 0;
  v->index = (v->index + by % n + n) % n;
  g_autoptr(GFile) f = g_file_get_child(v->folder, v->files->pdata[v->index]);
  show(v, f);
}

static gboolean next_after_trash(Viewer *v)
{
  if (v->index >= 0)
    g_ptr_array_remove_index(v->files, v->index);
  if (!v->files || !v->files->len)
    return FALSE;
  v->index = MIN(v->index, (int)v->files->len - 1);
  go(v, 0);
  return TRUE;
}

static void folder_ready(GObject *source, GAsyncResult *result, gpointer data)
{
  GTask *task = G_TASK(result);
  /* A newer open or a closed window invalidates the whole result. */
  if (g_cancellable_is_cancelled(g_task_get_cancellable(task)))
    return;
  Viewer *v = data;
  g_clear_object(&v->listing);
  v->index = g_task_propagate_int(task, NULL);
  v->folder = g_file_get_parent(G_FILE(source));
  v->files = g_ptr_array_ref(g_task_get_task_data(task));
  if (!v->file) /* Trashed while the folder was being read. */
    next_after_trash(v);
  else if (v->pending_steps && v->files->len)
    go(v, v->pending_steps);
  else if (!v->loading)
    update(v);
}

static void cancel_listing(Viewer *v)
{
  if (v->listing)
    g_cancellable_cancel(v->listing);
  g_clear_object(&v->listing);
  v->pending_steps = 0;
}

static void list_folder(Viewer *v)
{
  cancel_listing(v);
  g_clear_object(&v->folder);
  g_clear_pointer(&v->files, g_ptr_array_unref);
  v->index = -1;
  gtk_widget_set_visible(v->previous, FALSE);
  gtk_widget_set_visible(v->next, FALSE);
  if (!g_file_is_native(v->file))
    return;
  v->listing = g_cancellable_new();
  g_autoptr(GTask) t = g_task_new(v->file, v->listing, folder_ready, v);
  g_task_set_task_data(t, g_ptr_array_new_with_free_func(g_free), (GDestroyNotify)g_ptr_array_unref);
  g_task_run_in_thread(t, folder_thread);
}

static void open_file(Viewer *v, GFile *f)
{
  show(v, f);
  list_folder(v);
  g_autofree char *uri = g_file_get_uri(f);
  gtk_recent_manager_add_item(gtk_recent_manager_get_default(), uri);
}

/* --- Actions ------------------------------------------------------------- */

static void middle(Viewer *v, double *x, double *y)
{
  *x = gtk_widget_get_width(GTK_WIDGET(v->canvas)) / 2.0;
  *y = gtk_widget_get_height(GTK_WIDGET(v->canvas)) / 2.0;
}
static void zoom_by(Viewer *v, double f)
{
  double x, y;
  middle(v, &x, &y);
  canvas_set_zoom(v->canvas, canvas_zoom(v->canvas) * f, x, y);
}
static void act_in(GSimpleAction *a, GVariant *p, gpointer v) { zoom_by(v, 1.25); }
static void act_out(GSimpleAction *a, GVariant *p, gpointer v) { zoom_by(v, 0.8); }
static void act_fit(GSimpleAction *a, GVariant *p, gpointer v) { canvas_set_zoom(((Viewer *)v)->canvas, 0, 0, 0); }
static void act_full_size(GSimpleAction *a, GVariant *p, gpointer data)
{
  Viewer *v = data;
  double x, y;
  middle(v, &x, &y);
  canvas_set_zoom(v->canvas, 1, x, y);
}
static void act_next(GSimpleAction *a, GVariant *p, gpointer v) { go(v, 1); }
static void act_previous(GSimpleAction *a, GVariant *p, gpointer v) { go(v, -1); }
static void turn(Viewer *v, int by)
{
  v->canvas->turns = (v->canvas->turns + by) & 3;
  canvas_set_zoom(v->canvas, 0, 0, 0);
}
static void act_right(GSimpleAction *a, GVariant *p, gpointer v) { turn(v, 1); }
static void act_left(GSimpleAction *a, GVariant *p, gpointer v) { turn(v, 3); }
static void act_fullscreen(GSimpleAction *a, GVariant *p, gpointer data)
{
  Viewer *v = data;
  gboolean full = !gtk_window_is_fullscreen(GTK_WINDOW(v->window));
  adw_toolbar_view_set_reveal_top_bars(ADW_TOOLBAR_VIEW(v->view), !full);
  if (full)
    gtk_window_fullscreen(GTK_WINDOW(v->window));
  else
    gtk_window_unfullscreen(GTK_WINDOW(v->window));
}
static void act_escape(GSimpleAction *a, GVariant *p, gpointer data)
{
  if (gtk_window_is_fullscreen(GTK_WINDOW(((Viewer *)data)->window)))
    act_fullscreen(NULL, NULL, data);
}

static void on_chosen(GObject *source, GAsyncResult *res, gpointer v)
{
  g_autoptr(GFile) f = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), res, NULL);
  if (f)
    open_file(v, f);
}
static void act_open(GSimpleAction *a, GVariant *p, gpointer data)
{
  Viewer *v = data;
  g_autoptr(GtkFileDialog) d = gtk_file_dialog_new();
  g_autoptr(GtkFileFilter) f = gtk_file_filter_new();
  gtk_file_filter_add_mime_type(f, "image/*");
  gtk_file_filter_set_name(f, "Pictures");
  gtk_file_dialog_set_default_filter(d, f);
  if (v->file) {
    g_autoptr(GFile) dir = g_file_get_parent(v->file);
    gtk_file_dialog_set_initial_folder(d, dir);
  }
  gtk_file_dialog_open(d, GTK_WINDOW(v->window), NULL, on_chosen, v);
}

static void act_wallpaper(GSimpleAction *a, GVariant *p, gpointer data)
{
  Viewer *v = data;
  if (!v->file || !g_file_peek_path(v->file))
    return;
  g_settings_set_string(andesite_settings(), "wallpaper", g_file_peek_path(v->file));
  andesite_toast(v->view, "This is your wallpaper now");
}

static void act_copy(GSimpleAction *a, GVariant *p, gpointer data)
{
  Viewer *v = data;
  if (!v->canvas->texture)
    return;
  gdk_clipboard_set_texture(gtk_widget_get_clipboard(v->window), v->canvas->texture);
  andesite_toast(v->view, "Picture copied");
}

static void act_folder(GSimpleAction *a, GVariant *p, gpointer data)
{
  Viewer *v = data;
  if (!v->file)
    return;
  g_autoptr(GtkFileLauncher) l = gtk_file_launcher_new(v->file);
  gtk_file_launcher_open_containing_folder(l, GTK_WINDOW(v->window), NULL, NULL, NULL);
}

static void show_empty(Viewer *v)
{
  stop(v);
  g_clear_object(&v->file);
  sync_trash(v);
  canvas_set_texture(v->canvas, NULL, TRUE);
  adw_status_page_set_icon_name(ADW_STATUS_PAGE(v->status), "image-x-generic-symbolic");
  adw_status_page_set_title(ADW_STATUS_PAGE(v->status), "No picture open");
  adw_status_page_set_description(ADW_STATUS_PAGE(v->status), "Drop one here, or choose one");
  set_title(v, "Image Viewer");
  adw_window_title_set_subtitle(ADW_WINDOW_TITLE(v->title), NULL);
  gtk_stack_set_visible_child_name(GTK_STACK(v->stack), "status");
  update(v);
}

/* A finished trash may belong to a picture the user has already navigated away from. */
static void forget_trashed(Viewer *v, GFile *file)
{
  if (!v->files || !v->folder)
    return;
  g_autoptr(GFile) parent = g_file_get_parent(file);
  if (!parent || !g_file_equal(parent, v->folder))
    return;
  g_autofree char *name = g_file_get_basename(file);
  for (guint i = 0; i < v->files->len; i++) {
    if (!g_str_equal(v->files->pdata[i], name))
      continue;
    g_ptr_array_remove_index(v->files, i);
    if ((int)i < v->index)
      v->index--;
    else if ((int)i == v->index)
      v->index = MIN(v->index, (int)v->files->len - 1);
    break;
  }
  update(v);
}

static void on_trashed(GObject *source, GAsyncResult *result, gpointer data)
{
  GWeakRef *weak = data;
  g_autoptr(GtkWidget) window = g_weak_ref_get(weak);
  g_weak_ref_clear(weak);
  g_free(weak);
  g_autoptr(GError) e = NULL;
  gboolean ok = g_file_trash_finish(G_FILE(source), result, &e);
  if (!window)
    return;
  Viewer *v = g_object_get_data(G_OBJECT(window), "viewer");
  if (!v || v->destroyed)
    return;
  g_clear_object(&v->trashing);
  if (!ok) {
    if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
      andesite_toast(v->view, "%s", e->message);
    sync_trash(v);
    return;
  }
  andesite_toast(v->view, "Moved to the trash");
  GFile *trashed = G_FILE(source);
  if (v->file && g_file_equal(v->file, trashed)) {
    if (next_after_trash(v))
      sync_trash(v);
    else
      show_empty(v);
    return;
  }
  forget_trashed(v, trashed);
  sync_trash(v);
}

static void act_trash(GSimpleAction *a, GVariant *p, gpointer data)
{
  Viewer *v = data;
  if (v->destroyed || v->loading || v->trashing || !v->file)
    return;
  v->trashing = g_cancellable_new();
  sync_trash(v);
  GWeakRef *weak = g_new(GWeakRef, 1);
  g_weak_ref_init(weak, G_OBJECT(v->window));
  g_file_trash_async(v->file, G_PRIORITY_DEFAULT, v->trashing, on_trashed, weak);
}

static gboolean on_drop(GtkDropTarget *t, const GValue *value, double x, double y, gpointer data)
{
  g_autoptr(GSList) files = gdk_file_list_get_files(g_value_get_boxed(value));
  if (files)
    open_file(data, files->data);
  return files != NULL;
}

static void on_double(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
  if (n == 2)
    act_fullscreen(NULL, NULL, data);
}

static void viewer_free(gpointer data)
{
  Viewer *v = data;
  if (v->trashing) {
    g_cancellable_cancel(v->trashing);
    g_clear_object(&v->trashing);
  }
  g_clear_object(&v->file);
  g_clear_object(&v->folder);
  g_clear_pointer(&v->files, g_ptr_array_unref);
  g_free(v);
}
static void on_destroy(GtkWidget *w, gpointer data)
{
  Viewer *v = data;
  v->destroyed = TRUE;
  cancel_listing(v);
  stop(v);
  if (v->trashing) {
    g_cancellable_cancel(v->trashing);
    g_clear_object(&v->trashing);
  }
}

static GtkWidget *button(const char *icon, const char *tip, const char *action)
{
  GtkWidget *b = gtk_button_new_from_icon_name(icon);
  gtk_widget_set_tooltip_text(b, tip);
  gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
  return b;
}

static Viewer *viewer_new(GtkApplication *app)
{
  static const GActionEntry actions[] = {
    { "zoom-in", act_in }, { "zoom-out", act_out }, { "fit", act_fit }, { "full-size", act_full_size }, { "next", act_next },
    { "previous", act_previous }, { "right", act_right }, { "left", act_left }, { "fullscreen", act_fullscreen }, { "escape", act_escape },
    { "open", act_open }, { "wallpaper", act_wallpaper }, { "copy", act_copy }, { "folder", act_folder }, { "trash", act_trash },
  };
  Viewer *v = g_new0(Viewer, 1);
  v->window = adw_application_window_new(app);
  g_object_set_data_full(G_OBJECT(v->window), "viewer", v, viewer_free);
  g_signal_connect(v->window, "destroy", G_CALLBACK(on_destroy), v);
  gtk_window_set_title(GTK_WINDOW(v->window), "Image Viewer");
  gtk_window_set_icon_name(GTK_WINDOW(v->window), "org.andesite.ImageViewer");
  gtk_window_set_default_size(GTK_WINDOW(v->window), 900, 640);
  g_action_map_add_action_entries(G_ACTION_MAP(v->window), actions, G_N_ELEMENTS(actions), v);
  sync_trash(v);

  v->canvas = g_object_new(TYPE_CANVAS, "hexpand", TRUE, "vexpand", TRUE, NULL);
  v->canvas->changed = update;
  v->canvas->data = v;
  g_signal_connect(v->canvas, "map", G_CALLBACK(on_canvas_map), v);
  g_signal_connect(v->canvas, "unmap", G_CALLBACK(on_canvas_unmap), v);
  g_signal_connect(v->window, "notify::suspended", G_CALLBACK(on_suspended), v);
  v->status = adw_status_page_new();
  adw_status_page_set_icon_name(ADW_STATUS_PAGE(v->status), "image-x-generic-symbolic");
  adw_status_page_set_title(ADW_STATUS_PAGE(v->status), "No picture open");
  adw_status_page_set_description(ADW_STATUS_PAGE(v->status), "Drop one here, or choose one");
  GtkWidget *choose = gtk_button_new_with_mnemonic("_Open…");
  gtk_widget_add_css_class(choose, "pill");
  gtk_widget_add_css_class(choose, "suggested-action");
  gtk_widget_set_halign(choose, GTK_ALIGN_CENTER);
  gtk_actionable_set_action_name(GTK_ACTIONABLE(choose), "win.open");
  adw_status_page_set_child(ADW_STATUS_PAGE(v->status), choose);
  GtkWidget *over = gtk_overlay_new();
  gtk_overlay_set_child(GTK_OVERLAY(over), GTK_WIDGET(v->canvas));
  v->previous = button("go-previous-symbolic", "Previous", "win.previous");
  v->next = button("go-next-symbolic", "Next", "win.next");
  GtkWidget *sides[] = { v->previous, v->next };
  for (int i = 0; i < 2; i++) {
    gtk_widget_add_css_class(sides[i], "osd");
    gtk_widget_add_css_class(sides[i], "circular");
    gtk_widget_set_halign(sides[i], i ? GTK_ALIGN_END : GTK_ALIGN_START);
    gtk_widget_set_valign(sides[i], GTK_ALIGN_CENTER);
    gtk_widget_set_margin_start(sides[i], 12);
    gtk_widget_set_margin_end(sides[i], 12);
    gtk_overlay_add_overlay(GTK_OVERLAY(over), sides[i]);
  }
  v->stack = gtk_stack_new();
  gtk_stack_add_named(GTK_STACK(v->stack), v->status, "status");
  gtk_stack_add_named(GTK_STACK(v->stack), over, "picture");

  v->header = adw_header_bar_new();
  v->title = adw_window_title_new("Image Viewer", NULL);
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(v->header), v->title);
  adw_header_bar_pack_start(ADW_HEADER_BAR(v->header), button("document-open-symbolic", "Open", "win.open"));
  adw_header_bar_pack_start(ADW_HEADER_BAR(v->header), button("zoom-out-symbolic", "Smaller", "win.zoom-out"));
  adw_header_bar_pack_start(ADW_HEADER_BAR(v->header), button("zoom-fit-best-symbolic", "Fit the window", "win.fit"));
  adw_header_bar_pack_start(ADW_HEADER_BAR(v->header), button("zoom-in-symbolic", "Larger", "win.zoom-in"));
  g_autoptr(GMenu) menu = g_menu_new();
  g_menu_append(menu, "Original _Size", "win.full-size");
  g_menu_append(menu, "Rotate _Left", "win.left");
  g_menu_append(menu, "_Copy", "win.copy");
  g_menu_append(menu, "Use as _Wallpaper", "win.wallpaper");
  g_menu_append(menu, "Show in _Folder", "win.folder");
  g_menu_append(menu, "Move to _Trash", "win.trash");
  GtkWidget *mb = gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(mb), "open-menu-symbolic");
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(mb), G_MENU_MODEL(menu));
  gtk_menu_button_set_primary(GTK_MENU_BUTTON(mb), TRUE);
  gtk_widget_set_tooltip_text(mb, "Menu");
  adw_header_bar_pack_end(ADW_HEADER_BAR(v->header), mb);
  adw_header_bar_pack_end(ADW_HEADER_BAR(v->header), button("view-fullscreen-symbolic", "Full screen", "win.fullscreen"));
  adw_header_bar_pack_end(ADW_HEADER_BAR(v->header), button("object-rotate-right-symbolic", "Rotate", "win.right"));
  GtkWidget *overlay = adw_toast_overlay_new();
  v->view = adw_toolbar_view_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(v->view), v->header);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(v->view), v->stack);
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(overlay), v->view);
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(v->window), overlay);

  GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
  g_signal_connect(drop, "drop", G_CALLBACK(on_drop), v);
  gtk_widget_add_controller(v->stack, GTK_EVENT_CONTROLLER(drop));
  GtkGesture *click = gtk_gesture_click_new();
  g_signal_connect(click, "pressed", G_CALLBACK(on_double), v);
  gtk_widget_add_controller(GTK_WIDGET(v->canvas), GTK_EVENT_CONTROLLER(click));
  update(v);
  return v;
}

static void on_activate(GApplication *app, gpointer data)
{
  gtk_window_present(GTK_WINDOW(viewer_new(GTK_APPLICATION(app))->window));
}

static void on_open(GApplication *app, GFile **files, int n, const char *hint, gpointer data)
{
  for (int i = 0; i < MIN(n, 10); i++) {
    Viewer *v = viewer_new(GTK_APPLICATION(app));
    open_file(v, files[i]);
    gtk_window_present(GTK_WINDOW(v->window));
  }
}

int main(int argc, char **argv)
{
  static const struct { const char *action, *keys[4]; } accels[] = {
    { "win.zoom-in", { "plus", "equal", "<Ctrl>plus" } }, { "win.zoom-out", { "minus", "<Ctrl>minus" } }, { "win.fit", { "0", "<Ctrl>0" } },
    { "win.full-size", { "1", "<Ctrl>1" } }, { "win.next", { "Right", "space", "Page_Down" } }, { "win.previous", { "Left", "BackSpace", "Page_Up" } },
    { "win.right", { "r", "<Ctrl>r" } }, { "win.left", { "<Shift>r", "l" } }, { "win.fullscreen", { "F11", "f" } }, { "win.escape", { "Escape" } },
    { "win.open", { "<Ctrl>o" } }, { "win.copy", { "<Ctrl>c" } }, { "win.trash", { "Delete" } }, { "window.close", { "<Ctrl>w" } },
  };
  andesite_early_init();
  g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.ImageViewer", G_APPLICATION_HANDLES_OPEN);
  for (guint i = 0; i < G_N_ELEMENTS(accels); i++)
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), accels[i].action, accels[i].keys);
  g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
  g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
  return g_application_run(G_APPLICATION(app), argc, argv);
}
