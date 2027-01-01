#include "view.h"
#include "andesite.h"
#include "archive.h"
#include "jobs.h"
#include "name-sort.h"
#include "prefs.h"
#include "properties.h"
#include "thumbs.h"

#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ATTRS "standard::*,time::modified,unix::mode,unix::is-mountpoint,access::*,owner::user,trash::*"
#define COPIED_FILES "x-special/gnome-copied-files"
#define MAX_RESULTS 5000

struct _FilesView {
  AdwBin parent_instance;
  char *location, *search;
  GQueue back, forward;           /* of char* */
  char *want_selected;
  /* model chain */
  GListStore *store;              /* of GFileInfo */
  GHashTable *dirty;              /* names that changed on the disk */
  GError *error;                  /* why the folder cannot be shown */
  GtkFilterListModel *filtered;
  GtkSortListModel *sorted;
  GtkMultiSelection *selection;
  GtkFilter *hidden_filter;
  GCancellable *busy;             /* search or trash listing */
  GCancellable *fs_cancel;        /* free space and writability for location */
  char *free_room;                /* ", 12 MB free", or NULL until fetched */
  gboolean writable;
  guint fs_gen, open_nav_gen;
  GCancellable *open_cancel;      /* pending Open lookups for this rooted tab */
  gboolean searching;
  GPtrArray *monitors;            /* of the folder, or of the trash directories */
  guint reload_id, status_id;
  /* widgets */
  GtkWidget *stack, *grid, *list, *empty, *banner;
  GtkColumnViewColumn *columns[4];
  GtkWidget *popover;
  GSimpleActionGroup *actions;
};
G_DEFINE_FINAL_TYPE(FilesView, files_view, ADW_TYPE_BIN)

enum { CHANGED, OPEN_TAB, N_SIGNALS };
static guint signals[N_SIGNALS];

static const int icon_sizes[] = { 48, 64, 96, 128, 192 };

/* --- Items --------------------------------------------------------------- */

static char *info_path(GFileInfo *info)
{
  GFile *f = G_FILE(g_file_info_get_attribute_object(info, "standard::file"));
  return f ? g_file_get_path(f) : NULL;
}

static gboolean info_is_dir(GFileInfo *info) { return g_file_info_get_file_type(info) == G_FILE_TYPE_DIRECTORY; }

static gint64 info_mtime(GFileInfo *info)
{
  return (gint64)g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED);
}

static const char *info_type(GFileInfo *info)
{
  const char *t = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE);
  return t ? t : "application/octet-stream";
}

static gboolean in_trash(FilesView *v) { return !g_strcmp0(v->location, FILES_TRASH); }

/* The items to act on. Free with g_ptr_array_unref. */
static GPtrArray *selected(FilesView *v)
{
  GPtrArray *a = g_ptr_array_new_with_free_func(g_object_unref);
  g_autoptr(GtkBitset) set = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(v->selection));
  GtkBitsetIter it;
  guint pos;
  for (gboolean ok = gtk_bitset_iter_init_first(&it, set, &pos); ok; ok = gtk_bitset_iter_next(&it, &pos))
    g_ptr_array_add(a, g_list_model_get_item(G_LIST_MODEL(v->selection), pos));
  return a;
}

static char **selected_paths(FilesView *v)
{
  g_autoptr(GPtrArray) items = selected(v);
  g_autoptr(GStrvBuilder) b = g_strv_builder_new();
  for (guint i = 0; i < items->len; i++) {
    g_autofree char *p = info_path(items->pdata[i]);
    if (p)
      g_strv_builder_add(b, p);
  }
  return g_strv_builder_end(b);
}

/* --- Transfer ------------------------------------------------------------ */

void files_transfer(GtkWidget *parent, GSList *files, const char *dest, GdkDragAction action)
{
  g_autoptr(GPtrArray) paths = g_ptr_array_new_with_free_func(g_free);
  struct stat a, b;
  gboolean same = TRUE;
  if (stat(dest, &b)) {
    andesite_toast(parent, "The folder does not exist any more");
    return;
  }
  for (GSList *l = files; l; l = l->next) {
    char *p = g_file_get_path(l->data);
    if (!p)
      continue;
    if (lstat(p, &a) || a.st_dev != b.st_dev)
      same = FALSE;
    g_ptr_array_add(paths, p);
  }
  if (!paths->len) {
    andesite_toast(parent, "Only files on this computer can be put here");
    return;
  }
  g_ptr_array_add(paths, NULL);
  gboolean move = action == GDK_ACTION_MOVE || (action != GDK_ACTION_COPY && same);
  files_job_start(parent, file_op_new(move ? OP_MOVE : OP_COPY, (const char *const *)paths->pdata, dest), TRUE, NULL, NULL);
}

static GdkDragAction drop_action(GtkDropTarget *t)
{
  GdkModifierType m = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(t));
  if (m & GDK_CONTROL_MASK)
    return GDK_ACTION_COPY;
  return m & GDK_SHIFT_MASK ? GDK_ACTION_MOVE : 0;
}

typedef const char *(*DestFunc)(GtkWidget *);

static gboolean on_drop(GtkDropTarget *t, const GValue *value, double x, double y, gpointer data)
{
  GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(t));
  g_autofree char *dest = g_strdup(((DestFunc)data)(w));
  if (!dest || !G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST))
    return FALSE;
  g_autoptr(GSList) files = gdk_file_list_get_files(g_value_get_boxed(value));
  if (!strcmp(dest, FILES_TRASH)) {
    g_autoptr(GStrvBuilder) b = g_strv_builder_new();
    for (GSList *l = files; l; l = l->next) {
      g_autofree char *p = g_file_get_path(l->data);
      if (p)
        g_strv_builder_add(b, p);
    }
    g_auto(GStrv) paths = g_strv_builder_end(b);
    if (*paths)
      files_jobs_trash(GTK_WIDGET(gtk_widget_get_ancestor(w, ADW_TYPE_TOAST_OVERLAY)), (const char *const *)paths);
    return TRUE;
  }
  files_transfer(GTK_WIDGET(gtk_widget_get_ancestor(w, ADW_TYPE_TOAST_OVERLAY)), files, dest, drop_action(t));
  return TRUE;
}

static GdkDragAction on_drop_motion(GtkDropTarget *t, double x, double y, gpointer data)
{
  GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(t));
  if (!((DestFunc)data)(w))
    return 0;
  GdkDragAction a = drop_action(t);
  return a ? a : GDK_ACTION_MOVE;
}

GtkDropTarget *files_drop_target_new(DestFunc dest)
{
  GtkDropTarget *t = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY | GDK_ACTION_MOVE);
  g_signal_connect(t, "drop", G_CALLBACK(on_drop), dest);
  g_signal_connect(t, "enter", G_CALLBACK(on_drop_motion), dest);
  g_signal_connect(t, "motion", G_CALLBACK(on_drop_motion), dest);
  return t;
}

/* --- State --------------------------------------------------------------- */

static void update_empty(FilesView *v);

static gboolean emit_changed(gpointer data)
{
  FilesView *v = data;
  v->status_id = 0;
  update_empty(v);
  if (v->want_selected) {
    guint n = g_list_model_get_n_items(G_LIST_MODEL(v->selection));
    for (guint i = 0; i < n; i++) {
      g_autoptr(GFileInfo) info = g_list_model_get_item(G_LIST_MODEL(v->selection), i);
      g_autofree char *p = info_path(info);
      if (g_strcmp0(p, v->want_selected))
        continue;
      g_clear_pointer(&v->want_selected, g_free);
      gtk_selection_model_select_item(GTK_SELECTION_MODEL(v->selection), i, TRUE);
      if (gtk_widget_get_mapped(v->grid))
        gtk_grid_view_scroll_to(GTK_GRID_VIEW(v->grid), i, GTK_LIST_SCROLL_FOCUS, NULL);
      else if (gtk_widget_get_mapped(v->list))
        gtk_column_view_scroll_to(GTK_COLUMN_VIEW(v->list), i, NULL, GTK_LIST_SCROLL_FOCUS, NULL);
      break;
    }
  }
  g_autoptr(GPtrArray) sel = selected(v);
  gboolean any = sel->len > 0, one = sel->len == 1, trash = in_trash(v);
  gboolean writable = !trash && !v->search && v->writable;
  gboolean archive = FALSE;
  if (one && !trash) {
    g_autofree char *p = info_path(sel->pdata[0]);
    archive = p && !info_is_dir(sel->pdata[0]) && archive_supported(p);
  }
  struct { const char *name; gboolean on; } states[] = {
    { "open", any && !trash }, { "open-tab", any && !trash }, { "open-with", one && !trash && !info_is_dir(sel->pdata[0]) },
    { "cut", any && !trash }, { "copy", any && !trash }, { "paste", writable },
    { "rename", one && !trash }, { "trash", any && !trash }, { "delete", any }, { "restore", any && trash },
    { "empty-trash", trash && g_list_model_get_n_items(G_LIST_MODEL(v->store)) }, { "extract", archive },
    { "compress", any && !trash && !v->search }, { "new-folder", writable }, { "new-file", writable },
    { "terminal", !trash }, { "properties", !trash }, { "show-in-folder", one && v->search && !trash },
  };
  for (guint i = 0; i < G_N_ELEMENTS(states); i++)
    g_simple_action_set_enabled(G_SIMPLE_ACTION(g_action_map_lookup_action(G_ACTION_MAP(v->actions), states[i].name)), states[i].on);
  adw_banner_set_revealed(ADW_BANNER(v->banner), trash && g_list_model_get_n_items(G_LIST_MODEL(v->store)) > 0);
  g_signal_emit(v, signals[CHANGED], 0);
  return G_SOURCE_REMOVE;
}

static void queue_changed(FilesView *v)
{
  if (!v->status_id)
    v->status_id = g_idle_add(emit_changed, v);
}

static void update_empty(FilesView *v)
{
  guint n = g_list_model_get_n_items(G_LIST_MODEL(v->sorted));
  gboolean loading = v->searching;
  const GError *e = v->error;
  if (n || loading) {
    gtk_stack_set_visible_child_name(GTK_STACK(v->stack), prefs_int("list", 0) ? "list" : "grid");
    return;
  }
  AdwStatusPage *p = ADW_STATUS_PAGE(v->empty);
  adw_status_page_set_description(p, NULL);
  if (e) {
    adw_status_page_set_icon_name(p, "dialog-warning-symbolic");
    adw_status_page_set_title(p, g_error_matches(e, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED) ? "No access to this folder"
                                 : g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_FOUND) ? "This folder does not exist" : "Cannot show this folder");
    g_autofree char *m = g_markup_escape_text(e->message, -1);
    adw_status_page_set_description(p, m);
  } else if (v->search) {
    adw_status_page_set_icon_name(p, "system-search-symbolic");
    adw_status_page_set_title(p, "Nothing found");
  } else if (in_trash(v)) {
    adw_status_page_set_icon_name(p, "user-trash-symbolic");
    adw_status_page_set_title(p, "The trash is empty");
  } else {
    adw_status_page_set_icon_name(p, "folder-symbolic");
    adw_status_page_set_title(p, "This folder is empty");
  }
  gtk_stack_set_visible_child_name(GTK_STACK(v->stack), "empty");
}

/* --- Trash and search ---------------------------------------------------- */

static GFileInfo *query(const char *path)
{
  g_autoptr(GFile) f = g_file_new_for_path(path);
  GFileInfo *info = g_file_query_info(f, ATTRS, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
  if (info)
    g_file_info_set_attribute_object(info, "standard::file", G_OBJECT(f));
  return info;
}

static void list_trash_thread(GTask *task, gpointer source, gpointer data, GCancellable *c)
{
  const char *query_text = data;
  GPtrArray *out = g_ptr_array_new_with_free_func(g_object_unref);
  g_autoptr(GPtrArray) items = trash_list();
  for (guint i = 0; i < items->len && !g_cancellable_is_cancelled(c); i++) {
    TrashItem *t = items->pdata[i];
    if (!trash_item_matches(t, query_text))
      continue;
    GFileInfo *info = query(t->path);
    if (!info)
      continue;
    if (t->original) {
      g_autofree char *name = g_filename_display_basename(t->original);
      g_file_info_set_display_name(info, name);
      g_file_info_set_attribute_byte_string(info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH, t->original);
    }
    /* Shown in the "changed" column, which is what one looks for here. */
    if (t->deleted)
      g_file_info_set_attribute_uint64(info, G_FILE_ATTRIBUTE_TIME_MODIFIED, t->deleted);
    g_file_info_set_is_hidden(info, FALSE);
    g_ptr_array_add(out, info);
  }
  g_task_return_pointer(task, out, (GDestroyNotify)g_ptr_array_unref);
}

static void on_trash_listed(GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr(GPtrArray) items = g_task_propagate_pointer(G_TASK(res), NULL);
  if (!items)
    return; /* cancelled */
  FilesView *v = FILES_VIEW(source);
  v->searching = FALSE;
  g_list_store_splice(v->store, 0, g_list_model_get_n_items(G_LIST_MODEL(v->store)), items->pdata, items->len);
  queue_changed(v);
}

/* The free-space and write-permission answer belongs to the folder, not to the
 * selection. Ask the filesystem in the background when the folder loads and
 * answer status updates from the cached result. */
typedef struct {
  GWeakRef view;
  GFile *file;
  GCancellable *cancel;
  char *location;
  guint gen;
  gboolean writable;
} StatusQuery;

static void status_query_free(StatusQuery *q)
{
  g_weak_ref_clear(&q->view);
  g_clear_object(&q->file);
  g_clear_object(&q->cancel);
  g_free(q->location);
  g_free(q);
}

static void on_status_fs(GObject *source, GAsyncResult *res, gpointer data)
{
  StatusQuery *q = data;
  g_autoptr(GError) e = NULL;
  g_autoptr(GFileInfo) info = g_file_query_filesystem_info_finish(q->file, res, &e);
  g_autofree char *room = NULL;
  if (info && g_file_info_has_attribute(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE)) {
    g_autofree char *s = g_format_size(g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_FILESYSTEM_FREE));
    room = g_strdup_printf(", %s free", s);
  }
  FilesView *v = g_weak_ref_get(&q->view);
  if (v) {
    if (v->fs_gen == q->gen) {
      v->writable = q->writable;
      g_free(v->free_room);
      v->free_room = g_steal_pointer(&room);
      queue_changed(v);
    }
    g_object_unref(v);
  }
  status_query_free(q);
}

static void on_status_access(GObject *source, GAsyncResult *res, gpointer data)
{
  StatusQuery *q = data;
  g_autoptr(GError) e = NULL;
  g_autoptr(GFileInfo) info = g_file_query_info_finish(q->file, res, &e);
  if (e) {
    status_query_free(q);
    return;
  }
  q->writable = info && g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE);
  g_file_query_filesystem_info_async(q->file, G_FILE_ATTRIBUTE_FILESYSTEM_FREE, G_PRIORITY_DEFAULT,
                                     q->cancel, on_status_fs, q);
}

static void stop_status_query(FilesView *v)
{
  v->fs_gen++;
  if (v->fs_cancel) {
    g_cancellable_cancel(v->fs_cancel);
    g_clear_object(&v->fs_cancel);
  }
  g_clear_pointer(&v->free_room, g_free);
  v->writable = FALSE;
}

static void start_status_query(FilesView *v)
{
  stop_status_query(v);
  if (in_trash(v) || v->search)
    return;
  StatusQuery *q = g_new0(StatusQuery, 1);
  g_weak_ref_init(&q->view, v);
  q->file = g_file_new_for_path(v->location);
  q->cancel = g_cancellable_new();
  q->location = g_strdup(v->location);
  q->gen = v->fs_gen;
  v->fs_cancel = g_object_ref(q->cancel);
  g_file_query_info_async(q->file, G_FILE_ATTRIBUTE_ACCESS_CAN_WRITE, G_FILE_QUERY_INFO_NONE,
                          G_PRIORITY_DEFAULT, q->cancel, on_status_access, q);
}

static void stop_work(FilesView *v)
{
  g_clear_handle_id(&v->reload_id, g_source_remove);
  g_cancellable_cancel(v->busy);
  g_clear_object(&v->busy);
  v->searching = FALSE;
}

static void on_trash_changed(GFileMonitor *m, GFile *a, GFile *b, GFileMonitorEvent e, gpointer data);

static gboolean load_trash(gpointer data)
{
  FilesView *v = data;
  v->reload_id = 0;
  stop_work(v);
  v->busy = g_cancellable_new();
  v->searching = TRUE;
  g_ptr_array_set_size(v->monitors, 0);
  g_auto(GStrv) dirs = trash_dirs();
  for (int i = 0; dirs[i]; i++) {
    g_autoptr(GFile) f = g_file_new_build_filename(dirs[i], "files", NULL);
    GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_NONE, NULL, NULL);
    if (!m)
      continue;
    g_signal_connect_object(m, "changed", G_CALLBACK(on_trash_changed), v, 0);
    g_ptr_array_add(v->monitors, m);
  }
  g_autoptr(GTask) t = g_task_new(v, v->busy, on_trash_listed, NULL);
  g_task_set_task_data(t, g_strdup(v->search), g_free);
  g_task_run_in_thread(t, list_trash_thread);
  return G_SOURCE_REMOVE;
}

static void on_trash_changed(GFileMonitor *m, GFile *a, GFile *b, GFileMonitorEvent e, gpointer data)
{
  FilesView *v = data;
  if (in_trash(v) && !v->reload_id)
    v->reload_id = g_timeout_add(200, load_trash, v);
}

typedef struct { FilesView *view; GCancellable *c; GPtrArray *batch; gboolean last; GError *error; } Batch;
typedef struct { char *root; char *needle; gboolean hidden; guint found; gint64 flushed; GPtrArray *batch; FilesView *view; GCancellable *c; GError *error; } Search;

static gboolean add_batch(gpointer data)
{
  Batch *b = data;
  if (!g_cancellable_is_cancelled(b->c)) {
    FilesView *v = b->view;
    g_list_store_splice(v->store, g_list_model_get_n_items(G_LIST_MODEL(v->store)), 0, b->batch->pdata, b->batch->len);
    if (b->last)
      v->searching = FALSE;
    if (b->error) {
      g_clear_error(&v->error);
      v->error = g_steal_pointer(&b->error);
    }
    queue_changed(v);
  }
  g_clear_error(&b->error);
  g_ptr_array_unref(b->batch);
  g_object_unref(b->c);
  g_object_unref(b->view);
  g_free(b);
  return G_SOURCE_REMOVE;
}

static void flush(Search *s, gboolean last)
{
  Batch *b = g_new0(Batch, 1);
  b->view = g_object_ref(s->view);
  b->c = g_object_ref(s->c);
  b->batch = g_steal_pointer(&s->batch);
  b->last = last;
  b->error = g_steal_pointer(&s->error);
  s->batch = g_ptr_array_new_with_free_func(g_object_unref);
  s->flushed = g_get_monotonic_time();
  g_main_context_invoke(NULL, add_batch, b);
}

static char *fold(const char *text)
{
  g_autofree char *n = g_utf8_normalize(text, -1, G_NORMALIZE_ALL);
  return n ? g_utf8_casefold(n, -1) : g_ascii_strdown(text, -1);
}

static void search_dir(Search *s, GFile *dir, int depth)
{
  g_autoptr(GFileEnumerator) en = g_file_enumerate_children(dir, ATTRS, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, s->c, NULL);
  g_autoptr(GPtrArray) subdirs = g_ptr_array_new_with_free_func(g_object_unref);
  GFileInfo *info;
  while (en && s->found < MAX_RESULTS && (info = g_file_enumerator_next_file(en, s->c, NULL))) {
    g_autoptr(GFileInfo) own = info;
    if (g_file_info_get_is_hidden(info) && !s->hidden)
      continue;
    g_autoptr(GFile) f = g_file_get_child(dir, g_file_info_get_name(info));
    g_autofree char *name = fold(g_file_info_get_display_name(info));
    if (strstr(name, s->needle)) {
      g_file_info_set_attribute_object(info, "standard::file", G_OBJECT(f));
      g_ptr_array_add(s->batch, g_object_ref(info));
      s->found++;
    }
    /* Other drives have their own search; /proc and /sys never end. */
    if (info_is_dir(info) && !g_file_info_get_attribute_boolean(info, G_FILE_ATTRIBUTE_UNIX_IS_MOUNTPOINT))
      g_ptr_array_add(subdirs, g_object_ref(f));
    if (s->batch->len && g_get_monotonic_time() - s->flushed > 150000)
      flush(s, FALSE);
  }
  for (guint i = 0; i < subdirs->len && depth < 64 && s->found < MAX_RESULTS && !g_cancellable_is_cancelled(s->c); i++)
    search_dir(s, subdirs->pdata[i], depth + 1);
}

static gpointer search_thread(gpointer data)
{
  Search *s = data;
  g_autoptr(GFile) root = g_file_new_for_path(s->root);
  search_dir(s, root, 0);
  flush(s, TRUE);
  g_ptr_array_unref(s->batch);
  g_object_unref(s->c);
  g_object_unref(s->view);
  g_free(s->root);
  g_free(s->needle);
  g_free(s);
  return NULL;
}

/* --- Folders ------------------------------------------------------------- */

/* Not GtkDirectoryList: up to GTK 4.14 at least its monitor gets stuck when a file
 * vanishes right after it appeared, which is how most programs save. */
static gpointer list_thread(gpointer data)
{
  Search *s = data;
  g_autoptr(GFile) dir = g_file_new_for_path(s->root);
  g_autoptr(GError) e = NULL;
  g_autoptr(GFileEnumerator) en = g_file_enumerate_children(dir, ATTRS, G_FILE_QUERY_INFO_NONE, s->c, &e);
  GFileInfo *info;
  while (en && (info = g_file_enumerator_next_file(en, s->c, &e))) {
    g_autoptr(GFile) f = g_file_get_child(dir, g_file_info_get_name(info));
    g_file_info_set_attribute_object(info, "standard::file", G_OBJECT(f));
    g_ptr_array_add(s->batch, info);
    if (g_get_monotonic_time() - s->flushed > 200000)
      flush(s, FALSE);
  }
  s->error = g_steal_pointer(&e);
  flush(s, TRUE);
  g_ptr_array_unref(s->batch);
  g_object_unref(s->c);
  g_object_unref(s->view);
  g_free(s->root);
  g_free(s);
  return NULL;
}

typedef struct { char *dir; char **names; GFileInfo **infos; } Changes;

static void changes_free(gpointer p)
{
  Changes *c = p;
  for (int i = 0; c->names[i]; i++)
    g_clear_object(&c->infos[i]);
  g_free(c->infos);
  g_strfreev(c->names);
  g_free(c->dir);
  g_free(c);
}

static void changes_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  Changes *c = data;
  for (int i = 0; c->names[i] && !g_cancellable_is_cancelled(cancel); i++) {
    g_autoptr(GFile) f = g_file_new_build_filename(c->dir, c->names[i], NULL);
    c->infos[i] = g_file_query_info(f, ATTRS, G_FILE_QUERY_INFO_NONE, NULL, NULL);
    if (!c->infos[i]) /* a dangling link is there all the same */
      c->infos[i] = g_file_query_info(f, ATTRS, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
    if (c->infos[i])
      g_file_info_set_attribute_object(c->infos[i], "standard::file", G_OBJECT(f));
  }
  g_task_return_boolean(task, TRUE);
}

static void on_changes(GObject *source, GAsyncResult *res, gpointer data)
{
  if (!g_task_propagate_boolean(G_TASK(res), NULL))
    return;
  FilesView *v = FILES_VIEW(source);
  Changes *c = g_task_get_task_data(G_TASK(res));
  GListModel *m = G_LIST_MODEL(v->store);
  g_autoptr(GHashTable) index = g_hash_table_new(g_str_hash, g_str_equal);
  for (int i = 0; c->names[i]; i++)
    g_hash_table_insert(index, c->names[i], GINT_TO_POINTER(i + 1));

  /* Changed items keep their selection, although they are new objects. */
  g_autoptr(GHashTable) reselect = g_hash_table_new(g_str_hash, g_str_equal);
  g_autoptr(GPtrArray) sel = selected(v);
  for (guint i = 0; i < sel->len; i++) {
    int at = GPOINTER_TO_INT(g_hash_table_lookup(index, g_file_info_get_name(sel->pdata[i])));
    if (at && c->infos[at - 1])
      g_hash_table_add(reselect, c->names[at - 1]);
  }
  for (guint i = 0; i < g_list_model_get_n_items(m);) {
    g_autoptr(GFileInfo) old = g_list_model_get_item(m, i);
    int at = GPOINTER_TO_INT(g_hash_table_lookup(index, g_file_info_get_name(old)));
    if (!at) {
      i++;
    } else if (c->infos[at - 1]) {
      g_list_store_splice(v->store, i++, 1, (gpointer *)&c->infos[at - 1], 1);
      g_clear_object(&c->infos[at - 1]);
    } else {
      g_list_store_remove(v->store, i);
    }
  }
  for (int i = 0; c->names[i]; i++)
    if (c->infos[i])
      g_list_store_append(v->store, c->infos[i]);
  if (g_hash_table_size(reselect))
    for (guint i = 0; i < g_list_model_get_n_items(G_LIST_MODEL(v->selection)); i++) {
      g_autoptr(GFileInfo) info = g_list_model_get_item(G_LIST_MODEL(v->selection), i);
      if (g_hash_table_contains(reselect, g_file_info_get_name(info)))
        gtk_selection_model_select_item(GTK_SELECTION_MODEL(v->selection), i, FALSE);
    }
  queue_changed(v);
}

static gboolean apply_changes(gpointer data)
{
  FilesView *v = data;
  v->reload_id = 0;
  if (v->searching) { /* still listing: afterwards */
    v->reload_id = g_timeout_add(200, apply_changes, v);
    return G_SOURCE_REMOVE;
  }
  Changes *c = g_new0(Changes, 1);
  c->dir = g_strdup(v->location);
  c->names = (char **)g_hash_table_get_keys_as_array(v->dirty, NULL);
  c->infos = g_new0(GFileInfo *, g_hash_table_size(v->dirty) + 1);
  g_hash_table_steal_all(v->dirty);
  g_autoptr(GTask) t = g_task_new(v, v->busy, on_changes, NULL);
  g_task_set_task_data(t, c, changes_free);
  g_task_run_in_thread(t, changes_thread);
  return G_SOURCE_REMOVE;
}

static void on_dir_changed(GFileMonitor *m, GFile *a, GFile *b, GFileMonitorEvent e, gpointer data)
{
  FilesView *v = data;
  GFile *files[] = { a, b };
  if (v->search || in_trash(v))
    return;
  for (int i = 0; i < 2; i++) {
    g_autofree char *path = files[i] ? g_file_get_path(files[i]) : NULL;
    if (!path)
      continue;
    if (!strcmp(path, v->location)) {
      if (e == G_FILE_MONITOR_EVENT_DELETED || e == G_FILE_MONITOR_EVENT_UNMOUNTED) {
        /* The folder is gone: go to the nearest one that is left. */
        g_autofree char *up = g_path_get_dirname(path);
        while (!g_file_test(up, G_FILE_TEST_IS_DIR)) {
          char *next = g_path_get_dirname(up);
          g_free(up);
          up = next;
        }
        files_view_go(v, up);
        return;
      }
      continue;
    }
    g_autofree char *dir = g_path_get_dirname(path);
    if (!strcmp(dir, v->location))
      g_hash_table_add(v->dirty, g_path_get_basename(path));
  }
  if (g_hash_table_size(v->dirty) && !v->reload_id)
    v->reload_id = g_timeout_add(120, apply_changes, v);
}

static void load_folder(FilesView *v)
{
  g_autoptr(GFile) f = g_file_new_for_path(v->location);
  /* watch first, so that nothing falls between listing and watching */
  GFileMonitor *m = g_file_monitor_directory(f, G_FILE_MONITOR_WATCH_MOVES | G_FILE_MONITOR_WATCH_MOUNTS, NULL, NULL);
  if (m) {
    g_signal_connect_object(m, "changed", G_CALLBACK(on_dir_changed), v, 0);
    g_ptr_array_add(v->monitors, m);
  }
  v->busy = g_cancellable_new();
  v->searching = TRUE;
  Search *s = g_new0(Search, 1);
  s->root = g_strdup(v->location);
  s->batch = g_ptr_array_new_with_free_func(g_object_unref);
  s->view = g_object_ref(v);
  s->c = g_object_ref(v->busy);
  s->flushed = g_get_monotonic_time();
  g_thread_unref(g_thread_new("folder", list_thread, s));
}

/* --- Navigation ---------------------------------------------------------- */

static void load(FilesView *v)
{
  v->open_nav_gen++; /* a pending folder lookup must not undo later navigation */
  stop_work(v);
  start_status_query(v);
  g_ptr_array_set_size(v->monitors, 0);
  gtk_selection_model_unselect_all(GTK_SELECTION_MODEL(v->selection));
  g_list_store_remove_all(v->store);
  g_hash_table_remove_all(v->dirty);
  g_clear_error(&v->error);
  if (in_trash(v)) {
    load_trash(v);
  } else if (v->search) {
    v->busy = g_cancellable_new();
    v->searching = TRUE;
    Search *s = g_new0(Search, 1);
    s->root = g_strdup(v->location);
    s->needle = fold(v->search);
    s->hidden = prefs_int("hidden", 0);
    s->batch = g_ptr_array_new_with_free_func(g_object_unref);
    s->view = g_object_ref(v);
    s->c = g_object_ref(v->busy);
    s->flushed = g_get_monotonic_time();
    g_thread_unref(g_thread_new("search", search_thread, s));
  } else {
    load_folder(v);
  }
  queue_changed(v);
}

static char *clean(const char *location)
{
  if (g_str_has_prefix(location, "trash:"))
    return g_strdup(FILES_TRASH);
  if (g_str_has_prefix(location, "file:")) {
    char *p = g_filename_from_uri(location, NULL, NULL);
    return p ? p : g_strdup(g_get_home_dir());
  }
  if (*location == '~' && (!location[1] || location[1] == '/'))
    return g_build_filename(g_get_home_dir(), location + 1, NULL);
  return g_canonicalize_filename(location, g_get_home_dir());
}

static void set_location(FilesView *v, char *location /* taken */)
{
  g_free(v->location);
  v->location = location;
  g_clear_pointer(&v->search, g_free);
  load(v);
}

void files_view_go(FilesView *v, const char *location)
{
  char *to = clean(location);
  if (!g_strcmp0(to, v->location) && !v->search) {
    g_free(to);
    load(v);
    return;
  }
  if (v->location && strcmp(to, v->location)) {
    g_queue_push_head(&v->back, g_strdup(v->location));
    g_queue_clear_full(&v->forward, g_free);
  }
  set_location(v, to);
}

static void step(FilesView *v, GQueue *from, GQueue *to)
{
  if (!from->length)
    return;
  char *old = g_strdup(v->location);
  g_queue_push_head(to, g_strdup(old));
  char *next = g_queue_pop_head(from);
  /* Going up again selects the folder one came from. */
  g_autofree char *parent = g_path_get_dirname(old);
  if (!g_strcmp0(parent, next)) {
    g_free(v->want_selected);
    v->want_selected = g_strdup(old);
  }
  g_free(old);
  set_location(v, next);
}
void files_view_back(FilesView *v) { step(v, &v->back, &v->forward); }
void files_view_forward(FilesView *v) { step(v, &v->forward, &v->back); }
gboolean files_view_can_back(FilesView *v) { return v->back.length > 0; }
gboolean files_view_can_forward(FilesView *v) { return v->forward.length > 0; }
gboolean files_view_can_up(FilesView *v) { return !in_trash(v) && strcmp(v->location, "/"); }

void files_view_up(FilesView *v)
{
  if (!files_view_can_up(v))
    return;
  g_autofree char *up = g_path_get_dirname(v->location);
  g_free(v->want_selected);
  v->want_selected = g_strdup(v->location);
  files_view_go(v, up);
}

void files_view_select(FilesView *v, const char *path)
{
  g_free(v->want_selected);
  v->want_selected = g_strdup(path);
  queue_changed(v);
}

const char *files_view_get_location(FilesView *v) { return v->location; }
const char *files_view_get_search(FilesView *v) { return v->search; }

char *files_view_get_title(FilesView *v)
{
  if (v->search)
    return g_strdup_printf("Search: %s", v->search);
  if (in_trash(v))
    return g_strdup("Trash");
  if (!strcmp(v->location, g_get_home_dir()))
    return g_strdup("Home");
  if (!strcmp(v->location, "/"))
    return g_strdup("System");
  return g_filename_display_basename(v->location);
}

char *files_view_get_status(FilesView *v)
{
  guint n = g_list_model_get_n_items(G_LIST_MODEL(v->sorted));
  g_autoptr(GPtrArray) sel = selected(v);
  if (sel->len) {
    guint64 size = 0;
    guint files = 0;
    for (guint i = 0; i < sel->len; i++)
      if (!info_is_dir(sel->pdata[i])) {
        size += g_file_info_get_attribute_uint64(sel->pdata[i], G_FILE_ATTRIBUTE_STANDARD_SIZE);
        files++;
      }
    g_autofree char *s = g_format_size(size);
    return g_strdup_printf("%u of %u selected%s%s", sel->len, n, files ? ", " : "", files ? s : "");
  }
  if (v->searching && v->search)
    return g_strdup_printf("Searching… %u found", n);
  if (v->search && g_list_model_get_n_items(G_LIST_MODEL(v->store)) >= MAX_RESULTS)
    return g_strdup_printf("The first %u results", n);
  const char *room = !in_trash(v) && !v->search ? v->free_room : NULL;
  return g_strdup_printf("%u %s%s", n, n == 1 ? "item" : "items", room ? room : "");
}

void files_view_search(FilesView *v, const char *text)
{
  if (text && !*text)
    text = NULL;
  if (!g_strcmp0(text, v->search))
    return;
  g_free(v->search);
  v->search = g_strdup(text);
  load(v);
}

void files_view_focus(FilesView *v)
{
  GtkWidget *w = gtk_stack_get_visible_child(GTK_STACK(v->stack));
  if (GTK_IS_SCROLLED_WINDOW(w))
    gtk_widget_grab_focus(gtk_scrolled_window_get_child(GTK_SCROLLED_WINDOW(w)));
}

/* --- Opening ------------------------------------------------------------- */

/* Resolve the target kind (following links) together with the MIME type. A
 * separate synchronous is-directory stat would still block row activation.
 * Resolve a bounded multi-selection in order, without waiting for a later
 * slow item before dispatching an earlier one. */
typedef struct {
  GWeakRef view;
  GCancellable *cancel;
  GPtrArray *files;               /* GFile, in selection order */
  guint next, nav_gen;
  gboolean folders_in_tabs, directory;
  GAppInfo *app;
} OpenRequest;

typedef struct {
  GWeakRef view;
  GAppInfo *app;
  GList *uris;
  GdkAppLaunchContext *context;
} OpenLaunch;

static void open_request_free(OpenRequest *r)
{
  g_weak_ref_clear(&r->view);
  g_object_unref(r->cancel);
  g_ptr_array_unref(r->files);
  g_clear_object(&r->app);
  g_free(r);
}

static void open_query_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  OpenRequest *r = data;
  if (g_task_return_error_if_cancelled(task))
    return;
  GFile *f = r->files->pdata[r->next];
  g_autoptr(GError) error = NULL;
  g_autoptr(GFileInfo) real = g_file_query_info(f, "standard::type,standard::content-type",
                                                G_FILE_QUERY_INFO_NONE, cancel, &error);
  if (!real) {
    g_task_return_error(task, g_steal_pointer(&error));
    return;
  }
  if (g_task_return_error_if_cancelled(task))
    return;
  r->directory = info_is_dir(real);
  if (!r->directory)
    r->app = g_app_info_get_default_for_type(info_type(real), FALSE);
  g_task_return_boolean(task, TRUE);
}

static void on_open_launched(GObject *source, GAsyncResult *result, gpointer data)
{
  OpenLaunch *l = data;
  g_autoptr(GError) error = NULL;
  if (!g_app_info_launch_uris_finish(l->app, result, &error)) {
    g_autoptr(FilesView) v = g_weak_ref_get(&l->view);
    if (v && gtk_widget_get_root(GTK_WIDGET(v)))
      andesite_toast(GTK_WIDGET(v), "%s", error ? error->message : "Cannot open the file");
  } else {
    GtkRecentManager *recent = gtk_recent_manager_get_default();
    if (recent)
      gtk_recent_manager_add_item(recent, l->uris->data);
  }
  g_weak_ref_clear(&l->view);
  g_object_unref(l->app);
  g_clear_object(&l->context);
  g_list_free_full(l->uris, g_free);
  g_free(l);
}

static void open_next(OpenRequest *r);

static void on_open_queried(GObject *source, GAsyncResult *result, gpointer data)
{
  OpenRequest *r = data;
  g_autoptr(GError) error = NULL;
  gboolean ok = g_task_propagate_boolean(G_TASK(result), &error);
  g_autoptr(FilesView) v = g_weak_ref_get(&r->view);
  if (!v || g_cancellable_is_cancelled(r->cancel)) {
    open_request_free(r);
    return;
  }

  GFile *f = r->files->pdata[r->next];
  if (!ok) {
    andesite_toast(GTK_WIDGET(v), "The target of this link does not exist");
  } else if (r->directory) {
    g_autofree char *path = g_file_get_path(f);
    if (r->folders_in_tabs)
      g_signal_emit(v, signals[OPEN_TAB], 0, path);
    else if (r->nav_gen == v->open_nav_gen)
      files_view_go(v, path);
  } else if (!r->app) {
    g_autofree char *path = g_file_get_path(f);
    files_open_with(GTK_WIDGET(v), path);
  } else {
    OpenLaunch *l = g_new0(OpenLaunch, 1);
    g_weak_ref_init(&l->view, v);
    l->app = g_steal_pointer(&r->app);
    l->uris = g_list_append(NULL, g_file_get_uri(f));
    l->context = gdk_display_get_app_launch_context(gtk_widget_get_display(GTK_WIDGET(v)));
    /* Once dispatched, a launch was requested; closing the tab need not kill it. */
    g_app_info_launch_uris_async(l->app, l->uris, G_APP_LAUNCH_CONTEXT(l->context),
                                 NULL, on_open_launched, l);
  }

  if (++r->next < r->files->len && !g_cancellable_is_cancelled(r->cancel))
    open_next(r);
  else
    open_request_free(r);
}

static void open_next(OpenRequest *r)
{
  /* The completion owns r until the next task is started or the queue ends. */
  g_autoptr(GTask) t = g_task_new(NULL, r->cancel, on_open_queried, r);
  g_task_set_task_data(t, r, NULL);
  g_task_run_in_thread(t, open_query_thread);
}

static void open_items(FilesView *v, GPtrArray *items)
{
  if (!items->len)
    return;
  if (in_trash(v)) {
    andesite_toast(GTK_WIDGET(v), "Restore this first, to open it");
    return;
  }
  if (items->len > 20) {
    andesite_toast(GTK_WIDGET(v), "Select at most 20 items to open them together");
    return;
  }
  g_autoptr(GPtrArray) files = g_ptr_array_new_with_free_func(g_object_unref);
  for (guint i = 0; i < items->len; i++) {
    g_autofree char *path = info_path(items->pdata[i]);
    if (path)
      g_ptr_array_add(files, g_file_new_for_path(path));
  }
  if (!files->len)
    return;
  if (!v->open_cancel)
    v->open_cancel = g_cancellable_new();
  OpenRequest *r = g_new0(OpenRequest, 1);
  g_weak_ref_init(&r->view, v);
  r->cancel = g_object_ref(v->open_cancel);
  r->files = g_steal_pointer(&files);
  r->folders_in_tabs = items->len > 1;
  r->nav_gen = ++v->open_nav_gen;
  open_next(r);
}

static void open_info(FilesView *v, GFileInfo *info)
{
  g_autoptr(GPtrArray) items = g_ptr_array_new();
  g_ptr_array_add(items, info);
  open_items(v, items);
}

static void on_activate(GtkWidget *w, guint pos, gpointer data)
{
  FilesView *v = data;
  g_autoptr(GFileInfo) info = g_list_model_get_item(G_LIST_MODEL(v->selection), pos);
  if (info)
    open_info(v, info);
}

static void act_open(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesView *v = data;
  g_autoptr(GPtrArray) items = selected(v);
  open_items(v, items);
}

static void act_open_tab(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesView *v = data;
  g_auto(GStrv) paths = selected_paths(v);
  for (int i = 0; paths[i]; i++)
    if (g_file_test(paths[i], G_FILE_TEST_IS_DIR))
      g_signal_emit(v, signals[OPEN_TAB], 0, paths[i]);
}

static void act_open_with(GSimpleAction *a, GVariant *p, gpointer data)
{
  g_auto(GStrv) paths = selected_paths(data);
  if (paths[0])
    files_open_with(data, paths[0]);
}

static void act_show_in_folder(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesView *v = data;
  g_auto(GStrv) paths = selected_paths(v);
  if (!paths[0])
    return;
  g_autofree char *dir = g_path_get_dirname(paths[0]);
  files_view_select(v, paths[0]);
  files_view_go(v, dir);
}

static void act_terminal(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesView *v = data;
  g_auto(GStrv) paths = selected_paths(v);
  const char *dir = paths[0] && !paths[1] && g_file_test(paths[0], G_FILE_TEST_IS_DIR) ? paths[0] : v->location;
  g_autoptr(GError) e = NULL;
  g_autofree char *arg = g_strconcat("--working-directory=", dir, NULL);
  const char *argv[] = { "foot", arg, NULL };
  if (!g_spawn_async(dir, (char **)argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &e))
    andesite_toast(GTK_WIDGET(v), "Cannot open the terminal: %s", e->message);
}

/* --- Clipboard ----------------------------------------------------------- */

static void copy_or_cut(FilesView *v, gboolean cut)
{
  g_auto(GStrv) paths = selected_paths(v);
  if (!*paths)
    return;
  g_autoptr(GString) text = g_string_new(cut ? "cut" : "copy");
  GSList *files = NULL;
  for (int i = 0; paths[i]; i++) {
    GFile *f = g_file_new_for_path(paths[i]);
    g_autofree char *uri = g_file_get_uri(f);
    g_string_append_printf(text, "\n%s", uri);
    files = g_slist_prepend(files, f);
  }
  files = g_slist_reverse(files);
  g_autoptr(GBytes) bytes = g_bytes_new(text->str, text->len);
  GdkFileList *list = gdk_file_list_new_from_list(files);
  GdkContentProvider *parts[] = {
    gdk_content_provider_new_for_bytes(COPIED_FILES, bytes),
    gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, list),
  };
  g_autoptr(GdkContentProvider) all = gdk_content_provider_new_union(parts, 2);
  gdk_clipboard_set_content(gtk_widget_get_clipboard(GTK_WIDGET(v)), all);
  g_boxed_free(GDK_TYPE_FILE_LIST, list);
  g_slist_free_full(files, g_object_unref);
  guint n = g_strv_length(paths);
  andesite_toast(GTK_WIDGET(v), cut ? "%u %s to move: paste where you want it" : "%u %s copied", n, n == 1 ? "item" : "items");
}

typedef struct { FilesView *view; char *dest; } Paste;
static void paste_free(Paste *p)
{
  g_object_unref(p->view);
  g_free(p->dest);
  g_free(p);
}

static void after_cut(gboolean ok, GPtrArray *results, gpointer display)
{
  /* what was cut is gone, so the clipboard must not offer it again */
  if (ok)
    gdk_clipboard_set_content(gdk_display_get_clipboard(display), NULL);
}

static void on_paste_text(GObject *source, GAsyncResult *res, gpointer data)
{
  Paste *p = data;
  g_autofree char *text = NULL;
  gsize len = 0;
  g_autoptr(GOutputStream) out = G_OUTPUT_STREAM(g_object_ref(source));
  if (g_output_stream_splice_finish(out, res, NULL) >= 0) {
    len = g_memory_output_stream_get_data_size(G_MEMORY_OUTPUT_STREAM(out));
    text = g_strndup(g_memory_output_stream_get_data(G_MEMORY_OUTPUT_STREAM(out)), len);
  }
  if (text) {
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    g_autoptr(GStrvBuilder) b = g_strv_builder_new();
    guint n = 0;
    gboolean cut = lines[0] && !strcmp(g_strchomp(lines[0]), "cut");
    for (int i = 1; lines[0] && lines[i]; i++) {
      g_autofree char *path = *g_strchomp(lines[i]) ? g_filename_from_uri(lines[i], NULL, NULL) : NULL;
      if (path) {
        g_strv_builder_add(b, path);
        n++;
      }
    }
    g_auto(GStrv) paths = g_strv_builder_end(b);
    if (n)
      files_job_start(GTK_WIDGET(p->view), file_op_new(cut ? OP_MOVE : OP_COPY, (const char *const *)paths, p->dest), TRUE,
                      cut ? after_cut : NULL, gtk_widget_get_display(GTK_WIDGET(p->view)));
  }
  paste_free(p);
}

static void on_paste_stream(GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr(GInputStream) in = gdk_clipboard_read_finish(GDK_CLIPBOARD(source), res, NULL, NULL);
  if (!in) {
    paste_free(data);
    return;
  }
  g_autoptr(GOutputStream) out = g_memory_output_stream_new_resizable();
  g_output_stream_splice_async(out, in, G_OUTPUT_STREAM_SPLICE_CLOSE_SOURCE | G_OUTPUT_STREAM_SPLICE_CLOSE_TARGET,
                               G_PRIORITY_DEFAULT, NULL, on_paste_text, data);
}

static void on_paste_files(GObject *source, GAsyncResult *res, gpointer data)
{
  Paste *p = data;
  const GValue *value = gdk_clipboard_read_value_finish(GDK_CLIPBOARD(source), res, NULL);
  if (value && G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST)) {
    g_autoptr(GSList) files = gdk_file_list_get_files(g_value_get_boxed(value));
    files_transfer(GTK_WIDGET(p->view), files, p->dest, GDK_ACTION_COPY);
  }
  paste_free(p);
}

static void on_paste_image(GObject *source, GAsyncResult *res, gpointer data)
{
  Paste *p = data;
  g_autoptr(GError) e = NULL;
  g_autoptr(GdkTexture) t = gdk_clipboard_read_texture_finish(GDK_CLIPBOARD(source), res, &e);
  if (!t) {
    andesite_toast(GTK_WIDGET(p->view), "%s", e ? e->message : "Cannot paste the image");
    paste_free(p);
    return;
  }
  g_autofree char *path = ops_create(p->dest, "Pasted image.png", FALSE, &e);
  if (!path) {
    andesite_toast(GTK_WIDGET(p->view), "%s", e->message);
  } else if (!gdk_texture_save_to_png(t, path)) {
    unlink(path);
    andesite_toast(GTK_WIDGET(p->view), "Cannot save the pasted image");
  } else {
    files_undo_push_created(path);
    files_view_select(p->view, path);
  }
  paste_free(p);
}

static void paste_into(FilesView *v, const char *dest)
{
  GdkClipboard *c = gtk_widget_get_clipboard(GTK_WIDGET(v));
  GdkContentFormats *f = gdk_clipboard_get_formats(c);
  Paste *p = g_new0(Paste, 1);
  p->view = g_object_ref(v);
  p->dest = g_strdup(dest);
  if (gdk_content_formats_contain_mime_type(f, COPIED_FILES))
    gdk_clipboard_read_async(c, (const char *[]){ COPIED_FILES, NULL }, G_PRIORITY_DEFAULT, NULL, on_paste_stream, p);
  else if (gdk_content_formats_contain_gtype(f, GDK_TYPE_FILE_LIST) || gdk_content_formats_contain_mime_type(f, "text/uri-list"))
    gdk_clipboard_read_value_async(c, GDK_TYPE_FILE_LIST, G_PRIORITY_DEFAULT, NULL, on_paste_files, p);
  else if (gdk_content_formats_contain_gtype(f, GDK_TYPE_TEXTURE) || gdk_content_formats_contain_mime_type(f, "image/png"))
    gdk_clipboard_read_texture_async(c, NULL, on_paste_image, p);
  else {
    andesite_toast(GTK_WIDGET(v), "There are no files to paste");
    paste_free(p);
  }
}

static void act_cut(GSimpleAction *a, GVariant *p, gpointer v) { copy_or_cut(v, TRUE); }
static void act_copy(GSimpleAction *a, GVariant *p, gpointer v) { copy_or_cut(v, FALSE); }
static void act_paste(GSimpleAction *a, GVariant *p, gpointer v) { paste_into(v, FILES_VIEW(v)->location); }

/* --- Changing things ----------------------------------------------------- */

static void act_trash(GSimpleAction *a, GVariant *p, gpointer v)
{
  g_auto(GStrv) paths = selected_paths(v);
  if (*paths)
    files_jobs_trash(v, (const char *const *)paths);
}

static void act_delete(GSimpleAction *a, GVariant *p, gpointer v)
{
  g_auto(GStrv) paths = selected_paths(v);
  if (*paths)
    files_jobs_delete(v, (const char *const *)paths);
}

static void act_restore(GSimpleAction *a, GVariant *p, gpointer v)
{
  g_auto(GStrv) paths = selected_paths(v);
  if (*paths)
    files_job_start(v, file_op_new(OP_RESTORE, (const char *const *)paths, NULL), FALSE, NULL, NULL);
}

static void act_empty_trash(GSimpleAction *a, GVariant *p, gpointer v) { files_jobs_empty_trash(v); }

/* A small dialog asking for a name. */
typedef struct {
  FilesView *view;
  AdwDialog *dialog;
  GtkWidget *entry, *hint;
  char *response;
  void (*accept)(FilesView *v, const char *name, const char *data);
  char *data;
} Ask;

static void ask_free(gpointer p)
{
  Ask *a = p;
  g_object_unref(a->view);
  g_free(a->response);
  g_free(a->data);
  g_free(a);
}

static void on_ask_changed(GtkEditable *e, gpointer data)
{
  Ask *a = data;
  const char *text = gtk_editable_get_text(e), *problem = ops_name_problem(text);
  gtk_label_set_label(GTK_LABEL(a->hint), problem && *text ? problem : *text == '.' ? "Names starting with a dot are hidden" : "");
  adw_alert_dialog_set_response_enabled(ADW_ALERT_DIALOG(a->dialog), a->response, !problem);
}

static void on_ask_response(AdwAlertDialog *d, const char *response, gpointer data)
{
  Ask *a = data;
  if (strcmp(response, a->response))
    return;
  g_autofree char *name = g_filename_from_utf8(gtk_editable_get_text(GTK_EDITABLE(a->entry)), -1, NULL, NULL, NULL);
  if (name && !ops_name_problem(name))
    a->accept(a->view, name, a->data);
}

static void ask_name(FilesView *v, const char *heading, const char *button, const char *initial, gboolean stem,
                     void (*accept)(FilesView *, const char *, const char *), const char *data)
{
  Ask *a = g_new0(Ask, 1);
  a->view = g_object_ref(v);
  a->accept = accept;
  a->data = g_strdup(data);
  a->response = g_strdup("ok");
  a->dialog = adw_alert_dialog_new(heading, NULL);
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(a->dialog), "cancel", "_Cancel", "ok", button, NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(a->dialog), "ok", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(a->dialog), "ok");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(a->dialog), "cancel");
  a->entry = gtk_entry_new();
  gtk_entry_set_activates_default(GTK_ENTRY(a->entry), TRUE);
  andesite_label(a->entry, "Name");
  a->hint = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(a->hint), 0);
  gtk_label_set_wrap(GTK_LABEL(a->hint), TRUE);
  gtk_widget_add_css_class(a->hint, "caption");
  gtk_widget_add_css_class(a->hint, "dim-label");
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_box_append(GTK_BOX(box), a->entry);
  gtk_box_append(GTK_BOX(box), a->hint);
  adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(a->dialog), box);
  g_signal_connect(a->entry, "changed", G_CALLBACK(on_ask_changed), a);
  g_signal_connect(a->dialog, "response", G_CALLBACK(on_ask_response), a);
  g_object_set_data_full(G_OBJECT(a->dialog), "ask", a, ask_free);
  gtk_editable_set_text(GTK_EDITABLE(a->entry), initial);
  on_ask_changed(GTK_EDITABLE(a->entry), a);
  adw_dialog_set_focus(a->dialog, a->entry);
  adw_dialog_present(a->dialog, GTK_WIDGET(v));
  gtk_widget_grab_focus(a->entry);
  const char *dot = stem ? strrchr(initial, '.') : NULL;
  gtk_editable_select_region(GTK_EDITABLE(a->entry), 0, dot && dot != initial ? g_utf8_pointer_to_offset(initial, dot) : -1);
}

static void do_rename(FilesView *v, const char *name, const char *path)
{
  g_autoptr(GError) e = NULL;
  g_autofree char *to = ops_rename(path, name, &e);
  if (!to) {
    andesite_toast(GTK_WIDGET(v), "%s", e->message);
    return;
  }
  if (strcmp(path, to))
    files_undo_push_rename(path, to);
  files_view_select(v, to);
  /* Search results are not watched: list them again so the old name is gone. */
  if (v->search)
    load(v);
}

static void act_rename(GSimpleAction *a, GVariant *p, gpointer v)
{
  g_auto(GStrv) paths = selected_paths(v);
  if (!paths[0] || paths[1])
    return;
  g_autofree char *name = g_filename_display_basename(paths[0]);
  ask_name(v, "Rename", "_Rename", name, !g_file_test(paths[0], G_FILE_TEST_IS_DIR), do_rename, paths[0]);
}

static void do_create(FilesView *v, const char *name, const char *kind)
{
  g_autoptr(GError) e = NULL;
  g_autofree char *path = ops_create(v->location, name, !strcmp(kind, "folder"), &e);
  if (!path) {
    andesite_toast(GTK_WIDGET(v), "%s", e->message);
    return;
  }
  files_undo_push_created(path);
  files_view_select(v, path);
}
static void act_new_folder(GSimpleAction *a, GVariant *p, gpointer v) { ask_name(v, "New Folder", "_Create", "New folder", FALSE, do_create, "folder"); }
static void act_new_file(GSimpleAction *a, GVariant *p, gpointer v) { ask_name(v, "New File", "_Create", "New file.txt", TRUE, do_create, "file"); }

typedef struct { FilesView *view; FilesJob *job; } ArchiveWork;

static void on_archive_done(GObject *source, GAsyncResult *res, gpointer data)
{
  ArchiveWork *w = data;
  g_autoptr(GError) e = NULL;
  g_autofree char *path = archive_finish(res, &e);
  files_job_end(w->job);
  if (path) {
    files_undo_push_created(path);
    files_view_select(w->view, path);
  } else if (!g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    andesite_toast(GTK_WIDGET(w->view), "%s", e->message);
  }
  g_object_unref(w->view);
  g_free(w);
}

static void act_extract(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesView *v = data;
  g_auto(GStrv) paths = selected_paths(v);
  if (!paths[0])
    return;
  g_autoptr(GCancellable) c = g_cancellable_new();
  g_autofree char *name = g_filename_display_basename(paths[0]), *title = g_strdup_printf("Extracting “%s”", name);
  ArchiveWork *w = g_new0(ArchiveWork, 1);
  w->view = g_object_ref(v);
  w->job = files_job_begin(title, c);
  archive_extract_async(paths[0], NULL, c, on_archive_done, w);
}

static void do_compress(FilesView *v, const char *name, const char *data)
{
  g_auto(GStrv) paths = selected_paths(v);
  if (!paths[0])
    return;
  g_autoptr(GStrvBuilder) b = g_strv_builder_new();
  for (int i = 0; paths[i]; i++) {
    g_autofree char *base = g_path_get_basename(paths[i]);
    g_strv_builder_add(b, base);
  }
  g_auto(GStrv) names = g_strv_builder_end(b);
  g_autofree char *full = archive_supported(name) ? g_strdup(name) : g_strconcat(name, ".zip", NULL);
  g_autofree char *title = g_strdup_printf("Creating “%s”", full);
  g_autoptr(GCancellable) c = g_cancellable_new();
  ArchiveWork *w = g_new0(ArchiveWork, 1);
  w->view = g_object_ref(v);
  w->job = files_job_begin(title, c);
  archive_create_async(v->location, (const char *const *)names, full, c, on_archive_done, w);
}

static void act_compress(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesView *v = data;
  g_auto(GStrv) paths = selected_paths(v);
  if (!paths[0])
    return;
  g_autofree char *base = g_filename_display_basename(paths[1] ? v->location : paths[0]);
  if (!paths[1] && !g_file_test(paths[0], G_FILE_TEST_IS_DIR) && strrchr(base, '.') > base)
    *strrchr(base, '.') = 0;
  g_autofree char *name = g_strconcat(!strcmp(base, "/") ? "Archive" : base, ".zip", NULL);
  ask_name(v, "Compress (.zip, .tar.gz, .tar.xz or .tar.zst)", "_Compress", name, TRUE, do_compress, NULL);
}

static void act_properties(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesView *v = data;
  g_auto(GStrv) paths = selected_paths(v);
  if (!paths[0]) {
    const char *here[] = { v->location, NULL };
    files_properties(GTK_WIDGET(v), here);
  } else {
    files_properties(GTK_WIDGET(v), (const char *const *)paths);
  }
}

static void act_undo(GSimpleAction *a, GVariant *p, gpointer v) { files_undo(v); }
static void act_select_all(GSimpleAction *a, GVariant *p, gpointer v) { gtk_selection_model_select_all(GTK_SELECTION_MODEL(FILES_VIEW(v)->selection)); }

/* --- Context menu -------------------------------------------------------- */

static void menu_add(GMenu *m, const char *label, const char *action)
{
  g_autoptr(GMenuItem) i = g_menu_item_new(label, action);
  g_menu_item_set_attribute(i, "hidden-when", "s", "action-disabled");
  g_menu_append_item(m, i);
}

static void show_menu(FilesView *v, GtkWidget *over, double x, double y)
{
  g_autoptr(GMenu) menu = g_menu_new();
  g_autoptr(GtkBitset) set = gtk_selection_model_get_selection(GTK_SELECTION_MODEL(v->selection));
  gboolean any = !gtk_bitset_is_empty(set);
  static const char *const with_items[][3] = {
    { "0", "_Open", "view.open" }, { "0", "Open in New _Tab", "view.open-tab" }, { "0", "Open _With…", "view.open-with" },
    { "0", "Show in _Folder", "view.show-in-folder" }, { "0", "_Restore", "view.restore" },
    { "1", "Cu_t", "view.cut" }, { "1", "_Copy", "view.copy" },
    { "2", "Rena_me…", "view.rename" }, { "2", "_Extract Here", "view.extract" }, { "2", "Com_press…", "view.compress" },
    { "3", "Move to T_rash", "view.trash" }, { "3", "_Delete for Good…", "view.delete" },
    { "4", "Open Term_inal Here", "view.terminal" }, { "4", "_Properties", "view.properties" },
  };
  static const char *const background[][3] = {
    { "0", "New _Folder…", "view.new-folder" }, { "0", "_New File…", "view.new-file" },
    { "1", "_Paste", "view.paste" }, { "1", "Select _All", "view.select-all" }, { "1", "_Undo", "view.undo" },
    { "2", "_Empty Trash…", "view.empty-trash" },
    { "3", "Open Term_inal Here", "view.terminal" }, { "3", "P_roperties", "view.properties" },
  };
  const char *const (*items)[3] = any ? with_items : background;
  guint n = any ? G_N_ELEMENTS(with_items) : G_N_ELEMENTS(background);
  GMenu *section = NULL;
  const char *current = NULL;
  g_autoptr(GPtrArray) sections = g_ptr_array_new_with_free_func(g_object_unref);
  for (guint i = 0; i < n; i++) {
    if (g_strcmp0(current, items[i][0])) {
      section = g_menu_new();
      g_ptr_array_add(sections, section);
      g_menu_append_section(menu, NULL, G_MENU_MODEL(section));
      current = items[i][0];
    }
    /* Deleting for good is offered in the trash; elsewhere it is Shift+Delete. */
    if (!strcmp(items[i][2], "view.delete") && !in_trash(v))
      continue;
    menu_add(section, items[i][1], items[i][2]);
  }
  gtk_popover_menu_set_menu_model(GTK_POPOVER_MENU(v->popover), G_MENU_MODEL(menu));
  graphene_point_t p;
  if (!gtk_widget_compute_point(over, GTK_WIDGET(v), &GRAPHENE_POINT_INIT(x, y), &p))
    return;
  gtk_popover_set_pointing_to(GTK_POPOVER(v->popover), &(GdkRectangle){ p.x, p.y, 1, 1 });
  gtk_popover_popup(GTK_POPOVER(v->popover));
}

/* The position of the item under a cell widget, or GTK_INVALID_LIST_POSITION. */
static guint cell_position(GtkWidget *w)
{
  GtkListItem *li = g_object_get_data(G_OBJECT(w), "item");
  return li ? gtk_list_item_get_position(li) : GTK_INVALID_LIST_POSITION;
}

static void on_cell_right(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
  FilesView *v = data;
  GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g));
  guint pos = cell_position(w);
  gtk_gesture_set_state(GTK_GESTURE(g), GTK_EVENT_SEQUENCE_CLAIMED);
  if (pos != GTK_INVALID_LIST_POSITION && !gtk_selection_model_is_selected(GTK_SELECTION_MODEL(v->selection), pos))
    gtk_selection_model_select_item(GTK_SELECTION_MODEL(v->selection), pos, TRUE);
  if (v->status_id) { /* the actions must match before the menu is built */
    g_clear_handle_id(&v->status_id, g_source_remove);
    emit_changed(v);
  }
  show_menu(v, w, x, y);
}

static void on_background_right(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
  FilesView *v = data;
  gtk_selection_model_unselect_all(GTK_SELECTION_MODEL(v->selection));
  g_clear_handle_id(&v->status_id, g_source_remove);
  emit_changed(v);
  show_menu(v, gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)), x, y);
}

static void on_cell_middle(GtkGestureClick *g, int n, double x, double y, gpointer data)
{
  FilesView *v = data;
  guint pos = cell_position(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(g)));
  g_autoptr(GFileInfo) info = g_list_model_get_item(G_LIST_MODEL(v->selection), pos);
  g_autofree char *path = info ? info_path(info) : NULL;
  if (path && !in_trash(v) && g_file_test(path, G_FILE_TEST_IS_DIR))
    g_signal_emit(v, signals[OPEN_TAB], 0, path);
}

/* --- Dragging ------------------------------------------------------------ */

static GdkContentProvider *on_drag_prepare(GtkDragSource *s, double x, double y, gpointer data)
{
  FilesView *v = data;
  GtkWidget *w = gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(s));
  guint pos = cell_position(w);
  if (pos == GTK_INVALID_LIST_POSITION || in_trash(v))
    return NULL;
  if (!gtk_selection_model_is_selected(GTK_SELECTION_MODEL(v->selection), pos))
    gtk_selection_model_select_item(GTK_SELECTION_MODEL(v->selection), pos, TRUE);
  g_auto(GStrv) paths = selected_paths(v);
  GSList *files = NULL;
  for (int i = g_strv_length(paths) - 1; i >= 0; i--)
    files = g_slist_prepend(files, g_file_new_for_path(paths[i]));
  if (!files)
    return NULL;
  g_autoptr(GdkPaintable) icon = gtk_widget_paintable_new(w);
  gtk_drag_source_set_icon(s, icon, x, y);
  GdkFileList *list = gdk_file_list_new_from_list(files);
  GdkContentProvider *p = gdk_content_provider_new_typed(GDK_TYPE_FILE_LIST, list);
  g_boxed_free(GDK_TYPE_FILE_LIST, list);
  g_slist_free_full(files, g_object_unref);
  return p;
}

static const char *cell_dest(GtkWidget *w)
{
  /* a folder in the grid or list accepts files; other cells leave it to the background */
  static char *path;
  GtkListItem *li = g_object_get_data(G_OBJECT(w), "item");
  GFileInfo *info = li ? gtk_list_item_get_item(li) : NULL;
  FilesView *v = FILES_VIEW(gtk_widget_get_ancestor(w, FILES_TYPE_VIEW));
  g_clear_pointer(&path, g_free);
  if (info && info_is_dir(info) && v && !in_trash(v))
    path = info_path(info);
  return path;
}

static const char *view_dest(GtkWidget *w)
{
  FilesView *v = FILES_VIEW(gtk_widget_get_ancestor(w, FILES_TYPE_VIEW));
  return v && !v->search ? v->location : NULL;
}

/* --- Cells --------------------------------------------------------------- */

static void add_cell_controllers(FilesView *v, GtkWidget *w, GtkListItem *item)
{
  g_object_set_data(G_OBJECT(w), "item", item);
  GtkGesture *right = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
  g_signal_connect(right, "pressed", G_CALLBACK(on_cell_right), v);
  gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(right));
  GtkGesture *middle = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(middle), GDK_BUTTON_MIDDLE);
  g_signal_connect(middle, "released", G_CALLBACK(on_cell_middle), v);
  gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(middle));
  GtkDragSource *drag = gtk_drag_source_new();
  gtk_drag_source_set_actions(drag, GDK_ACTION_COPY | GDK_ACTION_MOVE);
  g_signal_connect(drag, "prepare", G_CALLBACK(on_drag_prepare), v);
  gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(drag));
  gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(files_drop_target_new(cell_dest)));
}

static void on_thumb(GdkTexture *texture, gpointer image)
{
  gtk_image_set_from_paintable(image, GDK_PAINTABLE(texture));
}

static void set_icon(GtkWidget *image, GFileInfo *info, int size)
{
  GCancellable *old = g_object_get_data(G_OBJECT(image), "thumb");
  if (old)
    g_cancellable_cancel(old);
  g_object_set_data(G_OBJECT(image), "thumb", NULL);
  gtk_image_set_pixel_size(GTK_IMAGE(image), size);
  if (!info)
    return;
  g_autofree char *path = info_path(info);
  if (path && thumbs_supported(info)) {
    GdkTexture *t = thumbs_peek(path, info_mtime(info));
    if (t) {
      on_thumb(t, image);
      return;
    }
    GCancellable *c = g_cancellable_new();
    g_object_set_data_full(G_OBJECT(image), "thumb", c, g_object_unref);
    thumbs_request(path, info_mtime(info), c, on_thumb, image);
  }
  GIcon *icon = g_file_info_get_icon(info);
  if (icon)
    gtk_image_set_from_gicon(GTK_IMAGE(image), icon);
  else
    gtk_image_set_from_icon_name(GTK_IMAGE(image), info_is_dir(info) ? "folder" : "text-x-generic");
}

/* A cell that goes away must not be painted into any more. */
static void on_image_destroy(GtkWidget *image, gpointer data)
{
  GCancellable *c = g_object_get_data(G_OBJECT(image), "thumb");
  if (c)
    g_cancellable_cancel(c);
}

static GtkWidget *image_new(void)
{
  GtkWidget *image = gtk_image_new();
  g_signal_connect(image, "destroy", G_CALLBACK(on_image_destroy), NULL);
  return image;
}

static void set_tooltip(FilesView *v, GtkWidget *w, GFileInfo *info)
{
  g_autofree char *where = NULL;
  if (in_trash(v)) {
    const char *orig = g_file_info_get_attribute_byte_string(info, G_FILE_ATTRIBUTE_TRASH_ORIG_PATH);
    where = orig ? g_filename_display_name(orig) : NULL;
  } else if (v->search) {
    g_autofree char *p = info_path(info), *d = p ? g_path_get_dirname(p) : NULL;
    where = d ? g_filename_display_name(d) : NULL;
  }
  g_autofree char *text = where ? g_strdup_printf("%s\n%s", g_file_info_get_display_name(info), where)
                                : g_strdup(g_file_info_get_display_name(info));
  gtk_widget_set_tooltip_text(w, text);
}

static void grid_setup(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6), *image = image_new(), *label = gtk_label_new(NULL);
  gtk_label_set_wrap(GTK_LABEL(label), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines(GTK_LABEL(label), 2);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_justify(GTK_LABEL(label), GTK_JUSTIFY_CENTER);
  g_autoptr(PangoAttrList) attrs = pango_attr_list_new();
  pango_attr_list_insert(attrs, pango_attr_insert_hyphens_new(FALSE));
  gtk_label_set_attributes(GTK_LABEL(label), attrs);
  gtk_label_set_max_width_chars(GTK_LABEL(label), 15);
  gtk_label_set_width_chars(GTK_LABEL(label), 12);
  gtk_widget_set_valign(label, GTK_ALIGN_START);
  gtk_widget_add_css_class(box, "files-cell");
  gtk_box_append(GTK_BOX(box), image);
  gtk_box_append(GTK_BOX(box), label);
  add_cell_controllers(data, box, item);
  gtk_list_item_set_child(item, box);
}

static void grid_bind(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  GtkWidget *box = gtk_list_item_get_child(item), *image = gtk_widget_get_first_child(box);
  GFileInfo *info = gtk_list_item_get_item(item);
  set_icon(image, info, icon_sizes[CLAMP(prefs_int("size", 1), 0, (int)G_N_ELEMENTS(icon_sizes) - 1)]);
  gtk_label_set_label(GTK_LABEL(gtk_widget_get_next_sibling(image)), g_file_info_get_display_name(info));
  gtk_widget_set_opacity(box, g_file_info_get_is_hidden(info) ? 0.6 : 1);
  gtk_accessible_update_property(GTK_ACCESSIBLE(box), GTK_ACCESSIBLE_PROPERTY_LABEL, g_file_info_get_display_name(info), -1);
  set_tooltip(data, box, info);
}

static void grid_unbind(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  set_icon(gtk_widget_get_first_child(gtk_list_item_get_child(item)), NULL, 48);
}

static void name_setup(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10), *image = image_new(), *label = gtk_label_new(NULL);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  gtk_widget_set_hexpand(label, TRUE);
  gtk_box_append(GTK_BOX(box), image);
  gtk_box_append(GTK_BOX(box), label);
  add_cell_controllers(data, box, item);
  gtk_list_item_set_child(item, box);
}

static void name_bind(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  GtkWidget *box = gtk_list_item_get_child(item), *image = gtk_widget_get_first_child(box);
  GFileInfo *info = gtk_list_item_get_item(item);
  set_icon(image, info, 24);
  gtk_label_set_label(GTK_LABEL(gtk_widget_get_next_sibling(image)), g_file_info_get_display_name(info));
  gtk_widget_set_opacity(box, g_file_info_get_is_hidden(info) ? 0.6 : 1);
  set_tooltip(data, box, info);
}

static void text_setup(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  GtkWidget *label = gtk_label_new(NULL);
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class(label, "dim-label");
  gtk_widget_add_css_class(label, "numeric");
  add_cell_controllers(data, label, item);
  gtk_list_item_set_child(item, label);
}

static char *format_time(gint64 t)
{
  if (!t)
    return g_strdup("");
  g_autoptr(GDateTime) d = g_date_time_new_from_unix_local(t), now = g_date_time_new_now_local();
  gboolean h24 = g_settings_get_boolean(andesite_settings(), "clock-24h");
  if (g_date_time_get_year(d) == g_date_time_get_year(now) && g_date_time_get_day_of_year(d) == g_date_time_get_day_of_year(now))
    return g_date_time_format(d, h24 ? "Today %H:%M" : "Today %l:%M %p");
  return g_date_time_format(d, h24 ? "%e %b %Y %H:%M" : "%e %b %Y %l:%M %p");
}

static void size_bind(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  GFileInfo *info = gtk_list_item_get_item(item);
  g_autofree char *s = info_is_dir(info) ? g_strdup("") : g_format_size(g_file_info_get_attribute_uint64(info, G_FILE_ATTRIBUTE_STANDARD_SIZE));
  gtk_label_set_label(GTK_LABEL(gtk_list_item_get_child(item)), s);
}
static void time_bind(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  g_autofree char *s = format_time(info_mtime(gtk_list_item_get_item(item)));
  gtk_label_set_label(GTK_LABEL(gtk_list_item_get_child(item)), s);
}
static void type_bind(GtkSignalListItemFactory *f, GtkListItem *item, gpointer data)
{
  GFileInfo *info = gtk_list_item_get_item(item);
  g_autofree char *s = info_is_dir(info) ? g_strdup("Folder") : g_content_type_get_description(info_type(info));
  gtk_label_set_label(GTK_LABEL(gtk_list_item_get_child(item)), s);
}

/* --- Sorting ------------------------------------------------------------- */

static int by_folder(gconstpointer a, gconstpointer b, gpointer data)
{
  return info_is_dir((GFileInfo *)b) - info_is_dir((GFileInfo *)a);
}
static int by_name(gconstpointer a, gconstpointer b, gpointer data)
{
  return files_name_compare(a, b, data);
}
static int by_size(gconstpointer a, gconstpointer b, gpointer data)
{
  guint64 x = g_file_info_get_attribute_uint64((GFileInfo *)a, G_FILE_ATTRIBUTE_STANDARD_SIZE);
  guint64 y = g_file_info_get_attribute_uint64((GFileInfo *)b, G_FILE_ATTRIBUTE_STANDARD_SIZE);
  return x < y ? -1 : x > y;
}
static int by_time(gconstpointer a, gconstpointer b, gpointer data)
{
  gint64 x = info_mtime((GFileInfo *)a), y = info_mtime((GFileInfo *)b);
  return x < y ? -1 : x > y;
}
static int by_type(gconstpointer a, gconstpointer b, gpointer data)
{
  return strcmp(info_type((GFileInfo *)a), info_type((GFileInfo *)b));
}

static gboolean hidden_filter(gpointer item, gpointer data)
{
  return prefs_int("hidden", 0) || !(g_file_info_get_is_hidden(item) || g_file_info_get_is_backup(item)) || in_trash(data);
}

static void on_sort_changed(GtkSorter *s, GtkSorterChange change, gpointer data)
{
  FilesView *v = data;
  GtkColumnViewColumn *c = gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(s));
  for (int i = 0; i < 4; i++)
    if (v->columns[i] == c) {
      prefs_set_int("sort", i);
      prefs_set_int("descending", gtk_column_view_sorter_get_primary_sort_order(GTK_COLUMN_VIEW_SORTER(s)) == GTK_SORT_DESCENDING);
    }
}

void files_view_refresh_prefs(FilesView *v)
{
  int sort = CLAMP(prefs_int("sort", 0), 0, 3);
  GtkSorter *s = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(v->list));
  g_signal_handlers_block_by_func(s, on_sort_changed, v);
  gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(v->list), NULL, GTK_SORT_ASCENDING);
  gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(v->list), v->columns[sort],
                                 prefs_int("descending", 0) ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
  g_signal_handlers_unblock_by_func(s, on_sort_changed, v);
  gtk_filter_changed(v->hidden_filter, GTK_FILTER_CHANGE_DIFFERENT);
  {
    /* binding again is how the cells learn their new size */
    GtkListItemFactory *f = g_object_ref(gtk_grid_view_get_factory(GTK_GRID_VIEW(v->grid)));
    gtk_grid_view_set_factory(GTK_GRID_VIEW(v->grid), NULL);
    gtk_grid_view_set_factory(GTK_GRID_VIEW(v->grid), f);
    g_object_unref(f);
  }
  queue_changed(v);
}

/* --- Widget -------------------------------------------------------------- */

static GtkColumnViewColumn *add_column(FilesView *v, const char *title, GCallback setup, GCallback bind, GCompareDataFunc cmp, int width)
{
  GtkListItemFactory *f = gtk_signal_list_item_factory_new();
  g_signal_connect(f, "setup", setup, v);
  g_signal_connect(f, "bind", bind, v);
  GtkColumnViewColumn *c = gtk_column_view_column_new(title, f);
  g_autoptr(GtkSorter) s = GTK_SORTER(gtk_custom_sorter_new(cmp, NULL, NULL));
  gtk_column_view_column_set_sorter(c, s);
  gtk_column_view_column_set_resizable(c, TRUE);
  if (width)
    gtk_column_view_column_set_fixed_width(c, width);
  else
    gtk_column_view_column_set_expand(c, TRUE);
  gtk_column_view_append_column(GTK_COLUMN_VIEW(v->list), c);
  g_object_unref(c);   /* the view holds it */
  return c;
}

static void add_background(FilesView *v, GtkWidget *w)
{
  GtkGesture *right = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(right), GDK_BUTTON_SECONDARY);
  g_signal_connect(right, "pressed", G_CALLBACK(on_background_right), v);
  gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(right));
  gtk_widget_add_controller(w, GTK_EVENT_CONTROLLER(files_drop_target_new(view_dest)));
}

static gboolean on_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType mods, gpointer data)
{
  FilesView *v = data;
  mods &= gtk_accelerator_get_default_mod_mask();
  if (key == GDK_KEY_Menu || (key == GDK_KEY_F10 && mods == GDK_SHIFT_MASK)) {
    show_menu(v, GTK_WIDGET(v), gtk_widget_get_width(GTK_WIDGET(v)) / 2.0, gtk_widget_get_height(GTK_WIDGET(v)) / 3.0);
    return TRUE;
  }
  if (key == GDK_KEY_BackSpace && !mods) {
    files_view_back(v);
    return TRUE;
  }
  return FALSE;
}

static gboolean on_scroll(GtkEventControllerScroll *s, double dx, double dy, gpointer data)
{
  if (!(gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(s)) & GDK_CONTROL_MASK))
    return FALSE;
  gtk_widget_activate_action(data, dy > 0 ? "win.zoom-out" : "win.zoom-in", NULL);
  return TRUE;
}

static void cancel_open_queries(FilesView *v)
{
  if (v->open_cancel) {
    g_cancellable_cancel(v->open_cancel);
    g_clear_object(&v->open_cancel);
  }
}

static void files_view_unroot(GtkWidget *widget)
{
  /* The folder/listing workers can keep an already closed tab alive. */
  cancel_open_queries(FILES_VIEW(widget));
  GTK_WIDGET_CLASS(files_view_parent_class)->unroot(widget);
}

static void files_view_dispose(GObject *o)
{
  FilesView *v = FILES_VIEW(o);
  cancel_open_queries(v);
  if (v->busy)
    stop_work(v);
  stop_status_query(v);
  g_clear_handle_id(&v->status_id, g_source_remove);
  g_clear_handle_id(&v->reload_id, g_source_remove);
  g_clear_pointer(&v->popover, gtk_widget_unparent);
  g_clear_pointer(&v->monitors, g_ptr_array_unref);
  G_OBJECT_CLASS(files_view_parent_class)->dispose(o);
}

static void files_view_finalize(GObject *o)
{
  FilesView *v = FILES_VIEW(o);
  g_queue_clear_full(&v->back, g_free);
  g_queue_clear_full(&v->forward, g_free);
  g_free(v->location);
  g_free(v->search);
  g_free(v->want_selected);
  g_free(v->free_room);
  g_clear_object(&v->fs_cancel);
  g_clear_pointer(&v->dirty, g_hash_table_unref);
  g_clear_error(&v->error);
  g_clear_object(&v->store);
  g_clear_object(&v->filtered);
  g_clear_object(&v->sorted);
  g_clear_object(&v->selection);
  g_clear_object(&v->actions);
  G_OBJECT_CLASS(files_view_parent_class)->finalize(o);
}

static void files_view_class_init(FilesViewClass *c)
{
  GTK_WIDGET_CLASS(c)->unroot = files_view_unroot;
  G_OBJECT_CLASS(c)->dispose = files_view_dispose;
  G_OBJECT_CLASS(c)->finalize = files_view_finalize;
  signals[CHANGED] = g_signal_new("changed", FILES_TYPE_VIEW, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 0);
  signals[OPEN_TAB] = g_signal_new("open-tab", FILES_TYPE_VIEW, G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL, G_TYPE_NONE, 1, G_TYPE_STRING);
}

static GtkWidget *scrolled(GtkWidget *child)
{
  GtkWidget *s = gtk_scrolled_window_new();
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(s), child);
  gtk_widget_set_vexpand(s, TRUE);
  return s;
}

static void on_empty_clicked(AdwBanner *b, gpointer v) { files_jobs_empty_trash(v); }

static void files_view_init(FilesView *v)
{
  static const GActionEntry entries[] = {
    { "open", act_open }, { "open-tab", act_open_tab }, { "open-with", act_open_with }, { "show-in-folder", act_show_in_folder },
    { "cut", act_cut }, { "copy", act_copy }, { "paste", act_paste }, { "rename", act_rename }, { "trash", act_trash },
    { "delete", act_delete }, { "restore", act_restore }, { "empty-trash", act_empty_trash }, { "extract", act_extract },
    { "compress", act_compress }, { "new-folder", act_new_folder }, { "new-file", act_new_file }, { "terminal", act_terminal },
    { "properties", act_properties }, { "undo", act_undo }, { "select-all", act_select_all },
  };
  g_queue_init(&v->back);
  g_queue_init(&v->forward);
  v->monitors = g_ptr_array_new_with_free_func(g_object_unref);
  v->actions = g_simple_action_group_new();
  g_action_map_add_action_entries(G_ACTION_MAP(v->actions), entries, G_N_ELEMENTS(entries), v);
  gtk_widget_insert_action_group(GTK_WIDGET(v), "view", G_ACTION_GROUP(v->actions));

  v->dirty = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  v->store = g_list_store_new(G_TYPE_FILE_INFO);
  v->hidden_filter = GTK_FILTER(gtk_custom_filter_new(hidden_filter, v, NULL));
  v->filtered = gtk_filter_list_model_new(G_LIST_MODEL(g_object_ref(v->store)), v->hidden_filter);

  v->list = gtk_column_view_new(NULL);
  v->columns[0] = add_column(v, "Name", G_CALLBACK(name_setup), G_CALLBACK(name_bind), by_name, 0);
  v->columns[1] = add_column(v, "Size", G_CALLBACK(text_setup), G_CALLBACK(size_bind), by_size, 100);
  v->columns[2] = add_column(v, "Type", G_CALLBACK(text_setup), G_CALLBACK(type_bind), by_type, 180);
  v->columns[3] = add_column(v, "Changed", G_CALLBACK(text_setup), G_CALLBACK(time_bind), by_time, 170);
  GtkMultiSorter *multi = gtk_multi_sorter_new();
  GtkSorter *columns = gtk_column_view_get_sorter(GTK_COLUMN_VIEW(v->list));
  gtk_multi_sorter_append(multi, GTK_SORTER(gtk_custom_sorter_new(by_folder, NULL, NULL)));
  gtk_multi_sorter_append(multi, g_object_ref(columns));
  gtk_multi_sorter_append(multi, GTK_SORTER(gtk_custom_sorter_new(by_name, NULL, NULL)));
  v->sorted = gtk_sort_list_model_new(G_LIST_MODEL(g_object_ref(v->filtered)), GTK_SORTER(multi));
  v->selection = gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(v->sorted)));
  gtk_column_view_set_model(GTK_COLUMN_VIEW(v->list), GTK_SELECTION_MODEL(v->selection));
  gtk_column_view_set_enable_rubberband(GTK_COLUMN_VIEW(v->list), TRUE);
  gtk_widget_add_css_class(v->list, "files-list");
  g_signal_connect(columns, "changed", G_CALLBACK(on_sort_changed), v);

  GtkListItemFactory *f = gtk_signal_list_item_factory_new();
  g_signal_connect(f, "setup", G_CALLBACK(grid_setup), v);
  g_signal_connect(f, "bind", G_CALLBACK(grid_bind), v);
  g_signal_connect(f, "unbind", G_CALLBACK(grid_unbind), v);
  v->grid = gtk_grid_view_new(GTK_SELECTION_MODEL(g_object_ref(v->selection)), f);
  gtk_grid_view_set_max_columns(GTK_GRID_VIEW(v->grid), 30);
  gtk_grid_view_set_enable_rubberband(GTK_GRID_VIEW(v->grid), TRUE);
  gtk_widget_add_css_class(v->grid, "files-grid");

  v->empty = adw_status_page_new();
  v->stack = gtk_stack_new();
  gtk_stack_add_named(GTK_STACK(v->stack), scrolled(v->grid), "grid");
  gtk_stack_add_named(GTK_STACK(v->stack), scrolled(v->list), "list");
  gtk_stack_add_named(GTK_STACK(v->stack), v->empty, "empty");
  gtk_widget_set_vexpand(v->stack, TRUE);
  add_background(v, v->stack);

  v->banner = adw_banner_new("Items stay in the trash until you empty it");
  adw_banner_set_button_label(ADW_BANNER(v->banner), "_Empty Trash…");
  g_signal_connect(v->banner, "button-clicked", G_CALLBACK(on_empty_clicked), v);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append(GTK_BOX(box), v->banner);
  gtk_box_append(GTK_BOX(box), v->stack);
  adw_bin_set_child(ADW_BIN(v), box);

  v->popover = gtk_popover_menu_new_from_model(NULL);
  gtk_popover_set_has_arrow(GTK_POPOVER(v->popover), FALSE);
  gtk_widget_set_halign(v->popover, GTK_ALIGN_START);
  gtk_widget_set_parent(v->popover, GTK_WIDGET(v));

  g_signal_connect(v->grid, "activate", G_CALLBACK(on_activate), v);
  g_signal_connect(v->list, "activate", G_CALLBACK(on_activate), v);
  g_signal_connect_swapped(v->selection, "selection-changed", G_CALLBACK(queue_changed), v);
  g_signal_connect_swapped(v->sorted, "items-changed", G_CALLBACK(queue_changed), v);
  GtkEventController *keys = gtk_event_controller_key_new();
  g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), v);
  gtk_widget_add_controller(GTK_WIDGET(v), keys);
  GtkEventController *scroll = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL | GTK_EVENT_CONTROLLER_SCROLL_DISCRETE);
  gtk_event_controller_set_propagation_phase(scroll, GTK_PHASE_CAPTURE);
  g_signal_connect(scroll, "scroll", G_CALLBACK(on_scroll), v);
  gtk_widget_add_controller(GTK_WIDGET(v), scroll);
  files_view_refresh_prefs(v);
}

FilesView *files_view_new(const char *location)
{
  FilesView *v = g_object_new(FILES_TYPE_VIEW, NULL);
  files_view_go(v, location);
  return v;
}
