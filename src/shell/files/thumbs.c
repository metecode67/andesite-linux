#include "thumbs.h"
#include <errno.h>
#include <fcntl.h>
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#define THUMB_SIZE 256
#define MAX_BYTES (100 << 20)
#define MAX_PIXELS (120 * 1000 * 1000)
#define MAX_CACHE_BYTES (2 << 20)   /* large thumbnails are 256x256 */
#define MEMORY 400   /* textures */
#define WORKERS 2

typedef struct {
  char *path;
  gint64 mtime;
  GCancellable *cancellable;
  ThumbFunc fn;
  gpointer data;
  GdkTexture *texture;
  /* GTK keeps many list cells around; only load a thumbnail while it can be seen. */
  GtkWidget *widget;
  gulong map_id, unmap_id, destroy_id, cancel_id;
  guint start_id;
  gint state;                  /* idle, queued, running, cancelled */
  gboolean mapped;
} Request;

enum { REQ_IDLE, REQ_QUEUED, REQ_RUNNING, REQ_CANCELLED };

typedef struct { char *key; GdkTexture *texture; } Entry;

static GHashTable *memory;     /* key -> GList link in `order` */
static GQueue order = G_QUEUE_INIT;
static GHashTable *mime_types;
static GMutex queue_lock;
static GCond queue_cond;
static GQueue queue = G_QUEUE_INIT;

gboolean thumbs_supported(GFileInfo *info)
{
  const char *type = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_FAST_CONTENT_TYPE);
  if (!type)
    type = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE);
  if (!type || g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_STANDARD_SIZE) > MAX_BYTES)
    return FALSE;
  if (!mime_types) {
    mime_types = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    g_autoptr(GSList) formats = gdk_pixbuf_get_formats();
    for (GSList *l = formats; l; l = l->next) {
      char **types = gdk_pixbuf_format_get_mime_types(l->data);
      for (int i = 0; types[i]; i++)
        g_hash_table_add(mime_types, types[i]);
      g_free(types);
    }
  }
  return g_hash_table_contains(mime_types, type);
}

static char *memory_key(const char *path, gint64 mtime)
{
  return g_strdup_printf("%" G_GINT64_FORMAT ":%s", mtime, path);
}

GdkTexture *thumbs_peek(const char *path, gint64 mtime)
{
  g_autofree char *key = memory_key(path, mtime);
  GList *l = memory ? g_hash_table_lookup(memory, key) : NULL;
  if (!l)
    return NULL;
  g_queue_unlink(&order, l);
  g_queue_push_head_link(&order, l);
  return ((Entry *)l->data)->texture;
}

static void remember(const char *path, gint64 mtime, GdkTexture *texture)
{
  if (!memory)
    memory = g_hash_table_new(g_str_hash, g_str_equal);
  char *key = memory_key(path, mtime);
  if (g_hash_table_contains(memory, key)) {
    g_free(key);
    return;
  }
  Entry *e = g_new(Entry, 1);
  e->key = key;
  e->texture = g_object_ref(texture);
  g_queue_push_head(&order, e);
  g_hash_table_insert(memory, key, order.head);
  while (order.length > MEMORY) {
    Entry *old = g_queue_pop_tail(&order);
    g_hash_table_remove(memory, old->key);
    g_object_unref(old->texture);
    g_free(old->key);
    g_free(old);
  }
}

typedef struct { gboolean too_large; } CacheSize;

static void cache_size_prepared(GdkPixbufLoader *loader, int width, int height, gpointer data)
{
  CacheSize *limit = data;
  if (width <= 0 || height <= 0 || width > THUMB_SIZE || height > THUMB_SIZE) {
    limit->too_large = TRUE;
    gdk_pixbuf_loader_set_size(loader, 0, 0);
  }
}

static GdkPixbuf *load_cached(const char *cached, const char *uri, gint64 mtime)
{
  /* Read the cache entry through one stable regular file, never reopen its
   * pathname for a second probe or decode. */
  int fd = g_open(cached, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK, 0);
  if (fd < 0)
    return NULL;
  GStatBuf st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > MAX_CACHE_BYTES) {
    close(fd);
    return NULL;
  }
  gsize size = (gsize)st.st_size;
  g_autofree guchar *bytes = g_malloc(size + 1);
  gsize got = 0;
  while (got <= size) {
    ssize_t n = read(fd, bytes + got, size + 1 - got);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      close(fd);
      return NULL;
    }
    if (n == 0)
      break;
    got += (gsize)n;
  }
  close(fd);
  if (got != size)
    return NULL;   /* shrank or grew while it was read */

  CacheSize limit = { FALSE };
  g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new_with_type("png", NULL);
  if (!loader)
    return NULL;
  g_signal_connect(loader, "size-prepared", G_CALLBACK(cache_size_prepared), &limit);
  g_autoptr(GError) error = NULL;
  gboolean ok = TRUE;
  for (gsize offset = 0; ok && !limit.too_large && offset < size;) {
    gsize chunk = MIN(size - offset, (gsize)64 * 1024);
    ok = gdk_pixbuf_loader_write(loader, bytes + offset, chunk, &error);
    offset += chunk;
  }
  if (ok && !limit.too_large)
    ok = gdk_pixbuf_loader_close(loader, &error);
  else
    gdk_pixbuf_loader_close(loader, NULL);
  if (!ok || limit.too_large)
    return NULL;
  GdkPixbuf *decoded = gdk_pixbuf_loader_get_pixbuf(loader);
  if (!decoded || gdk_pixbuf_get_width(decoded) <= 0 || gdk_pixbuf_get_height(decoded) <= 0 ||
      gdk_pixbuf_get_width(decoded) > THUMB_SIZE || gdk_pixbuf_get_height(decoded) > THUMB_SIZE)
    return NULL;
  g_autoptr(GdkPixbuf) p = g_object_ref(decoded);
  const char *u = gdk_pixbuf_get_option(p, "tEXt::Thumb::URI"), *m = gdk_pixbuf_get_option(p, "tEXt::Thumb::MTime");
  gint64 cached_mtime = 0;
  if (g_strcmp0(u, uri) || !m ||
      !g_ascii_string_to_signed(m, 10, G_MININT64, G_MAXINT64, &cached_mtime, NULL) ||
      cached_mtime != mtime)
    return NULL;
  return g_steal_pointer(&p);
}

typedef struct { gboolean too_large; } SourceSize;

static void source_size_prepared(GdkPixbufLoader *loader, int width, int height, gpointer data)
{
  SourceSize *limit = data;
  if (width <= 0 || height <= 0 || (gint64)width * height > MAX_PIXELS) {
    limit->too_large = TRUE;
    gdk_pixbuf_loader_set_size(loader, 0, 0);
    return;
  }
  if (width <= THUMB_SIZE && height <= THUMB_SIZE)
    return;
  double scale = MIN((double)THUMB_SIZE / width, (double)THUMB_SIZE / height);
  gdk_pixbuf_loader_set_size(loader, MAX(1, (int)(width * scale + 0.5)),
                             MAX(1, (int)(height * scale + 0.5)));
}

/* Read the source image through one regular fd and decode that same stream.
 * Probing and decoding by pathname separately could be raced by another opener. */
static GdkPixbuf *load_source(const char *path)
{
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0)
    return NULL;
  struct stat st;
  if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 || st.st_size > MAX_BYTES) {
    close(fd);
    return NULL;
  }
  g_autoptr(GdkPixbufLoader) loader = gdk_pixbuf_loader_new();
  if (!loader) {
    close(fd);
    return NULL;
  }
  SourceSize limit = { FALSE };
  g_signal_connect(loader, "size-prepared", G_CALLBACK(source_size_prepared), &limit);
  g_autoptr(GError) error = NULL;
  gboolean ok = TRUE;
  guchar buf[64 * 1024];
  gsize total = 0;
  while (ok && !limit.too_large) {
    ssize_t n = read(fd, buf, sizeof buf);
    if (n < 0) {
      if (errno == EINTR)
        continue;
      ok = FALSE;
      break;
    }
    if (n == 0)
      break;
    total += (gsize)n;
    if (total > MAX_BYTES) {
      limit.too_large = TRUE;
      break;
    }
    ok = gdk_pixbuf_loader_write(loader, buf, (gsize)n, &error);
  }
  close(fd);
  if (ok && !limit.too_large)
    ok = gdk_pixbuf_loader_close(loader, &error);
  else
    gdk_pixbuf_loader_close(loader, NULL);
  if (!ok || limit.too_large)
    return NULL;
  GdkPixbuf *decoded = gdk_pixbuf_loader_get_pixbuf(loader);
  if (!decoded || gdk_pixbuf_get_width(decoded) <= 0 || gdk_pixbuf_get_height(decoded) <= 0 ||
      gdk_pixbuf_get_width(decoded) > THUMB_SIZE || gdk_pixbuf_get_height(decoded) > THUMB_SIZE)
    return NULL;
  return g_object_ref(decoded);
}

static GdkPixbuf *make(const char *path, const char *cached, const char *uri, gint64 mtime)
{
  g_autoptr(GdkPixbuf) raw = load_source(path);
  if (!raw)
    return NULL;
  g_autoptr(GdkPixbuf) p = gdk_pixbuf_apply_embedded_orientation(raw);
  if (!p || gdk_pixbuf_get_width(p) <= 0 || gdk_pixbuf_get_height(p) <= 0 ||
      gdk_pixbuf_get_width(p) > THUMB_SIZE || gdk_pixbuf_get_height(p) > THUMB_SIZE)
    return NULL;
  g_autofree char *dir = g_path_get_dirname(cached);
  g_autofree char *cache = g_build_filename(g_get_user_cache_dir(), "thumbnails", NULL);
  /* thumbnails of thumbnails would fill the cache with itself */
  if (!g_str_has_prefix(path, cache) && !g_mkdir_with_parents(dir, 0700)) {
    g_autofree char *temp = g_strdup_printf("%s.%08x", cached, g_random_int());
    g_autofree char *m = g_strdup_printf("%" G_GINT64_FORMAT, mtime);
    if (gdk_pixbuf_save(p, temp, "png", NULL, "tEXt::Thumb::URI", uri, "tEXt::Thumb::MTime", m,
                        "tEXt::Software", "Andesite Files", NULL)) {
      g_chmod(temp, 0600);
      g_rename(temp, cached);
    } else {
      g_unlink(temp);
    }
  }
  return g_steal_pointer(&p);
}

static void do_work(Request *r)
{
  if (g_cancellable_is_cancelled(r->cancellable))
    return;
  g_autofree char *uri = g_filename_to_uri(r->path, NULL, NULL);
  if (!uri)
    return;
  g_autofree char *sum = g_compute_checksum_for_string(G_CHECKSUM_MD5, uri, -1);
  g_autofree char *name = g_strconcat(sum, ".png", NULL);
  g_autofree char *cached = g_build_filename(g_get_user_cache_dir(), "thumbnails", "large", name, NULL);
  g_autoptr(GdkPixbuf) p = load_cached(cached, uri, r->mtime);
  if (!p)
    p = make(r->path, cached, uri, r->mtime);
  if (p) {
    g_autoptr(GBytes) bytes = gdk_pixbuf_read_pixel_bytes(p);
    r->texture = gdk_memory_texture_new(gdk_pixbuf_get_width(p), gdk_pixbuf_get_height(p),
      gdk_pixbuf_get_has_alpha(p) ? GDK_MEMORY_R8G8B8A8 : GDK_MEMORY_R8G8B8, bytes, gdk_pixbuf_get_rowstride(p));
  }
}

static void request_free(Request *r)
{
  if (r->start_id) {
    g_source_remove(r->start_id);
    r->start_id = 0;
  }
  if (r->widget) {
    if (r->map_id)
      g_signal_handler_disconnect(r->widget, r->map_id);
    if (r->unmap_id)
      g_signal_handler_disconnect(r->widget, r->unmap_id);
    if (r->destroy_id)
      g_signal_handler_disconnect(r->widget, r->destroy_id);
    r->widget = NULL;
  }
  if (r->cancel_id) {
    g_signal_handler_disconnect(r->cancellable, r->cancel_id);
    r->cancel_id = 0;
  }
  g_clear_object(&r->texture);
  g_clear_object(&r->cancellable);
  g_free(r->path);
  g_free(r);
}

static gboolean deliver(gpointer data)
{
  Request *r = data;
  gboolean ok = r->state != REQ_CANCELLED && !g_cancellable_is_cancelled(r->cancellable);
  if (ok && r->texture)
    remember(r->path, r->mtime, r->texture);
  if (ok && r->texture && r->fn)
    r->fn(r->texture, r->data);
  request_free(r);
  return G_SOURCE_REMOVE;
}

static void queue_remove_locked(Request *r)
{
  for (GList *l = queue.head; l; l = l->next)
    if (l->data == r) {
      g_queue_delete_link(&queue, l);
      return;
    }
}

static void queue_push_locked(Request *r)
{
  r->state = REQ_QUEUED;
  g_queue_push_tail(&queue, r);
  g_cond_signal(&queue_cond);
}

static gpointer worker(gpointer data)
{
  /* Keep the window and the compositor ahead of thumbnail work. */
  setpriority(PRIO_PROCESS, 0, 5);
  g_mutex_lock(&queue_lock);
  for (;;) {
    while (!queue.length)
      g_cond_wait(&queue_cond, &queue_lock);
    Request *r = g_queue_pop_head(&queue);
    r->state = REQ_RUNNING;
    gboolean run = r->mapped && !g_cancellable_is_cancelled(r->cancellable);
    g_mutex_unlock(&queue_lock);
    if (run)
      do_work(r);
    g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, deliver, r, NULL);
    g_mutex_lock(&queue_lock);
  }
  return NULL;
}

static void start_workers(void)
{
  static gsize once = 0;
  if (g_once_init_enter(&once)) {
    for (int i = 0; i < WORKERS; i++)
      g_thread_unref(g_thread_new("thumbnails", worker, NULL));
    g_once_init_leave(&once, 1);
  }
}

/* GTK maps many cached list cells for a moment while it lays them out.
 * Start only after the main loop settled, when the cell is really shown. */
static gboolean start_idle(gpointer data)
{
  Request *r = data;
  g_mutex_lock(&queue_lock);
  r->start_id = 0;
  if (r->state == REQ_IDLE && r->mapped) {
    start_workers();
    queue_push_locked(r);
  }
  g_mutex_unlock(&queue_lock);
  return G_SOURCE_REMOVE;
}

static void schedule_start_locked(Request *r)
{
  if (r->state == REQ_IDLE && r->mapped && !r->start_id)
    r->start_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, start_idle, r, NULL);
}

static void cancel_request(Request *r)
{
  g_mutex_lock(&queue_lock);
  if (r->state == REQ_RUNNING) {
    r->state = REQ_CANCELLED;
    g_mutex_unlock(&queue_lock);
    return;   /* the worker delivers and frees it */
  }
  if (r->state == REQ_CANCELLED) {
    g_mutex_unlock(&queue_lock);
    return;
  }
  if (r->state == REQ_QUEUED)
    queue_remove_locked(r);
  if (r->start_id) {
    g_source_remove(r->start_id);
    r->start_id = 0;
  }
  r->state = REQ_CANCELLED;
  g_mutex_unlock(&queue_lock);
  request_free(r);
}

static void on_cancelled(GCancellable *cancellable, gpointer data)
{
  cancel_request(data);
}

static void on_map(GtkWidget *widget, gpointer data)
{
  Request *r = data;
  g_mutex_lock(&queue_lock);
  r->mapped = TRUE;
  schedule_start_locked(r);
  g_mutex_unlock(&queue_lock);
}

static void on_unmap(GtkWidget *widget, gpointer data)
{
  Request *r = data;
  g_mutex_lock(&queue_lock);
  r->mapped = FALSE;
  if (r->state == REQ_QUEUED) {
    queue_remove_locked(r);
    r->state = REQ_IDLE;
  }
  g_mutex_unlock(&queue_lock);
}

static void on_destroy(GtkWidget *widget, gpointer data)
{
  Request *r = data;
  if (r->map_id)
    g_signal_handler_disconnect(widget, r->map_id);
  if (r->unmap_id)
    g_signal_handler_disconnect(widget, r->unmap_id);
  r->widget = NULL;
  r->map_id = r->unmap_id = r->destroy_id = 0;
  cancel_request(r);
}

void thumbs_request(const char *path, gint64 mtime, GCancellable *cancellable, ThumbFunc fn, gpointer user_data)
{
  if (g_cancellable_is_cancelled(cancellable))
    return;
  Request *r = g_new0(Request, 1);
  r->path = g_strdup(path);
  r->mtime = mtime;
  r->cancellable = g_object_ref(cancellable);
  r->fn = fn;
  r->data = user_data;
  r->state = REQ_IDLE;
  /* In Files the data is the GtkImage that shows the thumbnail. */
  if (user_data && GTK_IS_WIDGET(user_data)) {
    r->widget = GTK_WIDGET(user_data);
    r->mapped = gtk_widget_get_mapped(r->widget);
    r->map_id = g_signal_connect(r->widget, "map", G_CALLBACK(on_map), r);
    r->unmap_id = g_signal_connect(r->widget, "unmap", G_CALLBACK(on_unmap), r);
    r->destroy_id = g_signal_connect(r->widget, "destroy", G_CALLBACK(on_destroy), r);
  } else {
    r->mapped = TRUE;
  }
  r->cancel_id = g_signal_connect(r->cancellable, "cancelled", G_CALLBACK(on_cancelled), r);

  g_mutex_lock(&queue_lock);
  schedule_start_locked(r);
  g_mutex_unlock(&queue_lock);
}
