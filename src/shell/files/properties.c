#include "properties.h"
#include "andesite.h"
#include "ops.h"
#include <errno.h>
#include <glib/gstdio.h>
#include <grp.h>
#include <pwd.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* --- Folder size, counted in the background ------------------------------ */

typedef struct { char **paths; guint64 bytes; guint files, dirs; } Count;

static void count_free(gpointer p)
{
  Count *c = p;
  g_strfreev(c->paths);
  g_free(c);
}

static void count_path(Count *c, const char *path, GCancellable *cancel)
{
  GStatBuf st;
  if (g_cancellable_is_cancelled(cancel) || g_lstat(path, &st))
    return;
  if (!S_ISDIR(st.st_mode)) {
    c->files++;
    c->bytes += st.st_size;
    return;
  }
  c->dirs++;
  GDir *d = g_dir_open(path, 0, NULL);
  for (const char *n; d && (n = g_dir_read_name(d));) {
    g_autofree char *p = g_build_filename(path, n, NULL);
    count_path(c, p, cancel);
  }
  if (d)
    g_dir_close(d);
}

static void count_thread(GTask *t, gpointer src, gpointer data, GCancellable *cancel)
{
  Count *c = data;
  for (int i = 0; c->paths[i]; i++)
    count_path(c, c->paths[i], cancel);
  g_task_return_boolean(t, TRUE);
}

typedef struct { GWeakRef row; } SizeRow;

static void on_counted(GObject *src, GAsyncResult *res, gpointer data)
{
  SizeRow *target = data;
  if (g_task_propagate_boolean(G_TASK(res), NULL)) {
    g_autoptr(GtkWidget) row = g_weak_ref_get(&target->row);
    Count *c = g_task_get_task_data(G_TASK(res));
    if (row) {
      g_autofree char *size = g_format_size_full(c->bytes, G_FORMAT_SIZE_LONG_FORMAT);
      guint inside = c->dirs ? c->dirs - (g_strv_length(c->paths) == 1) : 0;
      g_autofree char *text = c->dirs ? g_strdup_printf("%s in %u files and %u folders", size, c->files, inside) : g_strdup(size);
      adw_action_row_set_subtitle(ADW_ACTION_ROW(row), text);
    }
  }
  g_weak_ref_clear(&target->row);
  g_free(target);
}

/* --- Permissions --------------------------------------------------------- */

typedef struct { char *path; mode_t mode; GtkWidget *rows[3], *exec; gboolean dir, loading; } Perm;

static void perm_free(gpointer p)
{
  g_free(((Perm *)p)->path);
  g_free(p);
}

static guint level(mode_t mode, int who)
{
  mode_t bits = mode >> (6 - 3 * who) & 7;
  return bits & 2 ? 2 : bits & 4 ? 1 : 0;
}

static void apply_perm(Perm *p)
{
  if (p->loading)
    return;
  mode_t mode = p->mode & ~0777;
  gboolean exec = p->exec && adw_switch_row_get_active(ADW_SWITCH_ROW(p->exec));
  for (int i = 0; i < 3; i++) {
    static const mode_t value[] = { 0, 4, 6 };
    guint l = adw_combo_row_get_selected(ADW_COMBO_ROW(p->rows[i]));
    mode_t bits = value[MIN(l, 2)];
    /* a folder can only be used with "x"; for files it follows the switch */
    if (bits && (p->dir || exec))
      bits |= 1;
    mode |= bits << (6 - 3 * i);
  }
  if (g_chmod(p->path, mode)) {
    andesite_toast(p->rows[0], "Cannot change the permissions: %s", g_strerror(errno));
    p->loading = TRUE;
    for (int i = 0; i < 3; i++)
      adw_combo_row_set_selected(ADW_COMBO_ROW(p->rows[i]), level(p->mode, i));
    if (p->exec)
      adw_switch_row_set_active(ADW_SWITCH_ROW(p->exec), p->mode & 0111);
    p->loading = FALSE;
  } else {
    p->mode = mode;
  }
}

static GtkWidget *fact(GtkWidget *group, const char *title, const char *value)
{
  GtkWidget *row = adw_action_row_new();
  g_autofree char *v = value && g_utf8_validate(value, -1, NULL) ? g_strdup(value) : g_utf8_make_valid(value ? value : "", -1);
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), title);
  adw_action_row_set_subtitle(ADW_ACTION_ROW(row), v);
  adw_action_row_set_subtitle_selectable(ADW_ACTION_ROW(row), TRUE);
  gtk_widget_add_css_class(row, "property");
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
  return row;
}

static void add_permissions(AdwPreferencesPage *page, const char *path, const GStatBuf *st)
{
  static const char *const levels[] = { "No access", "Read", "Read and change", NULL };
  Perm *p = g_new0(Perm, 1);
  struct passwd *pw = getpwuid(st->st_uid);
  struct group *gr = getgrgid(st->st_gid);
  g_autofree char *owner = pw ? g_strdup_printf("Owner (%s)", pw->pw_name) : g_strdup_printf("Owner (%u)", st->st_uid);
  g_autofree char *group = gr ? g_strdup_printf("Group (%s)", gr->gr_name) : g_strdup_printf("Group (%u)", st->st_gid);
  const char *titles[] = { owner, group, "Everybody else" };
  gboolean mine = st->st_uid == geteuid() || geteuid() == 0;
  GtkWidget *g = adw_preferences_group_new();

  p->path = g_strdup(path);
  p->mode = st->st_mode & 07777;
  p->dir = S_ISDIR(st->st_mode);
  p->loading = TRUE;
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(g), "Permissions");
  if (!mine)
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(g), "Only the owner can change these");
  for (int i = 0; i < 3; i++) {
    g_autoptr(GtkStringList) model = gtk_string_list_new(levels);
    p->rows[i] = adw_combo_row_new();
    adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(p->rows[i]), FALSE);
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(p->rows[i]), titles[i]);
    adw_combo_row_set_model(ADW_COMBO_ROW(p->rows[i]), G_LIST_MODEL(model));
    adw_combo_row_set_selected(ADW_COMBO_ROW(p->rows[i]), level(p->mode, i));
    gtk_widget_set_sensitive(p->rows[i], mine);
    g_signal_connect_swapped(p->rows[i], "notify::selected", G_CALLBACK(apply_perm), p);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), p->rows[i]);
  }
  if (!p->dir) {
    p->exec = adw_switch_row_new();
    adw_preferences_row_set_title(ADW_PREFERENCES_ROW(p->exec), "Can be run as a program");
    adw_switch_row_set_active(ADW_SWITCH_ROW(p->exec), p->mode & 0111);
    gtk_widget_set_sensitive(p->exec, mine);
    g_signal_connect_swapped(p->exec, "notify::active", G_CALLBACK(apply_perm), p);
    adw_preferences_group_add(ADW_PREFERENCES_GROUP(g), p->exec);
  }
  p->loading = FALSE;
  g_object_set_data_full(G_OBJECT(g), "perm", p, perm_free);
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(g));
}

void files_properties(GtkWidget *parent, const char *const *paths)
{
  guint n = g_strv_length((char **)paths);
  GStatBuf st;
  if (g_lstat(paths[0], &st)) {
    andesite_toast(parent, "This item does not exist any more");
    return;
  }
  AdwDialog *d = adw_dialog_new();
  GtkWidget *view = adw_toolbar_view_new(), *overlay = adw_toast_overlay_new();
  AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
  GtkWidget *g = adw_preferences_group_new();
  g_autofree char *name = g_filename_display_basename(paths[0]);
  g_autofree char *title = n > 1 ? g_strdup_printf("%u items", n) : g_strdup(name);

  adw_dialog_set_title(d, title);
  adw_dialog_set_content_width(d, 460);
  adw_dialog_set_content_height(d, 600);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(g));
  if (n == 1) {
    g_autoptr(GFile) f = g_file_new_for_path(paths[0]);
    g_autoptr(GFileInfo) info = g_file_query_info(f, "standard::*", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, NULL);
    g_autofree char *dir = g_path_get_dirname(paths[0]), *where = g_filename_display_name(dir);
    const char *ct = info ? g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE) : NULL;
    g_autofree char *desc = ct ? g_content_type_get_description(ct) : g_strdup("Unknown");
    g_autofree char *type = S_ISDIR(st.st_mode) ? g_strdup("Folder") : ct ? g_strdup_printf("%s (%s)", desc, ct) : g_strdup(desc);
    fact(g, "Name", name);
    fact(g, "Type", type);
    if (S_ISLNK(st.st_mode)) {
      g_autofree char *target = g_file_read_link(paths[0], NULL);
      fact(g, "Link to", target);
    }
    fact(g, "Folder", where);
  }
  GtkWidget *size = fact(g, "Size", "Counting…");
  if (n == 1) {
    g_autoptr(GDateTime) t = g_date_time_new_from_unix_local(st.st_mtime);
    g_autofree char *when = g_date_time_format(t, "%A, %e %B %Y, %H:%M:%S");
    fact(g, "Changed", when);
    if (!S_ISLNK(st.st_mode))
      add_permissions(page, paths[0], &st);
  }
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(page));
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(overlay), view);
  adw_dialog_set_child(d, overlay);

  GCancellable *cancel = g_cancellable_new();
  Count *c = g_new0(Count, 1);
  c->paths = g_strdupv((char **)paths);
  SizeRow *target = g_new0(SizeRow, 1);
  g_weak_ref_init(&target->row, size);
  g_autoptr(GTask) task = g_task_new(NULL, cancel, on_counted, target);
  g_task_set_task_data(task, c, count_free);
  g_signal_connect_object(d, "closed", G_CALLBACK(g_cancellable_cancel), cancel, G_CONNECT_SWAPPED);
  g_signal_connect_object(d, "destroy", G_CALLBACK(g_cancellable_cancel), cancel, G_CONNECT_SWAPPED);
  g_object_set_data_full(G_OBJECT(d), "cancel", cancel, g_object_unref);
  g_task_run_in_thread(task, count_thread);
  adw_dialog_present(d, parent);
}

/* --- Open with ----------------------------------------------------------- */

#define OPEN_WITH_ROW_BATCH_US 8000

typedef struct {
  GAppInfo *app;
  char *name;
  GIcon *icon;
  gboolean suggested;
} AppEntry;

static void app_entry_free(gpointer p)
{
  AppEntry *e = p;
  g_clear_object(&e->app);
  g_clear_object(&e->icon);
  g_free(e->name);
  g_free(e);
}

typedef struct { GPtrArray *apps; guint suggested; char *type, *description; } OpenApps;

static void open_apps_free(gpointer p)
{
  OpenApps *result = p;
  if (!result)
    return;
  g_clear_pointer(&result->apps, g_ptr_array_unref);
  g_free(result->type);
  g_free(result->description);
  g_free(result);
}

typedef struct {
  GWeakRef parent;
  AdwDialog *dialog;
  char *path, *type;
  GtkWidget *remember, *good, *other;
  GCancellable *cancel;
  GPtrArray *apps;
  guint next, idle_id;
  gboolean closed;
  gint refs;
} With;

static With *with_ref(With *w)
{
  w->refs++;
  return w;
}

static void with_stop(With *w)
{
  w->closed = TRUE;
  g_cancellable_cancel(w->cancel);
  g_clear_handle_id(&w->idle_id, g_source_remove);
  g_clear_pointer(&w->apps, g_ptr_array_unref);
  w->dialog = NULL;
  w->remember = NULL;
  w->good = NULL;
  w->other = NULL;
}

static void with_unref(gpointer p)
{
  With *w = p;
  if (--w->refs > 0)
    return;
  g_clear_handle_id(&w->idle_id, g_source_remove);
  g_clear_pointer(&w->apps, g_ptr_array_unref);
  g_clear_object(&w->cancel);
  g_weak_ref_clear(&w->parent);
  g_free(w->path);
  g_free(w->type);
  g_free(w);
}

static AppEntry *app_entry_new(GAppInfo *app, gboolean suggested)
{
  AppEntry *e = g_new0(AppEntry, 1);
  const char *id = g_app_info_get_id(app);
  const char *name = g_app_info_get_display_name(app);
  GIcon *icon = g_app_info_get_icon(app);
  e->app = g_object_ref(app);
  e->name = g_strdup(name && *name ? name : id ? id : "");
  e->icon = icon ? g_object_ref(icon) : NULL;
  e->suggested = suggested;
  return e;
}

/* The target MIME query can itself block on slow storage. Resolve it and
 * the description, as well as the installed applications, in the worker. */
static void open_with_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  if (g_task_return_error_if_cancelled(task))
    return;
  g_autoptr(GFile) f = g_file_new_for_path(data);
  g_autoptr(GError) error = NULL;
  g_autoptr(GFileInfo) info = g_file_query_info(f, "standard::content-type",
                                                G_FILE_QUERY_INFO_NONE, cancel, &error);
  if (!info) {
    g_task_return_error(task, g_steal_pointer(&error));
    return;
  }
  if (g_task_return_error_if_cancelled(task))
    return;
  const char *type = g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE);
  if (!type)
    type = "application/octet-stream";
  g_autofree char *description = g_content_type_get_description(type);
  if (g_task_return_error_if_cancelled(task))
    return;
  GList *typed = g_app_info_get_all_for_type(type);
  if (g_cancellable_is_cancelled(cancel)) {
    g_list_free_full(typed, g_object_unref);
    g_task_return_error_if_cancelled(task);
    return;
  }
  GList *all = g_app_info_get_all();
  if (g_cancellable_is_cancelled(cancel)) {
    g_list_free_full(typed, g_object_unref);
    g_list_free_full(all, g_object_unref);
    g_task_return_error_if_cancelled(task);
    return;
  }

  GPtrArray *apps = g_ptr_array_new_with_free_func(app_entry_free);
  g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  guint suggested = 0;
  gboolean cancelled = FALSE;
  for (GList *l = typed; l; l = l->next) {
    if (g_cancellable_is_cancelled(cancel)) {
      cancelled = TRUE;
      break;
    }
    GAppInfo *info = l->data;
    const char *id = g_app_info_get_id(info);
    if (!g_app_info_should_show(info))
      continue;
    const char *key = id ? id : "";
    if (g_hash_table_contains(seen, key))
      continue;
    g_hash_table_add(seen, g_strdup(key));
    g_ptr_array_add(apps, app_entry_new(info, TRUE));
    suggested++;
  }
  if (!cancelled) {
    for (GList *l = all; l; l = l->next) {
      if (g_cancellable_is_cancelled(cancel)) {
        cancelled = TRUE;
        break;
      }
      GAppInfo *info = l->data;
      const char *id = g_app_info_get_id(info);
      if (!g_app_info_should_show(info) ||
          !(g_app_info_supports_files(info) || g_app_info_supports_uris(info)) ||
          g_hash_table_contains(seen, id ? id : ""))
        continue;
      g_ptr_array_add(apps, app_entry_new(info, FALSE));
    }
  }
  g_list_free_full(typed, g_object_unref);
  g_list_free_full(all, g_object_unref);
  if (cancelled || g_cancellable_is_cancelled(cancel)) {
    g_ptr_array_unref(apps);
    g_task_return_error_if_cancelled(task);
    return;
  }
  OpenApps *result = g_new0(OpenApps, 1);
  result->apps = apps;
  result->suggested = suggested;
  result->type = g_strdup(type);
  result->description = g_steal_pointer(&description);
  g_task_return_pointer(task, result, open_apps_free);
}

/* GtkWindow stays its own root while an outstanding reference keeps a
 * destroyed, unrealized window alive. Neither it nor a detached tab can
 * host a chooser originating in the old view. */
static GtkRoot *live_root(GtkWidget *parent)
{
  GtkRoot *root = parent ? gtk_widget_get_root(parent) : NULL;
  return root && gtk_widget_get_realized(GTK_WIDGET(root)) ? root : NULL;
}

static void on_app(AdwActionRow *row, gpointer data)
{
  With *w = data;
  if (!w->dialog || !w->remember || !w->type)
    return;
  g_autoptr(GtkWidget) parent = g_weak_ref_get(&w->parent);
  if (!live_root(parent))
    return;
  GAppInfo *app = g_object_get_data(G_OBJECT(row), "app");
  g_autoptr(GError) e = NULL;
  g_autoptr(GFile) f = g_file_new_for_path(w->path);
  g_autoptr(GdkAppLaunchContext) ctx = gdk_display_get_app_launch_context(gtk_widget_get_display(parent));
  GList one = { f, NULL, NULL };
  if (adw_switch_row_get_active(ADW_SWITCH_ROW(w->remember)))
    g_app_info_set_as_default_for_type(app, w->type, NULL);
  if (!g_app_info_launch(app, &one, G_APP_LAUNCH_CONTEXT(ctx), &e))
    andesite_toast(parent, "%s", e->message);
  AdwDialog *dialog = w->dialog;
  adw_dialog_close(dialog);
}

static void add_app(With *w, GtkWidget *group, AppEntry *e)
{
  GtkWidget *row = adw_action_row_new();
  GtkWidget *image = e->icon ? gtk_image_new_from_gicon(e->icon) : gtk_image_new_from_icon_name("application-x-executable");
  gtk_image_set_pixel_size(GTK_IMAGE(image), 32);
  adw_action_row_add_prefix(ADW_ACTION_ROW(row), image);
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), e->name);
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
  g_object_set_data_full(G_OBJECT(row), "app", g_object_ref(e->app), g_object_unref);
  g_signal_connect(row, "activated", G_CALLBACK(on_app), w);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}

static gboolean add_app_rows(gpointer data)
{
  With *w = data;
  if (w->closed || !w->good || !w->other || !w->apps) {
    w->idle_id = 0;
    return G_SOURCE_REMOVE;
  }
  if (w->next >= w->apps->len) {
    g_clear_pointer(&w->apps, g_ptr_array_unref);
    w->idle_id = 0;
    return G_SOURCE_REMOVE;
  }
  gint64 until = g_get_monotonic_time() + OPEN_WITH_ROW_BATCH_US;
  do {
    AppEntry *e = w->apps->pdata[w->next++];
    add_app(w, e->suggested ? w->good : w->other, e);
  } while (w->next < w->apps->len && g_get_monotonic_time() < until);
  if (w->next >= w->apps->len) {
    g_clear_pointer(&w->apps, g_ptr_array_unref);
    w->idle_id = 0;
    return G_SOURCE_REMOVE;
  }
  return G_SOURCE_CONTINUE;
}

static void on_apps_ready(GObject *source, GAsyncResult *result, gpointer data)
{
  With *w = data;
  g_autoptr(GError) error = NULL;
  OpenApps *apps = g_task_propagate_pointer(G_TASK(result), &error);
  if (apps && !w->closed && w->good && w->other) {
    w->type = g_steal_pointer(&apps->type);
    adw_action_row_set_subtitle(ADW_ACTION_ROW(w->remember), apps->description);
    gtk_widget_set_sensitive(w->remember, TRUE);
    if (apps->suggested) {
      adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(w->good), NULL);
    } else {
      adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(w->good),
        "No installed program is made for this kind of file. Software may have one.");
    }
    w->apps = g_steal_pointer(&apps->apps);
    w->next = 0;
    w->idle_id = g_idle_add_full(G_PRIORITY_DEFAULT_IDLE, add_app_rows, with_ref(w), with_unref);
  } else if (!w->closed && w->dialog && error && !g_error_matches(error, G_IO_ERROR, G_IO_ERROR_CANCELLED)) {
    g_autoptr(GtkWidget) parent = g_weak_ref_get(&w->parent);
    adw_dialog_force_close(w->dialog);
    if (live_root(parent))
      andesite_toast(parent, "This item does not exist any more");
  }
  open_apps_free(apps);
  with_unref(w);
}

static void on_dialog_closed(AdwDialog *dialog, With *w)
{
  with_stop(w);
}

static void on_dialog_destroy(GtkWidget *dialog, With *w)
{
  with_stop(w);
}

static void close_orphaned(AdwDialog *dialog)
{
  With *w = g_object_get_data(G_OBJECT(dialog), "with");
  if (w && !w->closed) {
    with_stop(w);
    adw_dialog_force_close(dialog);
  }
}

static void on_parent_root(GtkWidget *parent, GParamSpec *spec, AdwDialog *dialog)
{
  if (!live_root(parent))
    close_orphaned(dialog);
}

void files_open_with(GtkWidget *parent, const char *path)
{
  GtkRoot *root = live_root(parent);
  if (!root)
    return;
  With *w = g_new0(With, 1);
  w->refs = 1;
  /* A worker must not retain the window (or a now detached Files tab).
   * Window destruction must be able to close the dialog and cancel it. */
  g_weak_ref_init(&w->parent, parent);
  w->path = g_strdup(path);
  w->cancel = g_cancellable_new();
  w->dialog = adw_dialog_new();
  g_object_set_data_full(G_OBJECT(w->dialog), "with", w, with_unref);
  g_autofree char *name = g_filename_display_basename(path), *title = g_strdup_printf("Open “%s” With", name);
  adw_dialog_set_title(w->dialog, title);
  adw_dialog_set_content_width(w->dialog, 440);
  adw_dialog_set_content_height(w->dialog, 560);

  AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
  GtkWidget *good = adw_preferences_group_new(), *other = adw_preferences_group_new(), *options = adw_preferences_group_new();
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(good), "Suggested");
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(other), "Other Programs");
  adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(good), "Looking for programs…");
  w->good = good;
  w->other = other;
  w->remember = adw_switch_row_new();
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(w->remember), FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(w->remember), "Always use it for this kind of file");
  gtk_widget_set_sensitive(w->remember, FALSE);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(options), w->remember);
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(options));
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(good));
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(other));

  GtkWidget *view = adw_toolbar_view_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(page));
  adw_dialog_set_child(w->dialog, view);
  g_signal_connect(w->dialog, "closed", G_CALLBACK(on_dialog_closed), w);
  g_signal_connect(w->dialog, "destroy", G_CALLBACK(on_dialog_destroy), w);
  g_signal_connect_object(parent, "notify::root", G_CALLBACK(on_parent_root), w->dialog, 0);
  g_signal_connect_object(root, "unrealize", G_CALLBACK(close_orphaned), w->dialog, G_CONNECT_SWAPPED);
  adw_dialog_present(w->dialog, parent);

  g_autoptr(GTask) task = g_task_new(NULL, w->cancel, on_apps_ready, with_ref(w));
  g_task_set_task_data(task, g_strdup(path), g_free);
  g_task_run_in_thread(task, open_with_thread);
}
