#include "thumbs.h"
#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

#define THUMB_SIZE 256
#define MAX_BYTES (100 << 20)
#define MAX_PIXELS (120 * 1000 * 1000)
#define MEMORY 400   /* textures */

typedef struct {
  char *path;
  gint64 mtime;
  GCancellable *cancellable;
  ThumbFunc fn;
  gpointer data;
  GdkTexture *texture;
} Request;

typedef struct { char *key; GdkTexture *texture; } Entry;

static GHashTable *memory;     /* key -> GList link in `order` */
static GQueue order = G_QUEUE_INIT;
static GThreadPool *pool;
static GHashTable *mime_types;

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

static GdkPixbuf *load_cached(const char *cached, const char *uri, gint64 mtime)
{
  g_autoptr(GdkPixbuf) p = gdk_pixbuf_new_from_file(cached, NULL);
  if (!p)
    return NULL;
  const char *u = gdk_pixbuf_get_option(p, "tEXt::Thumb::URI"), *m = gdk_pixbuf_get_option(p, "tEXt::Thumb::MTime");
  if (g_strcmp0(u, uri) || !m || g_ascii_strtoll(m, NULL, 10) != mtime)
    return NULL;
  return g_steal_pointer(&p);
}

static GdkPixbuf *make(const char *path, const char *cached, const char *uri, gint64 mtime)
{
  int w = 0, h = 0;
  if (!gdk_pixbuf_get_file_info(path, &w, &h) || (gint64)w * h > MAX_PIXELS)
    return NULL;
  g_autoptr(GdkPixbuf) raw = w > THUMB_SIZE || h > THUMB_SIZE || !w || !h
    ? gdk_pixbuf_new_from_file_at_scale(path, THUMB_SIZE, THUMB_SIZE, TRUE, NULL)
    : gdk_pixbuf_new_from_file(path, NULL);
  if (!raw)
    return NULL;
  g_autoptr(GdkPixbuf) p = gdk_pixbuf_apply_embedded_orientation(raw);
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

static gboolean deliver(gpointer data)
{
  Request *r = data;
  if (r->texture)
    remember(r->path, r->mtime, r->texture);
  if (r->texture && !g_cancellable_is_cancelled(r->cancellable))
    r->fn(r->texture, r->data);
  g_clear_object(&r->texture);
  g_object_unref(r->cancellable);
  g_free(r->path);
  g_free(r);
  return G_SOURCE_REMOVE;
}

static void work(gpointer data, gpointer unused)
{
  Request *r = data;
  if (!g_cancellable_is_cancelled(r->cancellable)) {
    g_autofree char *uri = g_filename_to_uri(r->path, NULL, NULL);
    if (uri) {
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
  }
  g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, deliver, r, NULL);
}

void thumbs_request(const char *path, gint64 mtime, GCancellable *cancellable, ThumbFunc fn, gpointer user_data)
{
  if (!pool)
    pool = g_thread_pool_new(work, NULL, 2, FALSE, NULL);
  Request *r = g_new0(Request, 1);
  r->path = g_strdup(path);
  r->mtime = mtime;
  r->cancellable = g_object_ref(cancellable);
  r->fn = fn;
  r->data = user_data;
  g_thread_pool_push(pool, r, NULL);
}
