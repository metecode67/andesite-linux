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

typedef struct { GtkWidget *parent; AdwDialog *dialog; char *path, *type; GtkWidget *remember; } With;

static void with_free(gpointer p)
{
  With *w = p;
  g_object_unref(w->parent);
  g_free(w->path);
  g_free(w->type);
  g_free(w);
}

static void on_app(AdwActionRow *row, gpointer data)
{
  With *w = data;
  GAppInfo *app = g_object_get_data(G_OBJECT(row), "app");
  g_autoptr(GError) e = NULL;
  g_autoptr(GFile) f = g_file_new_for_path(w->path);
  g_autoptr(GdkAppLaunchContext) ctx = gdk_display_get_app_launch_context(gtk_widget_get_display(w->parent));
  GList one = { f, NULL, NULL };
  if (adw_switch_row_get_active(ADW_SWITCH_ROW(w->remember)))
    g_app_info_set_as_default_for_type(app, w->type, NULL);
  if (!g_app_info_launch(app, &one, G_APP_LAUNCH_CONTEXT(ctx), &e))
    andesite_toast(w->parent, "%s", e->message);
  adw_dialog_close(w->dialog);
}

static void add_app(With *w, GtkWidget *group, GAppInfo *app)
{
  GtkWidget *row = adw_action_row_new();
  GIcon *icon = g_app_info_get_icon(app);
  GtkWidget *image = icon ? gtk_image_new_from_gicon(icon) : gtk_image_new_from_icon_name("application-x-executable");
  gtk_image_set_pixel_size(GTK_IMAGE(image), 32);
  adw_action_row_add_prefix(ADW_ACTION_ROW(row), image);
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(row), FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(row), g_app_info_get_display_name(app));
  gtk_list_box_row_set_activatable(GTK_LIST_BOX_ROW(row), TRUE);
  g_object_set_data_full(G_OBJECT(row), "app", g_object_ref(app), g_object_unref);
  g_signal_connect(row, "activated", G_CALLBACK(on_app), w);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(group), row);
}

void files_open_with(GtkWidget *parent, const char *path)
{
  g_autoptr(GFile) f = g_file_new_for_path(path);
  g_autoptr(GFileInfo) info = g_file_query_info(f, "standard::content-type", 0, NULL, NULL);
  if (!info) {
    andesite_toast(parent, "This item does not exist any more");
    return;
  }
  With *w = g_new0(With, 1);
  w->parent = g_object_ref(parent);
  w->path = g_strdup(path);
  w->type = g_strdup(g_file_info_get_attribute_string(info, G_FILE_ATTRIBUTE_STANDARD_CONTENT_TYPE));
  w->dialog = adw_dialog_new();
  g_object_set_data_full(G_OBJECT(w->dialog), "with", w, with_free);
  g_autofree char *name = g_filename_display_basename(path), *title = g_strdup_printf("Open “%s” With", name);
  adw_dialog_set_title(w->dialog, title);
  adw_dialog_set_content_width(w->dialog, 440);
  adw_dialog_set_content_height(w->dialog, 560);

  AdwPreferencesPage *page = ADW_PREFERENCES_PAGE(adw_preferences_page_new());
  GtkWidget *good = adw_preferences_group_new(), *other = adw_preferences_group_new(), *options = adw_preferences_group_new();
  g_autofree char *desc = g_content_type_get_description(w->type);
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(good), "Suggested");
  adw_preferences_group_set_title(ADW_PREFERENCES_GROUP(other), "Other Programs");
  g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
  GList *apps = g_app_info_get_all_for_type(w->type);
  for (GList *l = apps; l; l = l->next)
    if (g_app_info_should_show(l->data) && g_hash_table_add(seen, g_strdup(g_app_info_get_id(l->data) ? g_app_info_get_id(l->data) : "")))
      add_app(w, good, l->data);
  if (!g_hash_table_size(seen))
    adw_preferences_group_set_description(ADW_PREFERENCES_GROUP(good), "No installed program is made for this kind of file. Software may have one.");
  g_list_free_full(apps, g_object_unref);
  apps = g_app_info_get_all();
  for (GList *l = apps; l; l = l->next)
    if (g_app_info_should_show(l->data) && (g_app_info_supports_files(l->data) || g_app_info_supports_uris(l->data)) &&
        !g_hash_table_contains(seen, g_app_info_get_id(l->data) ? g_app_info_get_id(l->data) : ""))
      add_app(w, other, l->data);
  g_list_free_full(apps, g_object_unref);
  w->remember = adw_switch_row_new();
  adw_preferences_row_set_use_markup(ADW_PREFERENCES_ROW(w->remember), FALSE);
  adw_preferences_row_set_title(ADW_PREFERENCES_ROW(w->remember), "Always use it for this kind of file");
  adw_action_row_set_subtitle(ADW_ACTION_ROW(w->remember), desc);
  adw_preferences_group_add(ADW_PREFERENCES_GROUP(options), w->remember);
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(options));
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(good));
  adw_preferences_page_add(page, ADW_PREFERENCES_GROUP(other));

  GtkWidget *view = adw_toolbar_view_new();
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), adw_header_bar_new());
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(page));
  adw_dialog_set_child(w->dialog, view);
  adw_dialog_present(w->dialog, parent);
}
