#include "window.h"
#include "andesite.h"
#include "jobs.h"
#include "prefs.h"
#include "view.h"
#include <string.h>

struct _FilesWindow {
  AdwApplicationWindow parent_instance;
  GtkWidget *split, *overlay, *sidebar, *drives_box, *tabs, *tab_bar, *path_stack, *crumbs, *crumb_scroll, *entry;
  GtkWidget *search_bar, *search, *status, *back, *forward, *up, *jobs_box, *jobs_revealer, *view_button;
  GCancellable *sidebar_cancel;
  guint sidebar_serial, places_serial, entry_serial;
  GPtrArray *places;
  GVariant *volumes;
  guint jobs_timer, search_timer;
  gboolean disposed;
};
G_DEFINE_FINAL_TYPE(FilesWindow, files_window, ADW_TYPE_APPLICATION_WINDOW)

static FilesView *current(FilesWindow *w)
{
  AdwTabPage *p = adw_tab_view_get_selected_page(ADW_TAB_VIEW(w->tabs));
  return p ? FILES_VIEW(adw_tab_page_get_child(p)) : NULL;
}

/* --- Path bar ------------------------------------------------------------ */

static void on_crumb(GtkButton *b, gpointer w)
{
  FilesView *v = current(w);
  if (v)
    files_view_go(v, g_object_get_data(G_OBJECT(b), "path"));
}

static const char *crumb_dest(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "path"); }

static gboolean scroll_end(gpointer data)
{
  GtkAdjustment *a = data;
  gtk_adjustment_set_value(a, gtk_adjustment_get_upper(a));
  g_object_unref(a);
  return G_SOURCE_REMOVE;
}

static void add_crumb(FilesWindow *w, const char *path, const char *label, const char *icon, gboolean last)
{
  GtkWidget *b = gtk_button_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  if (icon)
    gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(icon));
  if (label) {
    GtkWidget *l = gtk_label_new(label);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(l), 28);
    gtk_box_append(GTK_BOX(box), l);
  }
  gtk_button_set_child(GTK_BUTTON(b), box);
  gtk_widget_add_css_class(b, "flat");
  gtk_widget_add_css_class(b, last ? "heading" : "dim-label");
  g_object_set_data_full(G_OBJECT(b), "path", g_strdup(path), g_free);
  g_signal_connect(b, "clicked", G_CALLBACK(on_crumb), w);
  if (strcmp(path, FILES_TRASH))
    gtk_widget_add_controller(b, GTK_EVENT_CONTROLLER(files_drop_target_new(crumb_dest)));
  if (gtk_widget_get_first_child(w->crumbs)) {
    GtkWidget *sep = gtk_image_new_from_icon_name("go-next-symbolic");
    gtk_image_set_pixel_size(GTK_IMAGE(sep), 12);
    gtk_widget_add_css_class(sep, "dim-label");
    gtk_box_append(GTK_BOX(w->crumbs), sep);
  }
  gtk_box_append(GTK_BOX(w->crumbs), b);
}

static void show_path(FilesWindow *w, FilesView *v)
{
  const char *loc = files_view_get_location(v), *home = g_get_home_dir();
  GtkWidget *c;
  while ((c = gtk_widget_get_first_child(w->crumbs)))
    gtk_box_remove(GTK_BOX(w->crumbs), c);
  if (!strcmp(loc, FILES_TRASH)) {
    add_crumb(w, loc, "Trash", "user-trash-symbolic", TRUE);
    return;
  }
  size_t n = strlen(home);
  const char *rest;
  g_autoptr(GString) path = g_string_new(NULL);
  if (!strncmp(loc, home, n) && (!loc[n] || loc[n] == '/')) {
    rest = loc + n;
    g_string_assign(path, home);
    add_crumb(w, home, "Home", "user-home-symbolic", !*rest);
  } else {
    rest = strcmp(loc, "/") ? loc : "";
    add_crumb(w, "/", "System", "drive-harddisk-symbolic", !*rest);
  }
  g_auto(GStrv) parts = g_strsplit(rest, "/", -1);
  for (int i = 0; parts[i]; i++) {
    if (!*parts[i])
      continue;
    g_string_append_printf(path, "/%s", parts[i]);
    g_autofree char *label = g_filename_display_name(parts[i]);
    add_crumb(w, path->str, label, NULL, !parts[i + 1]);
  }
  g_idle_add_full(G_PRIORITY_LOW, scroll_end, g_object_ref(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(w->crumb_scroll))), NULL);
}

/* --- Sidebar ------------------------------------------------------------- */

static char *bookmarks_file(void) { return g_build_filename(g_get_user_config_dir(), "gtk-3.0", "bookmarks", NULL); }

typedef struct {
  char *path, *label, *icon, *section;
  gboolean bookmark;
} SidebarEntry;

static void sidebar_entry_free(gpointer data)
{
  SidebarEntry *e = data;
  g_free(e->path);
  g_free(e->label);
  g_free(e->icon);
  g_free(e->section);
  g_free(e);
}

static void sidebar_entry_add(GPtrArray *places, const char *path, const char *label,
                              const char *icon, const char *section, gboolean bookmark)
{
  SidebarEntry *e = g_new0(SidebarEntry, 1);
  e->path = g_strdup(path);
  e->label = g_strdup(label);
  e->icon = g_strdup(icon);
  e->section = g_strdup(section);
  e->bookmark = bookmark;
  g_ptr_array_add(places, e);
}

static GPtrArray *sidebar_places_default(void)
{
  GPtrArray *places = g_ptr_array_new_with_free_func(sidebar_entry_free);
  sidebar_entry_add(places, g_get_home_dir(), "Home", "user-home-symbolic", "", FALSE);
  sidebar_entry_add(places, FILES_TRASH, "Trash", "user-trash-symbolic", "", FALSE);
  return places;
}

/* Runs in a worker thread: checking user directories and reading bookmarks can
 * block on a slow or hung home directory. */
static GPtrArray *sidebar_places_load(void)
{
  static const struct { GUserDirectory dir; const char *icon; } dirs[] = {
    { G_USER_DIRECTORY_DESKTOP, "user-desktop-symbolic" }, { G_USER_DIRECTORY_DOCUMENTS, "folder-documents-symbolic" },
    { G_USER_DIRECTORY_DOWNLOAD, "folder-download-symbolic" }, { G_USER_DIRECTORY_MUSIC, "folder-music-symbolic" },
    { G_USER_DIRECTORY_PICTURES, "folder-pictures-symbolic" }, { G_USER_DIRECTORY_VIDEOS, "folder-videos-symbolic" },
  };
  GPtrArray *places = g_ptr_array_new_with_free_func(sidebar_entry_free);
  const char *home = g_get_home_dir();
  sidebar_entry_add(places, home, "Home", "user-home-symbolic", "", FALSE);
  for (guint i = 0; i < G_N_ELEMENTS(dirs); i++) {
    const char *p = g_get_user_special_dir(dirs[i].dir);
    if (!p || !strcmp(p, home) || !g_file_test(p, G_FILE_TEST_IS_DIR))
      continue;
    g_autofree char *label = g_filename_display_basename(p);
    sidebar_entry_add(places, p, label, dirs[i].icon, "", FALSE);
  }
  sidebar_entry_add(places, FILES_TRASH, "Trash", "user-trash-symbolic", "", FALSE);

  g_autofree char *file = bookmarks_file(), *text = NULL;
  if (g_file_get_contents(file, &text, NULL, NULL)) {
    g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
      char *label = strchr(lines[i], ' ');
      if (label)
        *label++ = 0;
      g_autofree char *p = g_filename_from_uri(lines[i], NULL, NULL);
      if (!p)
        continue;
      g_autofree char *base = g_filename_display_basename(p);
      sidebar_entry_add(places, p, label && *label ? label : base, "folder-symbolic", "Bookmarks", TRUE);
    }
  }
  return places;
}

static const char *row_dest(GtkWidget *w) { return g_object_get_data(G_OBJECT(w), "path"); }

static GtkWidget *place(const char *path, const char *label, const char *icon, const char *section)
{
  GtkWidget *row = gtk_list_box_row_new(), *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12), *l = gtk_label_new(label);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
  gtk_widget_set_hexpand(l, TRUE);
  gtk_box_append(GTK_BOX(box), gtk_image_new_from_icon_name(icon));
  gtk_box_append(GTK_BOX(box), l);
  gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
  andesite_label(row, label);
  gtk_widget_set_tooltip_text(row, path && strcmp(path, FILES_TRASH) ? path : NULL);
  g_object_set_data_full(G_OBJECT(row), "path", g_strdup(path), g_free);
  g_object_set_data_full(G_OBJECT(row), "section", g_strdup(section), g_free);
  gtk_widget_add_controller(row, GTK_EVENT_CONTROLLER(files_drop_target_new(row_dest)));
  return row;
}

static void on_unbookmark(GtkButton *b, gpointer w);
static void on_eject(GtkButton *b, gpointer w);

static GtkWidget *row_button(GtkWidget *row, const char *icon, const char *tip, GCallback cb, gpointer w)
{
  GtkWidget *b = gtk_button_new_from_icon_name(icon);
  gtk_widget_add_css_class(b, "flat");
  gtk_widget_add_css_class(b, "circular");
  gtk_widget_set_valign(b, GTK_ALIGN_CENTER);
  gtk_widget_set_tooltip_text(b, tip);
  g_object_set_data(G_OBJECT(b), "row", row);
  g_signal_connect(b, "clicked", cb, w);
  gtk_box_append(GTK_BOX(gtk_list_box_row_get_child(GTK_LIST_BOX_ROW(row))), b);
  return b;
}

static void mark_current(FilesWindow *w)
{
  FilesView *v = current(w);
  if (!v)
    return;
  const char *loc = files_view_get_location(v);
  GtkListBoxRow *found = NULL, *row;
  for (int i = 0; (row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->sidebar), i)); i++)
    if (!g_strcmp0(g_object_get_data(G_OBJECT(row), "path"), loc)) {
      found = row;
      break;
    }
  gtk_list_box_select_row(GTK_LIST_BOX(w->sidebar), found);
}

static void rebuild_sidebar(FilesWindow *w)
{
  if (w->disposed || !w->sidebar)
    return;
  GtkListBox *box = GTK_LIST_BOX(w->sidebar);
  gtk_list_box_remove_all(box);
  for (guint i = 0; w->places && i < w->places->len; i++) {
    SidebarEntry *e = g_ptr_array_index(w->places, i);
    GtkWidget *row = place(e->path, e->label, e->icon, e->section);
    if (e->bookmark)
      row_button(row, "list-remove-symbolic", "Remove the bookmark", G_CALLBACK(on_unbookmark), w);
    gtk_list_box_append(box, row);
  }
  GtkWidget *sys = place("/", "System", "drive-harddisk-symbolic", "Drives");
  gtk_list_box_append(box, sys);
  if (w->volumes) {
    GVariantIter it;
    GVariant *vol;
    g_variant_iter_init(&it, w->volumes);
    while ((vol = g_variant_iter_next_value(&it))) {
      g_autoptr(GVariant) own = vol;
      const char *dev = andesite_dict_string(vol, "device"), *label = andesite_dict_string(vol, "label");
      const char *mount = andesite_dict_string(vol, "mount_point");
      gboolean removable = andesite_dict_bool(vol, "removable");
      if (andesite_dict_bool(vol, "system") || !*andesite_dict_string(vol, "fstype"))
        continue;
      g_autofree char *size = g_format_size(andesite_dict_uint(vol, "size"));
      g_autofree char *name = *label ? g_strdup(label) : g_strdup_printf("%s drive", size);
      GtkWidget *row = place(*mount ? mount : NULL, name, removable ? "drive-removable-media-symbolic" : "drive-harddisk-symbolic", "Drives");
      g_object_set_data_full(G_OBJECT(row), "device", g_strdup(dev), g_free);
      g_object_set_data(G_OBJECT(row), "removable", GINT_TO_POINTER(removable));
      if (*mount || removable)
        row_button(row, "media-eject-symbolic", removable ? "Eject" : "Unmount", G_CALLBACK(on_eject), w);
      gtk_list_box_append(box, row);
    }
  }
  mark_current(w);
}

typedef struct { GWeakRef window; guint serial; } WindowCall;

static void window_call_free(gpointer data)
{
  WindowCall *c = data;
  g_weak_ref_clear(&c->window);
  g_free(c);
}

static void on_places_loaded(GObject *source, GAsyncResult *res, gpointer data)
{
  (void)source;
  (void)data;
  GTask *task = G_TASK(res);
  WindowCall *c = g_task_get_task_data(task);
  g_autoptr(GError) e = NULL;
  g_autoptr(GPtrArray) places = g_task_propagate_pointer(task, &e);
  g_autoptr(GObject) owner = g_weak_ref_get(&c->window);
  if (!places || !owner)
    return;
  FilesWindow *w = FILES_WINDOW(owner);
  if (w->disposed || !gtk_window_get_application(GTK_WINDOW(w)) || c->serial != w->places_serial)
    return;
  g_clear_pointer(&w->places, g_ptr_array_unref);
  w->places = g_steal_pointer(&places);
  rebuild_sidebar(w);
}

static void places_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  (void)source;
  (void)data;
  (void)cancel;
  g_task_return_pointer(task, sidebar_places_load(), (GDestroyNotify)g_ptr_array_unref);
}

static void refresh_places(FilesWindow *w)
{
  if (w->disposed)
    return;
  WindowCall *c = g_new0(WindowCall, 1);
  g_weak_ref_init(&c->window, w);
  c->serial = ++w->places_serial;
  GTask *task = g_task_new(NULL, NULL, on_places_loaded, NULL);
  g_task_set_task_data(task, c, window_call_free);
  g_task_run_in_thread(task, places_thread);
  g_object_unref(task);
}

static void refresh_places_all(GtkApplication *app)
{
  for (GList *l = gtk_application_get_windows(app); l; l = l->next)
    if (FILES_IS_WINDOW(l->data))
      refresh_places(FILES_WINDOW(l->data));
}

static void on_volumes(GObject *source, GAsyncResult *res, gpointer data)
{
  (void)source;
  WindowCall *c = data;
  g_autoptr(GError) e = NULL;
  g_autoptr(GVariant) v = andesite_call_finish(res, &e);
  g_autoptr(GObject) owner = g_weak_ref_get(&c->window);
  guint serial = c->serial;
  g_weak_ref_clear(&c->window);
  g_free(c);
  if (!owner)
    return;
  FilesWindow *w = FILES_WINDOW(owner);
  if (w->disposed || !gtk_window_get_application(GTK_WINDOW(w)) || serial != w->sidebar_serial || g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED))
    return;
  if (!v) {
    if (w->volumes) {
      g_clear_pointer(&w->volumes, g_variant_unref);
      rebuild_sidebar(w);
    }
    return;
  }
  g_autoptr(GVariant) list = g_variant_get_child_value(v, 0);
  if (w->volumes && g_variant_equal(w->volumes, list))
    return;
  g_clear_pointer(&w->volumes, g_variant_unref);
  w->volumes = g_variant_ref(list);
  rebuild_sidebar(w);
}

static void refresh_sidebar(FilesWindow *w)
{
  if (w->disposed)
    return;
  guint serial = ++w->sidebar_serial;
  if (w->sidebar_cancel)
    g_cancellable_cancel(w->sidebar_cancel);
  g_clear_object(&w->sidebar_cancel);
  w->sidebar_cancel = g_cancellable_new();
  WindowCall *c = g_new0(WindowCall, 1);
  g_weak_ref_init(&c->window, w);
  c->serial = serial;
  andesite_call("Storage", "ListVolumes", NULL, NULL, w->sidebar_cancel, on_volumes, c);
}

/* A drive came or went, or was mounted: every window should know. */
static void refresh_all(void)
{
  for (GList *l = gtk_application_get_windows(GTK_APPLICATION(g_application_get_default())); l; l = l->next)
    if (FILES_IS_WINDOW(l->data))
      refresh_sidebar(l->data);
}

static void on_volume_signal(GVariant *params, gpointer w) { refresh_sidebar(w); }

typedef enum { BOOKMARK_UNCHANGED, BOOKMARK_WRITTEN, BOOKMARK_EXISTS, BOOKMARK_ERROR } BookmarkOutcome;

typedef struct {
  GWeakRef window;
  gboolean add;
  char *path, *uri;
  BookmarkOutcome outcome;
  char *message;
} BookmarkJob;

/* All windows share gtk-3.0/bookmarks. Keep read/modify/write operations in
 * input order, off the UI thread, and keep committed clicks alive on exit. */
static GQueue bookmark_jobs = G_QUEUE_INIT; /* main context only, head is running */
static gboolean bookmarks_changed;
#define MAX_BOOKMARK_JOBS 64

static void bookmark_job_free(gpointer data)
{
  BookmarkJob *j = data;
  g_weak_ref_clear(&j->window);
  g_free(j->path);
  g_free(j->uri);
  g_free(j->message);
  g_free(j);
}

static void bookmark_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  (void)source;
  (void)cancel;
  BookmarkJob *j = data;
  g_autofree char *file = bookmarks_file(), *text = NULL;
  g_autoptr(GError) e = NULL;
  if (!g_file_get_contents(file, &text, NULL, &e)) {
    if (!g_error_matches(e, G_FILE_ERROR, G_FILE_ERROR_NOENT)) {
      j->outcome = BOOKMARK_ERROR;
      j->message = g_strdup(e->message);
      g_task_return_boolean(task, TRUE);
      return;
    }
    if (!j->add) {
      g_task_return_boolean(task, TRUE);
      return;
    }
    g_clear_error(&e);
  }
  g_auto(GStrv) lines = g_strsplit(text ? text : "", "\n", -1);
  if (j->add) {
    for (int i = 0; lines[i]; i++)
      if (g_str_has_prefix(lines[i], j->uri) &&
          (!lines[i][strlen(j->uri)] || lines[i][strlen(j->uri)] == ' ')) {
        j->outcome = BOOKMARK_EXISTS;
        g_task_return_boolean(task, TRUE);
        return;
      }
    g_autofree char *dir = g_path_get_dirname(file);
    g_autofree char *all = g_strconcat(text ? text : "", text && *text && !g_str_has_suffix(text, "\n") ? "\n" : "",
                                       j->uri, "\n", NULL);
    g_mkdir_with_parents(dir, 0700);
    if (!g_file_set_contents(file, all, -1, &e)) {
      j->outcome = BOOKMARK_ERROR;
      j->message = g_strdup(e ? e->message : "Cannot save the bookmark");
    } else {
      j->outcome = BOOKMARK_WRITTEN;
    }
  } else {
    g_autoptr(GString) out = g_string_new(NULL);
    for (int i = 0; lines[i]; i++) {
      g_autofree char *uri = g_strndup(lines[i], strcspn(lines[i], " "));
      g_autofree char *p = g_filename_from_uri(uri, NULL, NULL);
      if (*lines[i] && g_strcmp0(p, j->path))
        g_string_append_printf(out, "%s\n", lines[i]);
    }
    if (g_file_set_contents(file, out->str, out->len, &e)) {
      j->outcome = BOOKMARK_WRITTEN;
    } else {
      j->outcome = BOOKMARK_ERROR;
      j->message = g_strdup(e->message);
    }
  }
  g_task_return_boolean(task, TRUE);
}

static void on_bookmark_done(GObject *source, GAsyncResult *res, gpointer data)
{
  (void)data;
  GTask *task = G_TASK(res);
  BookmarkJob *j = g_task_get_task_data(task);
  g_assert(g_queue_peek_head(&bookmark_jobs) == task);
  if (j->outcome == BOOKMARK_WRITTEN)
    bookmarks_changed = TRUE;
  g_autoptr(FilesWindow) w = g_weak_ref_get(&j->window);
  if (w && !w->disposed && gtk_window_get_application(GTK_WINDOW(w))) {
    if (j->outcome == BOOKMARK_EXISTS)
      andesite_toast(GTK_WIDGET(w), "This folder is bookmarked already");
    else if (j->outcome == BOOKMARK_ERROR && j->message)
      andesite_toast(GTK_WIDGET(w), "%s", j->message);
  }
  g_object_unref(g_queue_pop_head(&bookmark_jobs));
  GTask *next = g_queue_peek_head(&bookmark_jobs);
  if (next) {
    g_task_run_in_thread(next, bookmark_thread);
  } else if (bookmarks_changed) {
    bookmarks_changed = FALSE;
    refresh_places_all(GTK_APPLICATION(source));
  }
  g_application_release(G_APPLICATION(source));
}

static void start_bookmark_job(FilesWindow *w, gboolean add, const char *path, const char *uri)
{
  GtkApplication *app = gtk_window_get_application(GTK_WINDOW(w));
  if (w->disposed || !app)
    return;
  if (bookmark_jobs.length >= MAX_BOOKMARK_JOBS) {
    andesite_toast(GTK_WIDGET(w), "Wait for the pending bookmark changes to finish");
    return;
  }
  BookmarkJob *j = g_new0(BookmarkJob, 1);
  g_weak_ref_init(&j->window, w);
  j->add = add;
  j->path = g_strdup(path);
  j->uri = g_strdup(uri);
  GTask *task = g_task_new(app, NULL, on_bookmark_done, NULL);
  g_task_set_task_data(task, j, bookmark_job_free);
  g_application_hold(G_APPLICATION(app));
  g_queue_push_tail(&bookmark_jobs, task);
  if (bookmark_jobs.length == 1)
    g_task_run_in_thread(task, bookmark_thread);
}

static void on_unbookmark(GtkButton *b, gpointer data)
{
  const char *path = g_object_get_data(g_object_get_data(G_OBJECT(b), "row"), "path");
  if (path)
    start_bookmark_job(FILES_WINDOW(data), FALSE, path, NULL);
}

static void act_bookmark(GSimpleAction *a, GVariant *p, gpointer w)
{
  FilesWindow *win = w;
  FilesView *v = current(win);
  const char *loc = v ? files_view_get_location(v) : FILES_TRASH;
  if (!strcmp(loc, FILES_TRASH))
    return;
  g_autofree char *uri = g_filename_to_uri(loc, NULL, NULL);
  if (!uri) {
    andesite_toast(GTK_WIDGET(win), "This folder cannot be bookmarked because its name is not valid Unicode");
    return;
  }
  start_bookmark_job(win, TRUE, NULL, uri);
}

typedef struct { FilesWindow *w; char *device; gboolean eject; } Drive;
static void drive_free(Drive *d)
{
  g_object_unref(d->w);
  g_free(d->device);
  g_free(d);
}

static void on_mounted(GObject *source, GAsyncResult *res, gpointer data)
{
  Drive *d = data;
  g_autoptr(GError) e = NULL;
  g_autoptr(GVariant) v = andesite_call_finish(res, &e);
  g_autofree char *text = e ? andesite_error_text(e) : NULL;
  if (text)
    andesite_toast(GTK_WIDGET(d->w), "%s", text);
  if (v && !d->eject) {
    const char *path;
    g_variant_get(v, "(&s)", &path);
    if (current(d->w))
      files_view_go(current(d->w), path);
  } else if (v) {
    andesite_toast(GTK_WIDGET(d->w), "The drive can be removed now");
  }
  refresh_all();
  drive_free(d);
}

static void on_eject(GtkButton *b, gpointer data)
{
  FilesWindow *w = data;
  GObject *row = g_object_get_data(G_OBJECT(b), "row");
  const char *mount = g_object_get_data(row, "path");
  /* leave the drive, or it stays busy */
  for (int i = 0; mount && i < adw_tab_view_get_n_pages(ADW_TAB_VIEW(w->tabs)); i++) {
    FilesView *v = FILES_VIEW(adw_tab_page_get_child(adw_tab_view_get_nth_page(ADW_TAB_VIEW(w->tabs), i)));
    size_t n = strlen(mount);
    const char *loc = files_view_get_location(v);
    if (!strncmp(loc, mount, n) && (!loc[n] || loc[n] == '/'))
      files_view_go(v, g_get_home_dir());
  }
  Drive *d = g_new0(Drive, 1);
  d->w = g_object_ref(w);
  d->eject = TRUE;
  gboolean removable = GPOINTER_TO_INT(g_object_get_data(row, "removable"));
  andesite_call("Storage", removable ? "Eject" : "Unmount", g_variant_new("(s)", g_object_get_data(row, "device")),
                "Unmount a drive", NULL, on_mounted, d);
}

static void on_place(GtkListBox *box, GtkListBoxRow *row, gpointer data)
{
  FilesWindow *w = data;
  const char *path = g_object_get_data(G_OBJECT(row), "path"), *dev = g_object_get_data(G_OBJECT(row), "device");
  FilesView *v = current(w);
  if (path && v) {
    files_view_go(v, path);
  } else if (dev) {
    Drive *d = g_new0(Drive, 1);
    d->w = g_object_ref(w);
    andesite_call("Storage", "Mount", g_variant_new("(s)", dev), "Open a drive", NULL, on_mounted, d);
  }
  if (adw_overlay_split_view_get_collapsed(ADW_OVERLAY_SPLIT_VIEW(w->split)))
    adw_overlay_split_view_set_show_sidebar(ADW_OVERLAY_SPLIT_VIEW(w->split), FALSE);
}

static void sidebar_header(GtkListBoxRow *row, GtkListBoxRow *before, gpointer data)
{
  const char *s = g_object_get_data(G_OBJECT(row), "section"), *b = before ? g_object_get_data(G_OBJECT(before), "section") : "";
  if (!g_strcmp0(s, b)) {
    gtk_list_box_row_set_header(row, NULL);
    return;
  }
  GtkWidget *l = gtk_label_new(s);
  gtk_label_set_xalign(GTK_LABEL(l), 0);
  gtk_widget_add_css_class(l, "caption-heading");
  gtk_widget_add_css_class(l, "dim-label");
  gtk_widget_set_margin_start(l, 12);
  gtk_widget_set_margin_top(l, 12);
  gtk_widget_set_margin_bottom(l, 6);
  gtk_list_box_row_set_header(row, l);
}

/* --- Tabs ---------------------------------------------------------------- */

static void update(FilesWindow *w)
{
  FilesView *v = current(w);
  if (!v)
    return;
  g_autofree char *title = files_view_get_title(v), *status = files_view_get_status(v);
  gtk_window_set_title(GTK_WINDOW(w), title);
  gtk_label_set_label(GTK_LABEL(w->status), status);
  gtk_widget_set_sensitive(w->back, files_view_can_back(v));
  gtk_widget_set_sensitive(w->forward, files_view_can_forward(v));
  gtk_widget_set_sensitive(w->up, files_view_can_up(v));
}

static void on_view_changed(FilesView *v, gpointer data)
{
  FilesWindow *w = data;
  AdwTabPage *p = adw_tab_view_get_page(ADW_TAB_VIEW(w->tabs), GTK_WIDGET(v));
  g_autofree char *title = files_view_get_title(v);
  adw_tab_page_set_title(p, title);
  adw_tab_page_set_tooltip(p, NULL);
  if (v != current(w))
    return;
  const char *shown = g_object_get_data(G_OBJECT(w->crumbs), "location");
  if (g_strcmp0(shown, files_view_get_location(v))) {
    g_object_set_data_full(G_OBJECT(w->crumbs), "location", g_strdup(files_view_get_location(v)), g_free);
    show_path(w, v);
    mark_current(w);
    gtk_stack_set_visible_child_name(GTK_STACK(w->path_stack), "crumbs");
  }
  /* Each tab owns its query; the search bar is shared by all of them. */
  const char *query = files_view_get_search(v);
  if (g_strcmp0(gtk_editable_get_text(GTK_EDITABLE(w->search)), query ? query : ""))
    gtk_editable_set_text(GTK_EDITABLE(w->search), query ? query : "");
  if (gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar)) != (query != NULL))
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(w->search_bar), query != NULL);
  update(w);
}

static void on_open_tab(FilesView *v, const char *location, gpointer w);

static FilesView *add_tab(FilesWindow *w, const char *location, gboolean select)
{
  FilesView *v = files_view_new(location);
  AdwTabPage *p = adw_tab_view_add_page(ADW_TAB_VIEW(w->tabs), GTK_WIDGET(v), NULL);
  g_signal_connect_object(v, "changed", G_CALLBACK(on_view_changed), w, 0);
  g_signal_connect_object(v, "open-tab", G_CALLBACK(on_open_tab), w, 0);
  if (select)
    adw_tab_view_set_selected_page(ADW_TAB_VIEW(w->tabs), p);
  on_view_changed(v, w);
  return v;
}

static void on_open_tab(FilesView *v, const char *location, gpointer w) { add_tab(w, location, FALSE); }

static void on_tab_switched(GObject *o, GParamSpec *ps, gpointer data)
{
  FilesWindow *w = data;
  FilesView *v = current(w);
  if (!v)
    return;
  g_object_set_data(G_OBJECT(w->crumbs), "location", NULL);
  on_view_changed(v, w);
  files_view_refresh_prefs(v);
}

static void on_tab_count(GObject *o, GParamSpec *ps, gpointer w)
{
  if (!adw_tab_view_get_n_pages(ADW_TAB_VIEW(o)))
    gtk_window_close(w);
}

static AdwTabView *on_create_window(AdwTabView *t, gpointer w)
{
  FilesWindow *n = files_window_new(gtk_window_get_application(w));
  gtk_window_present(GTK_WINDOW(n));
  return ADW_TAB_VIEW(n->tabs);
}

/* A page dragged here from another window reports to this one from now on. */
static void on_attached(AdwTabView *t, AdwTabPage *p, int pos, gpointer w)
{
  GtkWidget *v = adw_tab_page_get_child(p);
  g_signal_handlers_disconnect_matched(v, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_view_changed, NULL);
  g_signal_handlers_disconnect_matched(v, G_SIGNAL_MATCH_FUNC, 0, 0, NULL, on_open_tab, NULL);
  g_signal_connect_object(v, "changed", G_CALLBACK(on_view_changed), w, 0);
  g_signal_connect_object(v, "open-tab", G_CALLBACK(on_open_tab), w, 0);
}

/* --- Search and path entry ----------------------------------------------- */

static void on_search(GtkSearchEntry *e, gpointer data)
{
  FilesWindow *w = data;
  FilesView *v = current(w);
  if (v)
    files_view_search(v, gtk_editable_get_text(GTK_EDITABLE(e)));
}

static void on_search_mode(GObject *o, GParamSpec *ps, gpointer data)
{
  FilesWindow *w = data;
  FilesView *v = current(w);
  if (v && !gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(o))) {
    files_view_search(v, NULL);
    if (*gtk_editable_get_text(GTK_EDITABLE(w->search)))
      gtk_editable_set_text(GTK_EDITABLE(w->search), "");
  }
}

typedef enum { ENTRY_PATH_NONE, ENTRY_PATH_FILE, ENTRY_PATH_DIR } EntryPathKind;
typedef struct {
  GWeakRef window, view;
  char *path;
  guint serial, location_revision;
} EntryCheck;

static void entry_check_free(gpointer data)
{
  EntryCheck *c = data;
  g_weak_ref_clear(&c->window);
  g_weak_ref_clear(&c->view);
  g_free(c->path);
  g_free(c);
}

static void entry_check_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  (void)source;
  (void)cancel;
  EntryCheck *c = data;
  EntryPathKind kind = ENTRY_PATH_NONE;
  if (!strcmp(c->path, FILES_TRASH))
    kind = ENTRY_PATH_DIR;
  else if (g_file_test(c->path, G_FILE_TEST_IS_REGULAR))
    kind = ENTRY_PATH_FILE;
  else if (g_file_test(c->path, G_FILE_TEST_IS_DIR))
    kind = ENTRY_PATH_DIR;
  g_task_return_int(task, kind);
}

static void on_entry_checked(GObject *source, GAsyncResult *res, gpointer data)
{
  (void)source;
  (void)data;
  GTask *task = G_TASK(res);
  EntryCheck *c = g_task_get_task_data(task);
  g_autoptr(GError) e = NULL;
  gssize kind = g_task_propagate_int(task, &e);
  g_autoptr(GObject) owner = g_weak_ref_get(&c->window);
  g_autoptr(GObject) view_owner = g_weak_ref_get(&c->view);
  if (e || !owner || !view_owner)
    return;
  FilesWindow *w = FILES_WINDOW(owner);
  FilesView *v = FILES_VIEW(view_owner);
  if (w->disposed || !gtk_window_get_application(GTK_WINDOW(w)) || c->serial != w->entry_serial ||
      current(w) != v || c->location_revision != files_view_location_revision(v) ||
      gtk_stack_get_visible_child(GTK_STACK(w->path_stack)) != w->entry)
    return;
  if (kind == ENTRY_PATH_FILE) {
    g_autofree char *dir = g_path_get_dirname(c->path);
    files_view_select(v, c->path);
    files_view_go(v, dir);
  } else if (kind == ENTRY_PATH_DIR) {
    files_view_go(v, c->path);
  } else {
    gtk_widget_add_css_class(w->entry, "error");
    andesite_toast(GTK_WIDGET(w), "There is no such folder");
    return;
  }
  gtk_widget_remove_css_class(w->entry, "error");
  gtk_stack_set_visible_child_name(GTK_STACK(w->path_stack), "crumbs");
  files_view_focus(v);
}

static void invalidate_entry(FilesWindow *w)
{
  w->entry_serial++;
}

static void on_entry(GtkEntry *e, gpointer data)
{
  FilesWindow *w = data;
  FilesView *v = current(w);
  const char *text = gtk_editable_get_text(GTK_EDITABLE(e));
  if (!v || !*text)
    return;
  const char *here = !strcmp(files_view_get_location(v), FILES_TRASH) ? g_get_home_dir() : files_view_get_location(v);
  g_autofree char *path = *text == '~' && (text[1] == '/' || !text[1]) ? g_build_filename(g_get_home_dir(), text + 1, NULL)
    : g_str_has_prefix(text, "file:") ? g_filename_from_uri(text, NULL, NULL)
    : strcmp(text, FILES_TRASH) ? g_canonicalize_filename(text, here) : g_strdup(text);
  if (!path) {
    gtk_widget_add_css_class(GTK_WIDGET(e), "error");
    andesite_toast(GTK_WIDGET(w), "There is no such folder");
    return;
  }
  EntryCheck *c = g_new0(EntryCheck, 1);
  g_weak_ref_init(&c->window, w);
  g_weak_ref_init(&c->view, v);
  c->path = g_steal_pointer(&path);
  c->serial = ++w->entry_serial;
  c->location_revision = files_view_location_revision(v);
  GTask *task = g_task_new(NULL, NULL, on_entry_checked, NULL);
  g_task_set_task_data(task, c, entry_check_free);
  g_task_run_in_thread(task, entry_check_thread);
  g_object_unref(task);
}

static gboolean on_entry_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType m, gpointer data)
{
  FilesWindow *w = data;
  if (key != GDK_KEY_Escape)
    return FALSE;
  gtk_stack_set_visible_child_name(GTK_STACK(w->path_stack), "crumbs");
  if (current(w))
    files_view_focus(current(w));
  return TRUE;
}

/* --- Jobs ---------------------------------------------------------------- */

static void on_job_cancel(GtkButton *b, gpointer job) { files_job_cancel(job); }

static GtkWidget *job_row(gpointer item, gpointer data)
{
  FilesJob *j = item;
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4), *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *title = gtk_label_new(files_job_title(j)), *bar = gtk_progress_bar_new(), *detail = gtk_label_new(NULL);
  GtkWidget *stop = gtk_button_new_from_icon_name("process-stop-symbolic");
  gtk_label_set_xalign(GTK_LABEL(title), 0);
  gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_MIDDLE);
  gtk_widget_set_hexpand(title, TRUE);
  gtk_label_set_xalign(GTK_LABEL(detail), 0);
  gtk_label_set_ellipsize(GTK_LABEL(detail), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class(detail, "caption");
  gtk_widget_add_css_class(detail, "dim-label");
  gtk_widget_add_css_class(stop, "flat");
  gtk_widget_add_css_class(stop, "circular");
  gtk_widget_set_tooltip_text(stop, "Cancel");
  g_signal_connect_object(stop, "clicked", G_CALLBACK(on_job_cancel), j, 0);
  gtk_box_append(GTK_BOX(top), title);
  gtk_box_append(GTK_BOX(top), stop);
  gtk_box_append(GTK_BOX(box), top);
  gtk_box_append(GTK_BOX(box), bar);
  gtk_box_append(GTK_BOX(box), detail);
  g_object_set_data_full(G_OBJECT(box), "job", g_object_ref(j), g_object_unref);
  g_object_set_data(G_OBJECT(box), "bar", bar);
  g_object_set_data(G_OBJECT(box), "detail", detail);
  GtkWidget *row = gtk_list_box_row_new();
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), FALSE);
  gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row), box);
  return row;
}

static gboolean tick_jobs(gpointer data)
{
  FilesWindow *w = data;
  GtkListBoxRow *row;
  for (int i = 0; (row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(w->jobs_box), i)); i++) {
    GObject *box = G_OBJECT(gtk_list_box_row_get_child(row));
    FilesJob *j = g_object_get_data(box, "job");
    double f = files_job_fraction(j);
    g_autofree char *detail = files_job_detail(j);
    if (f < 0)
      gtk_progress_bar_pulse(g_object_get_data(box, "bar"));
    else
      gtk_progress_bar_set_fraction(g_object_get_data(box, "bar"), f);
    gtk_label_set_label(g_object_get_data(box, "detail"), detail);
  }
  return G_SOURCE_CONTINUE;
}

/* Progress only matters while the window can be seen. Hidden, minimized and unmapped
 * windows must not wake up for it. */
static gboolean jobs_shown(FilesWindow *w)
{
  if (!gtk_widget_get_visible(GTK_WIDGET(w)) || !gtk_widget_get_mapped(GTK_WIDGET(w)))
    return FALSE;
  GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(w));
  return !(surface && GDK_IS_TOPLEVEL(surface) && (gdk_toplevel_get_state(GDK_TOPLEVEL(surface)) & GDK_TOPLEVEL_STATE_MINIMIZED));
}

static void update_jobs_timer(FilesWindow *w)
{
  gboolean any = g_list_model_get_n_items(files_jobs()) > 0;
  gtk_revealer_set_reveal_child(GTK_REVEALER(w->jobs_revealer), any);
  if (any && jobs_shown(w)) {
    if (!w->jobs_timer)
      w->jobs_timer = g_timeout_add(200, tick_jobs, w);
    tick_jobs(w);
  } else {
    g_clear_handle_id(&w->jobs_timer, g_source_remove);
  }
}

static void on_jobs_changed(GListModel *m, guint pos, guint removed, guint added, gpointer data) { update_jobs_timer(data); }

static void on_jobs_visibility(GObject *object, GParamSpec *pspec, gpointer data) { update_jobs_timer(data); }
static void on_jobs_unmap(GtkWidget *widget, gpointer data) { update_jobs_timer(data); }
static void on_jobs_map(GtkWidget *widget, gpointer data) { update_jobs_timer(data); }
static void on_jobs_realize(GtkWidget *widget, gpointer data)
{
  GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(widget));
  if (surface && GDK_IS_TOPLEVEL(surface))
    g_signal_connect_object(surface, "notify::state", G_CALLBACK(on_jobs_visibility), data, 0);
}

/* --- Actions ------------------------------------------------------------- */

static void act_back(GSimpleAction *a, GVariant *p, gpointer w) { if (current(w)) files_view_back(current(w)); }
static void act_forward(GSimpleAction *a, GVariant *p, gpointer w) { if (current(w)) files_view_forward(current(w)); }
static void act_up(GSimpleAction *a, GVariant *p, gpointer w) { if (current(w)) files_view_up(current(w)); }
static void act_home(GSimpleAction *a, GVariant *p, gpointer w) { if (current(w)) files_view_go(current(w), g_get_home_dir()); }
static void act_reload(GSimpleAction *a, GVariant *p, gpointer w)
{
  FilesWindow *win = w;
  FilesView *v = current(win);
  if (v)
    files_view_go(v, files_view_get_location(v));
  refresh_places(win);
  refresh_sidebar(win);
}
static void act_new_tab(GSimpleAction *a, GVariant *p, gpointer w)
{
  add_tab(w, current(w) ? files_view_get_location(current(w)) : g_get_home_dir(), TRUE);
}
static void act_close_tab(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesWindow *w = data;
  AdwTabPage *page = adw_tab_view_get_selected_page(ADW_TAB_VIEW(w->tabs));
  if (page)
    adw_tab_view_close_page(ADW_TAB_VIEW(w->tabs), page);
}
static void act_new_window(GSimpleAction *a, GVariant *p, gpointer w)
{
  FilesWindow *n = files_window_new(gtk_window_get_application(w));
  files_window_open(n, current(w) ? files_view_get_location(current(w)) : g_get_home_dir(), NULL);
  gtk_window_present(GTK_WINDOW(n));
}
static void act_location(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesWindow *w = data;
  gtk_widget_remove_css_class(w->entry, "error");
  gtk_editable_set_text(GTK_EDITABLE(w->entry), current(w) ? files_view_get_location(current(w)) : "");
  gtk_stack_set_visible_child_name(GTK_STACK(w->path_stack), "entry");
  gtk_widget_grab_focus(w->entry);
}
static void act_search(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesWindow *w = data;
  gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(w->search_bar), !gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(w->search_bar)));
}

static void refresh_views(FilesWindow *w)
{
  for (int i = 0; i < adw_tab_view_get_n_pages(ADW_TAB_VIEW(w->tabs)); i++)
    files_view_refresh_prefs(FILES_VIEW(adw_tab_page_get_child(adw_tab_view_get_nth_page(ADW_TAB_VIEW(w->tabs), i))));
  gtk_button_set_icon_name(GTK_BUTTON(w->view_button), prefs_int("list", 0) ? "view-grid-symbolic" : "view-list-symbolic");
  gtk_widget_set_tooltip_text(w->view_button, prefs_int("list", 0) ? "Show as icons" : "Show as a list");
}

static void toggle_state(GSimpleAction *a, GVariant *v, gpointer w)
{
  prefs_set_int(g_action_get_name(G_ACTION(a)), g_variant_get_boolean(v));
  g_simple_action_set_state(a, v);
  refresh_views(w);
}
static void sort_state(GSimpleAction *a, GVariant *v, gpointer w)
{
  prefs_set_int("sort", (int)g_ascii_strtoll(g_variant_get_string(v, NULL), NULL, 10));
  g_simple_action_set_state(a, v);
  refresh_views(w);
}
static void act_toggle_list(GSimpleAction *a, GVariant *p, gpointer w)
{
  g_action_change_state(g_action_map_lookup_action(G_ACTION_MAP(w), "list"), g_variant_new_boolean(!prefs_int("list", 0)));
}
static void act_icons(GSimpleAction *a, GVariant *p, gpointer w) { g_action_change_state(g_action_map_lookup_action(G_ACTION_MAP(w), "list"), g_variant_new_boolean(FALSE)); }
static void act_details(GSimpleAction *a, GVariant *p, gpointer w) { g_action_change_state(g_action_map_lookup_action(G_ACTION_MAP(w), "list"), g_variant_new_boolean(TRUE)); }
static void zoom(FilesWindow *w, int by)
{
  prefs_set_int("size", CLAMP(prefs_int("size", 1) + by, 0, 4));
  refresh_views(w);
}
static void act_zoom_in(GSimpleAction *a, GVariant *p, gpointer w) { zoom(w, 1); }
static void act_zoom_out(GSimpleAction *a, GVariant *p, gpointer w) { zoom(w, -1); }

/* Shortcuts for the visible tab work wherever the focus is, except in text fields. */
static void act_tab(GSimpleAction *a, GVariant *p, gpointer data)
{
  FilesWindow *w = data;
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(w));
  if (current(w) && !GTK_IS_EDITABLE(focus))
    gtk_widget_activate_action(GTK_WIDGET(current(w)), g_variant_get_string(p, NULL), NULL);
}

static void act_about(GSimpleAction *a, GVariant *p, gpointer w)
{
  AdwDialog *d = adw_about_dialog_new();
  g_object_set(d, "application-name", "Files", "application-icon", "org.andesite.Files", "version", ANDESITE_VERSION,
               "developer-name", "The Andesite project", "license-type", GTK_LICENSE_MIT_X11, NULL);
  adw_dialog_present(d, w);
}

static gboolean window_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType mods, gpointer data)
{
  static const struct { guint key; GdkModifierType mods; const char *action; } keys[] = {
    { GDK_KEY_c, GDK_CONTROL_MASK, "view.copy" }, { GDK_KEY_x, GDK_CONTROL_MASK, "view.cut" }, { GDK_KEY_v, GDK_CONTROL_MASK, "view.paste" },
    { GDK_KEY_z, GDK_CONTROL_MASK, "view.undo" }, { GDK_KEY_a, GDK_CONTROL_MASK, "view.select-all" }, { GDK_KEY_Delete, 0, "view.trash" },
    { GDK_KEY_Delete, GDK_SHIFT_MASK, "view.delete" }, { GDK_KEY_F2, 0, "view.rename" }, { GDK_KEY_Return, GDK_ALT_MASK, "view.properties" },
    { GDK_KEY_n, GDK_CONTROL_MASK | GDK_SHIFT_MASK, "view.new-folder" }, { GDK_KEY_t, GDK_CONTROL_MASK | GDK_ALT_MASK, "view.terminal" },
  };
  FilesWindow *w = data;
  GtkWidget *focus = gtk_window_get_focus(GTK_WINDOW(w));
  FilesView *v = current(w);
  mods &= gtk_accelerator_get_default_mod_mask();
  /* Dialogs live in this window as well: only act for the file view and the sidebar. */
  if (!v || GTK_IS_EDITABLE(focus) || adw_application_window_get_visible_dialog(ADW_APPLICATION_WINDOW(w)))
    return FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(keys); i++)
    if (gdk_keyval_to_lower(key) == gdk_keyval_to_lower(keys[i].key) && mods == keys[i].mods) {
      /* In the trash, Delete means for good. */
      const char *action = keys[i].action;
      if (!strcmp(action, "view.trash") && !strcmp(files_view_get_location(v), FILES_TRASH))
        action = "view.delete";
      gtk_widget_activate_action(GTK_WIDGET(v), action, NULL);
      return TRUE;
    }
  return FALSE;
}

static void on_mouse_button(GtkGestureClick *g, int n, double x, double y, gpointer w)
{
  guint b = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));
  if (b == 8)
    act_back(NULL, NULL, w);
  else if (b == 9)
    act_forward(NULL, NULL, w);
}

/* --- Window -------------------------------------------------------------- */

static GtkWidget *button(const char *icon, const char *tip, const char *action)
{
  GtkWidget *b = gtk_button_new_from_icon_name(icon);
  gtk_widget_set_tooltip_text(b, tip);
  gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
  return b;
}

static GMenuModel *main_menu(void)
{
  GMenu *m = g_menu_new(), *s;
  s = g_menu_new();
  g_menu_append(s, "New _Window", "win.new-window");
  g_menu_append(s, "New _Tab", "win.new-tab");
  g_menu_append(s, "_Bookmark This Folder", "win.bookmark");
  g_menu_append_section(m, NULL, G_MENU_MODEL(s));
  s = g_menu_new();
  g_menu_append(s, "_Name", "win.sort::0");
  g_menu_append(s, "_Size", "win.sort::1");
  g_menu_append(s, "T_ype", "win.sort::2");
  g_menu_append(s, "_Changed", "win.sort::3");
  g_menu_append(s, "_Reverse", "win.descending");
  g_menu_append_section(m, "Sort By", G_MENU_MODEL(s));
  s = g_menu_new();
  g_menu_append(s, "Bigger Icons", "win.zoom-in");
  g_menu_append(s, "Smaller Icons", "win.zoom-out");
  g_menu_append(s, "Show _Hidden Files", "win.hidden");
  g_menu_append_section(m, NULL, G_MENU_MODEL(s));
  s = g_menu_new();
  g_menu_append(s, "_About Files", "win.about");
  g_menu_append_section(m, NULL, G_MENU_MODEL(s));
  return G_MENU_MODEL(m);
}

static void on_size_saved(FilesWindow *w)
{
  int width, height;
  if (gtk_window_is_maximized(GTK_WINDOW(w)))
    return;
  gtk_window_get_default_size(GTK_WINDOW(w), &width, &height);
  if (width > 0 && height > 0) {
    prefs_set_int("width", width);
    prefs_set_int("height", height);
  }
}

static gboolean on_close(GtkWindow *win, gpointer data)
{
  on_size_saved(FILES_WINDOW(win));
  return FALSE;
}

static void files_window_dispose(GObject *o)
{
  FilesWindow *w = FILES_WINDOW(o);
  w->disposed = TRUE;
  g_clear_handle_id(&w->jobs_timer, g_source_remove);
  if (w->sidebar_cancel) {
    g_cancellable_cancel(w->sidebar_cancel);
    g_clear_object(&w->sidebar_cancel);
  }
  g_clear_pointer(&w->places, g_ptr_array_unref);
  g_clear_pointer(&w->volumes, g_variant_unref);
  G_OBJECT_CLASS(files_window_parent_class)->dispose(o);
}
static void files_window_class_init(FilesWindowClass *c) { G_OBJECT_CLASS(c)->dispose = files_window_dispose; }

static void files_window_init(FilesWindow *w)
{
  static const GActionEntry actions[] = {
    { "back", act_back }, { "forward", act_forward }, { "up", act_up }, { "home", act_home }, { "reload", act_reload },
    { "new-tab", act_new_tab }, { "close-tab", act_close_tab }, { "new-window", act_new_window }, { "location", act_location },
    { "search", act_search }, { "toggle-list", act_toggle_list }, { "icons", act_icons }, { "details", act_details },
    { "zoom-in", act_zoom_in }, { "zoom-out", act_zoom_out }, { "bookmark", act_bookmark }, { "about", act_about }, { "tab", act_tab, "s" },
  };
  g_action_map_add_action_entries(G_ACTION_MAP(w), actions, G_N_ELEMENTS(actions), w);
  static const char *const toggles[] = { "list", "hidden", "descending" };
  for (int i = 0; i < 3; i++) {
    g_autoptr(GSimpleAction) a = g_simple_action_new_stateful(toggles[i], NULL, g_variant_new_boolean(prefs_int(toggles[i], 0) != 0));
    g_signal_connect(a, "change-state", G_CALLBACK(toggle_state), w);
    g_action_map_add_action(G_ACTION_MAP(w), G_ACTION(a));
  }
  g_autofree char *sort = g_strdup_printf("%d", CLAMP(prefs_int("sort", 0), 0, 3));
  g_autoptr(GSimpleAction) s = g_simple_action_new_stateful("sort", G_VARIANT_TYPE_STRING, g_variant_new_string(sort));
  g_signal_connect(s, "change-state", G_CALLBACK(sort_state), w);
  g_action_map_add_action(G_ACTION_MAP(w), G_ACTION(s));

  /* sidebar */
  w->sidebar = gtk_list_box_new();
  gtk_widget_add_css_class(w->sidebar, "navigation-sidebar");
  gtk_list_box_set_header_func(GTK_LIST_BOX(w->sidebar), sidebar_header, NULL, NULL);
  g_signal_connect(w->sidebar, "row-activated", G_CALLBACK(on_place), w);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), w->sidebar);
  gtk_widget_set_vexpand(scroll, TRUE);
  w->jobs_box = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(w->jobs_box), GTK_SELECTION_NONE);
  gtk_widget_add_css_class(w->jobs_box, "boxed-list");
  gtk_widget_set_margin_start(w->jobs_box, 9);
  gtk_widget_set_margin_end(w->jobs_box, 9);
  gtk_widget_set_margin_bottom(w->jobs_box, 9);
  gtk_list_box_bind_model(GTK_LIST_BOX(w->jobs_box), files_jobs(), job_row, NULL, NULL);
  w->jobs_revealer = gtk_revealer_new();
  gtk_revealer_set_transition_type(GTK_REVEALER(w->jobs_revealer), GTK_REVEALER_TRANSITION_TYPE_SLIDE_UP);
  gtk_revealer_set_child(GTK_REVEALER(w->jobs_revealer), w->jobs_box);
  GtkWidget *side = adw_toolbar_view_new(), *side_header = adw_header_bar_new();
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(side_header), adw_window_title_new("Files", NULL));
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(side), side_header);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(side), scroll);
  adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(side), w->jobs_revealer);

  /* header */
  GtkWidget *header = adw_header_bar_new();
  w->back = button("go-previous-symbolic", "Back", "win.back");
  w->forward = button("go-next-symbolic", "Forward", "win.forward");
  w->up = button("go-up-symbolic", "Up", "win.up");
  GtkWidget *menu_toggle = gtk_toggle_button_new();
  gtk_button_set_icon_name(GTK_BUTTON(menu_toggle), "sidebar-show-symbolic");
  gtk_widget_set_tooltip_text(menu_toggle, "Places");
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), menu_toggle);
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), w->back);
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), w->forward);
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), w->up);
  w->crumbs = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  w->crumb_scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(w->crumb_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(w->crumb_scroll), w->crumbs);
  gtk_widget_set_hexpand(w->crumb_scroll, TRUE);
  w->entry = gtk_entry_new();
  andesite_label(w->entry, "Address");
  gtk_widget_set_hexpand(w->entry, TRUE);
  g_signal_connect_swapped(w->entry, "changed", G_CALLBACK(invalidate_entry), w);
  g_signal_connect(w->entry, "activate", G_CALLBACK(on_entry), w);
  GtkEventController *k = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
  g_signal_connect(k, "key-pressed", G_CALLBACK(on_entry_key), w);
  gtk_widget_add_controller(w->entry, k);
  w->path_stack = gtk_stack_new();
  gtk_stack_add_named(GTK_STACK(w->path_stack), w->crumb_scroll, "crumbs");
  gtk_stack_add_named(GTK_STACK(w->path_stack), w->entry, "entry");
  g_signal_connect_swapped(w->path_stack, "notify::visible-child", G_CALLBACK(invalidate_entry), w);
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), w->path_stack);
  adw_header_bar_set_centering_policy(ADW_HEADER_BAR(header), ADW_CENTERING_POLICY_LOOSE);
  GtkWidget *menu = gtk_menu_button_new();
  g_autoptr(GMenuModel) model = main_menu();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(menu), "open-menu-symbolic");
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu), model);
  gtk_menu_button_set_primary(GTK_MENU_BUTTON(menu), TRUE);
  gtk_widget_set_tooltip_text(menu, "Menu");
  w->view_button = button("view-list-symbolic", "", "win.toggle-list");
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), menu);
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), w->view_button);
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), button("system-search-symbolic", "Search", "win.search"));

  /* content */
  w->search = gtk_search_entry_new();
  gtk_search_entry_set_placeholder_text(GTK_SEARCH_ENTRY(w->search), "Search in this folder");
  andesite_label(w->search, "Search in this folder");
  gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(w->search), 250);
  gtk_widget_set_size_request(w->search, 360, -1);
  w->search_bar = gtk_search_bar_new();
  gtk_search_bar_set_child(GTK_SEARCH_BAR(w->search_bar), w->search);
  gtk_search_bar_connect_entry(GTK_SEARCH_BAR(w->search_bar), GTK_EDITABLE(w->search));
  g_signal_connect(w->search, "search-changed", G_CALLBACK(on_search), w);
  g_signal_connect(w->search_bar, "notify::search-mode-enabled", G_CALLBACK(on_search_mode), w);
  w->tabs = GTK_WIDGET(adw_tab_view_new());
  w->tab_bar = GTK_WIDGET(adw_tab_bar_new());
  adw_tab_bar_set_view(ADW_TAB_BAR(w->tab_bar), ADW_TAB_VIEW(w->tabs));
  g_signal_connect(w->tabs, "notify::selected-page", G_CALLBACK(on_tab_switched), w);
  g_signal_connect(w->tabs, "notify::n-pages", G_CALLBACK(on_tab_count), w);
  g_signal_connect(w->tabs, "create-window", G_CALLBACK(on_create_window), w);
  g_signal_connect(w->tabs, "page-attached", G_CALLBACK(on_attached), w);
  w->status = gtk_label_new(NULL);
  gtk_label_set_xalign(GTK_LABEL(w->status), 0);
  gtk_label_set_ellipsize(GTK_LABEL(w->status), PANGO_ELLIPSIZE_END);
  gtk_widget_add_css_class(w->status, "caption");
  gtk_widget_add_css_class(w->status, "dim-label");
  gtk_widget_set_margin_start(w->status, 12);
  gtk_widget_set_margin_end(w->status, 12);
  gtk_widget_set_margin_top(w->status, 5);
  gtk_widget_set_margin_bottom(w->status, 5);
  GtkWidget *content = adw_toolbar_view_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(content), header);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(content), w->tab_bar);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(content), w->search_bar);
  adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(content), w->status);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(content), w->tabs);

  w->split = adw_overlay_split_view_new();
  adw_overlay_split_view_set_sidebar(ADW_OVERLAY_SPLIT_VIEW(w->split), side);
  adw_overlay_split_view_set_content(ADW_OVERLAY_SPLIT_VIEW(w->split), content);
  adw_overlay_split_view_set_max_sidebar_width(ADW_OVERLAY_SPLIT_VIEW(w->split), 240);
  g_object_bind_property(w->split, "show-sidebar", menu_toggle, "active", G_BINDING_BIDIRECTIONAL | G_BINDING_SYNC_CREATE);
  g_object_bind_property(w->split, "collapsed", menu_toggle, "visible", G_BINDING_SYNC_CREATE);
  w->overlay = adw_toast_overlay_new();
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(w->overlay), w->split);
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(w), w->overlay);
  AdwBreakpoint *bp = adw_breakpoint_new(adw_breakpoint_condition_parse("max-width: 700sp"));
  GValue yes = G_VALUE_INIT;
  g_value_init(&yes, G_TYPE_BOOLEAN);
  g_value_set_boolean(&yes, TRUE);
  adw_breakpoint_add_setter(bp, G_OBJECT(w->split), "collapsed", &yes);
  adw_application_window_add_breakpoint(ADW_APPLICATION_WINDOW(w), bp);
  gtk_widget_set_size_request(GTK_WIDGET(w), 360, 300);

  gtk_window_set_default_size(GTK_WINDOW(w), prefs_int("width", 1000), prefs_int("height", 650));
  gtk_window_set_icon_name(GTK_WINDOW(w), "org.andesite.Files");
  g_signal_connect(w, "close-request", G_CALLBACK(on_close), NULL);

  k = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
  g_signal_connect(k, "key-pressed", G_CALLBACK(window_key), w);
  gtk_widget_add_controller(GTK_WIDGET(w), k);
  GtkGesture *click = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0);
  g_signal_connect(click, "pressed", G_CALLBACK(on_mouse_button), w);
  gtk_widget_add_controller(GTK_WIDGET(w), GTK_EVENT_CONTROLLER(click));

  g_signal_connect_object(files_jobs(), "items-changed", G_CALLBACK(on_jobs_changed), w, G_CONNECT_AFTER);
  g_signal_connect(w, "realize", G_CALLBACK(on_jobs_realize), w);
  g_signal_connect(w, "map", G_CALLBACK(on_jobs_map), w);
  g_signal_connect(w, "unmap", G_CALLBACK(on_jobs_unmap), w);
  g_signal_connect(w, "notify::visible", G_CALLBACK(on_jobs_visibility), w);
  on_jobs_changed(files_jobs(), 0, 0, 0, w);
  w->places = sidebar_places_default();
  rebuild_sidebar(w);
  refresh_places(w);
  andesite_watch("Storage", w, (AndesiteFunc)refresh_sidebar, w);
  andesite_on_signal("Storage", "VolumeAdded", w, on_volume_signal, w);
  andesite_on_signal("Storage", "VolumeRemoved", w, on_volume_signal, w);
  refresh_views(w);
}

FilesWindow *files_window_new(GtkApplication *app)
{
  return g_object_new(FILES_TYPE_WINDOW, "application", app, NULL);
}

void files_window_open(FilesWindow *w, const char *location, const char *select)
{
  FilesView *v = add_tab(w, location, TRUE);
  if (select)
    files_view_select(v, select);
  files_view_focus(v);
}
