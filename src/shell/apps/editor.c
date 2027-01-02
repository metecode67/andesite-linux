/* Andesite Text Editor. */
#include "andesite.h"
#include <errno.h>
#include <fcntl.h>
#include <gtksourceview/gtksource.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define WRAP_LIMIT 4096 /* lines longer than this are not wrapped */

/* --- A document: one tab ------------------------------------------------- */

typedef struct _Editor Editor;
typedef enum { FIND_NEXT, FIND_PREVIOUS, FIND_FROM_START } SearchActionKind;
typedef struct {
  SearchActionKind kind;
  guint repeats;
} SearchAction;
typedef struct {
  Editor *editor;
  GtkWidget *root, *view, *banner;
  GtkSourceBuffer *buffer, *incoming;
  GtkSourceFile *file;
  GtkSourceSearchContext *search;
  GQueue search_actions;
  guint search_idle, search_steps;
  gboolean executing_search, search_queue_full;
  AdwTabPage *page;
  char *untitled;
  gboolean loading, saving, close_after, language_chosen, lossy;
  gboolean reloading, long_lines;
  GFileMonitor *monitor;
  GCancellable *read_cancel;
} Doc;

struct _Editor {
  GtkWidget *window, *tabs, *title, *status, *language, *search_bar, *search, *replace, *replace_row, *count, *overlay;
  GtkSourceSearchSettings *search_settings;
  gboolean quitting, query_pending;
};

static GKeyFile *prefs;
static char *prefs_path;

static gboolean pref(const char *key, gboolean fallback)
{
  if (!prefs) {
    prefs = g_key_file_new();
    prefs_path = g_build_filename(g_get_user_config_dir(), "andesite", "editor.ini", NULL);
    g_key_file_load_from_file(prefs, prefs_path, 0, NULL);
  }
  g_autoptr(GError) e = NULL;
  gboolean v = g_key_file_get_boolean(prefs, "Editor", key, &e);
  return e ? fallback : v;
}

static void pref_set(const char *key, gboolean v)
{
  pref(key, FALSE);
  g_key_file_set_boolean(prefs, "Editor", key, v);
  g_autofree char *dir = g_path_get_dirname(prefs_path);
  g_mkdir_with_parents(dir, 0700);
  g_key_file_save_to_file(prefs, prefs_path, NULL);
}

static Doc *page_doc(AdwTabPage *p) { return p ? g_object_get_data(G_OBJECT(adw_tab_page_get_child(p)), "doc") : NULL; }
static Doc *current(Editor *e) { return page_doc(adw_tab_view_get_selected_page(ADW_TAB_VIEW(e->tabs))); }

static void cancel_search_actions(Doc *d)
{
  g_clear_handle_id(&d->search_idle, g_source_remove);
  g_queue_clear_full(&d->search_actions, g_free);
  d->search_steps = 0;
  d->search_queue_full = FALSE;
}

/* GtkSourceSearchContext listens to the shared query and scans the
 * whole buffer even if highlighting is off. Destroy an inactive context,
 * cancelling its idle scan and releasing its match tags. */
static void clear_doc_search(Doc *d)
{
  cancel_search_actions(d);
  if (d->search) {
    g_signal_handlers_disconnect_by_data(d->search, d);
    g_clear_object(&d->search);
  }
}

static gboolean query_matches_entry(Editor *e)
{
  if (e->query_pending)
    return FALSE;
  if (!e->search)
    return TRUE;
  const char *text = gtk_editable_get_text(GTK_EDITABLE(e->search));
  return !g_strcmp0(*text ? text : NULL, gtk_source_search_settings_get_search_text(e->search_settings));
}

/* GtkSearchEntry delays nonempty search-changed notifications. Invalidate
 * superseded work immediately on the ordinary editable change signal. */
static void note_search_entry(Editor *e, Doc *d, const char *text)
{
  e->query_pending = g_strcmp0(*text ? text : NULL,
                              gtk_source_search_settings_get_search_text(e->search_settings)) != 0;
  if (e->query_pending && d)
    clear_doc_search(d);
}

static void update_count(Editor *e);
static void sync_doc_search(Editor *e);

static char *file_name(GFile *f)
{
  g_autofree char *base = g_file_get_basename(f);
  return g_filename_display_name(base);
}

static char *doc_name(Doc *d)
{
  GFile *f = gtk_source_file_get_location(d->file);
  return f ? file_name(f) : g_strdup(d->untitled);
}

static gboolean modified(Doc *d) { return gtk_text_buffer_get_modified(GTK_TEXT_BUFFER(d->buffer)); }

/* Shorten a folder inside the home directory to ~, but not a sibling whose
 * name merely starts with the same characters (for example /home/alice2). */
static char *short_directory(const char *dir)
{
  const char *home = g_get_home_dir();
  size_t n = strlen(home);
  if (g_str_has_prefix(dir, home) && (dir[n] == '\0' || dir[n] == '/' || (n == 1 && home[0] == '/')))
    return g_strconcat("~", dir + n, NULL);
  return g_strdup(dir);
}

static void update_position(Editor *e)
{
  Doc *d = current(e);
  if (!d)
    return;
  GtkTextIter it, a, b;
  GtkTextBuffer *buf = GTK_TEXT_BUFFER(d->buffer);
  gtk_text_buffer_get_iter_at_mark(buf, &it, gtk_text_buffer_get_insert(buf));
  guint column = gtk_source_view_get_visual_column(GTK_SOURCE_VIEW(d->view), &it) + 1;
  g_autofree char *s = gtk_text_buffer_get_selection_bounds(buf, &a, &b)
    ? g_strdup_printf("Line %d, column %u, %d selected", gtk_text_iter_get_line(&it) + 1, column, ABS(gtk_text_iter_get_offset(&b) - gtk_text_iter_get_offset(&a)))
    : g_strdup_printf("Line %d, column %u", gtk_text_iter_get_line(&it) + 1, column);
  gtk_label_set_label(GTK_LABEL(e->status), s);
}

static void update_title(Doc *d)
{
  g_autofree char *name = doc_name(d);
  GFile *f = gtk_source_file_get_location(d->file);
  g_autofree char *path = f ? g_file_get_parse_name(f) : NULL;
  if (!d->page)
    return;
  adw_tab_page_set_title(d->page, name);
  g_autofree char *tip = path ? g_markup_escape_text(path, -1) : NULL;
  adw_tab_page_set_tooltip(d->page, tip ? tip : "");
  g_autoptr(GIcon) icon = modified(d) ? g_themed_icon_new("media-record-symbolic") : NULL;
  adw_tab_page_set_icon(d->page, icon);
  if (current(d->editor) != d)
    return;
  Editor *e = d->editor;
  g_autofree char *title = g_strconcat(modified(d) ? "• " : "", name, NULL);
  g_autofree char *dir = f && g_file_peek_path(f) ? g_path_get_dirname(g_file_peek_path(f)) : NULL;
  g_autofree char *shown = !dir ? g_strdup(modified(d) ? "Not saved" : "") : short_directory(dir);
  gtk_window_set_title(GTK_WINDOW(e->window), title);
  adw_window_title_set_title(ADW_WINDOW_TITLE(e->title), title);
  adw_window_title_set_subtitle(ADW_WINDOW_TITLE(e->title), shown);
  GtkSourceLanguage *l = gtk_source_buffer_get_language(d->buffer);
  gtk_menu_button_set_label(GTK_MENU_BUTTON(e->language), l ? gtk_source_language_get_name(l) : "Plain Text");
  update_position(e);
}

static void apply_scheme(Doc *d)
{
  gboolean dark = adw_style_manager_get_dark(adw_style_manager_get_default());
  GtkSourceStyleSchemeManager *m = gtk_source_style_scheme_manager_get_default();
  GtkSourceStyleScheme *s = gtk_source_style_scheme_manager_get_scheme(m, dark ? "Adwaita-dark" : "Adwaita");
  if (s)
    gtk_source_buffer_set_style_scheme(d->buffer, s);
}

static void apply_prefs(Doc *d)
{
  GtkSourceView *v = GTK_SOURCE_VIEW(d->view);
  gtk_source_view_set_show_line_numbers(v, pref("line-numbers", TRUE));
  gtk_source_view_set_highlight_current_line(v, pref("current-line", TRUE));
  /* Wrapping a very long line takes seconds in Pango/GTK, so such documents stay
   * unwrapped and scroll horizontally instead. */
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v), pref("wrap", TRUE) && !d->long_lines ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE);
  gtk_source_view_set_insert_spaces_instead_of_tabs(v, pref("spaces", FALSE));
}

static void guess_language(Doc *d)
{
  GFile *f = gtk_source_file_get_location(d->file);
  if (!f)
    return;
  g_autofree char *name = g_file_get_basename(f);
  GtkTextIter a, b;
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(d->buffer), &a);
  b = a;
  gtk_text_iter_forward_chars(&b, 1024);
  g_autofree char *text = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(d->buffer), &a, &b, FALSE);
  gboolean unsure;
  g_autofree char *type = g_content_type_guess(name, (const guchar *)text, strlen(text), &unsure);
  g_autofree char *mime = unsure ? NULL : g_content_type_get_mime_type(type);
  GtkSourceLanguage *l = gtk_source_language_manager_guess_language(gtk_source_language_manager_get_default(), name, mime);
  gtk_source_buffer_set_language(d->buffer, l);
}

static void show_error(Doc *d, const char *heading, const char *text)
{
  AdwDialog *a = adw_alert_dialog_new(heading, text);
  adw_alert_dialog_add_response(ADW_ALERT_DIALOG(a), "close", "_Close");
  adw_dialog_present(a, d->editor->window);
}

/* A long filename can be wider than the alert heading. The body wraps it. */
static void show_file_error(Doc *d, const char *heading, GFile *file, const char *text)
{
  /* GIO often includes the full path. Other errors give only the reason. */
  g_autofree char *path = g_file_get_parse_name(file);
  if (strstr(text, path)) {
    show_error(d, heading, text);
    return;
  }
  g_autofree char *name = file_name(file);
  g_autofree char *body = g_strdup_printf("“%s”\n%s", name, text);
  show_error(d, heading, body);
}

/* --- Watching the file --------------------------------------------------- */

static void on_monitor(GFileMonitor *m, GFile *a, GFile *b, GFileMonitorEvent ev, gpointer data)
{
  Doc *d = data;
  if (d->saving || d->loading || ev == G_FILE_MONITOR_EVENT_ATTRIBUTE_CHANGED)
    return;
  gtk_source_file_check_file_on_disk(d->file);
  if (gtk_source_file_is_externally_modified(d->file)) {
    adw_banner_set_title(ADW_BANNER(d->banner), modified(d) ? "The file was changed by another program. Reloading loses your changes"
                                                             : "The file was changed by another program");
    adw_banner_set_button_label(ADW_BANNER(d->banner), "_Reload");
    adw_banner_set_revealed(ADW_BANNER(d->banner), TRUE);
  } else if (gtk_source_file_is_deleted(d->file)) {
    adw_banner_set_title(ADW_BANNER(d->banner), "The file was moved or deleted. Save it to keep it");
    adw_banner_set_button_label(ADW_BANNER(d->banner), NULL);
    adw_banner_set_revealed(ADW_BANNER(d->banner), TRUE);
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), TRUE);
  }
}

static void watch(Doc *d)
{
  g_clear_object(&d->monitor);
  adw_banner_set_revealed(ADW_BANNER(d->banner), FALSE);
  GFile *f = gtk_source_file_get_location(d->file);
  d->monitor = f ? g_file_monitor_file(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL) : NULL;
  if (d->monitor)
    g_signal_connect(d->monitor, "changed", G_CALLBACK(on_monitor), d);
}

/* --- Loading ------------------------------------------------------------- */

static void connect_buffer(Doc *d);
static Doc *doc_new(Editor *e);

typedef struct {
  Doc *d;
  GtkWidget *root;
  GtkSourceBuffer *incoming;
  GError *error;
  char *path;
  gboolean ok;
} Loaded;

/* Only an abandoned load is cancelled. Saves and the old buffer during
 * a failed reload are independent of this token. The callback owns the
 * root until the loader (or the subsequent scanner) has finished. */
static void cancel_file_read(Doc *d)
{
  if (d->read_cancel)
    g_cancellable_cancel(d->read_cancel);
}

static void start_file_read(Doc *d, GAsyncReadyCallback callback, gpointer data)
{
  d->read_cancel = g_cancellable_new();
  g_autoptr(GtkSourceFileLoader) loader = gtk_source_file_loader_new(d->incoming, d->file);
  gtk_source_file_loader_load_async(loader, G_PRIORITY_DEFAULT, d->read_cancel,
                                    NULL, NULL, NULL, callback, data);
}

static void finish_load(Loaded *l, gboolean long_lines)
{
  Doc *d = l->d;
  g_autoptr(GtkWidget) hold = g_steal_pointer(&l->root);
  g_autoptr(GError) e = g_steal_pointer(&l->error);
  g_autoptr(GtkSourceBuffer) incoming = g_steal_pointer(&l->incoming);
  gboolean ok = l->ok, reloading = d->reloading;
  g_free(l->path);
  g_free(l);
  g_clear_object(&d->read_cancel);
  d->reloading = FALSE;
  d->loading = FALSE;
  if (!d->page)
    return;
  adw_tab_page_set_loading(d->page, FALSE);
  GtkSourceLanguage *chosen = NULL;
  /* "conversion fallback" means that some bytes could not be decoded: saving would destroy them */
  gboolean lossy = g_error_matches(e, GTK_SOURCE_FILE_LOADER_ERROR, GTK_SOURCE_FILE_LOADER_ERROR_CONVERSION_FALLBACK);
  /* Reload into a separate buffer. A failed or partial read must leave
   * the text, undo history, selection and modified flag intact. */
  if (reloading && !ok && !lossy) {
    gtk_text_view_set_editable(GTK_TEXT_VIEW(d->view), !d->lossy);
    if (current(d->editor) == d) {
      sync_doc_search(d->editor);
      update_count(d->editor);
    }
    show_error(d, "Cannot reload the file", e->message);
    return;
  }
  if (incoming) {
    if (d->language_chosen && gtk_source_buffer_get_language(d->buffer))
      chosen = g_object_ref(gtk_source_buffer_get_language(d->buffer));
    d->long_lines = long_lines;
    /* Before swapping: a very long line must never be laid out wrapped. */
    apply_prefs(d);
    g_signal_handlers_disconnect_by_data(d->buffer, d);
    clear_doc_search(d);
    g_set_object(&d->buffer, incoming);
    gtk_text_view_set_buffer(GTK_TEXT_VIEW(d->view), GTK_TEXT_BUFFER(d->buffer));
    connect_buffer(d);
    apply_scheme(d);
    if (d->language_chosen)
      gtk_source_buffer_set_language(d->buffer, chosen);
  }
  d->lossy = lossy;
  gtk_text_view_set_editable(GTK_TEXT_VIEW(d->view), !lossy);
  if (g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_FOUND)) {
    /* "andesite-editor new.txt" starts a new file with that name */
    andesite_toast(d->view, "This is a new file");
  } else if (lossy) {
    adw_banner_set_title(ADW_BANNER(d->banner), "This is not a text file. It is shown, but cannot be changed here");
    adw_banner_set_button_label(ADW_BANNER(d->banner), NULL);
  } else if (!ok) {
    show_file_error(d, "Cannot open the file", gtk_source_file_get_location(d->file), e->message);
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), FALSE);
    /* Keep the editor open behind the error if this was its only tab. */
    if (adw_tab_view_get_n_pages(ADW_TAB_VIEW(d->editor->tabs)) == 1)
      doc_new(d->editor);
    adw_tab_view_close_page(ADW_TAB_VIEW(d->editor->tabs), d->page);
    return;
  }
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), FALSE);
  g_clear_object(&chosen);
  GtkTextIter start;
  gtk_text_buffer_get_start_iter(GTK_TEXT_BUFFER(d->buffer), &start);
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->buffer), &start);
  if (!d->language_chosen)
    guess_language(d);
  watch(d);
  if (lossy)
    adw_banner_set_revealed(ADW_BANNER(d->banner), TRUE);
  update_title(d);
}

/* A line that long would make GTK wrap and shape the whole line for every
 * layout pass. Look for one on a worker thread, stopping at the first hit. */
static void scan_worker(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  Loaded *l = data;
  if (g_task_return_error_if_cancelled(task))
    return;
  gboolean long_lines = FALSE;
  int fd = open(l->path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  struct stat st;
  if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) {
    gchar buf[65536];
    gsize line = 0;
    while (!g_cancellable_is_cancelled(cancellable)) {
      ssize_t n = read(fd, buf, sizeof buf);
      if (n < 0 && errno == EINTR)
        continue;
      if (n <= 0)
        break;
      for (ssize_t i = 0; i < n; i++) {
        if (buf[i] == '\n')
          line = 0;
        else if (++line > WRAP_LIMIT) {
          long_lines = TRUE;
          break;
        }
      }
      if (long_lines)
        break;
    }
  }
  if (fd >= 0)
    close(fd);
  if (!g_task_return_error_if_cancelled(task))
    g_task_return_boolean(task, long_lines);
}

static void scan_done(GObject *source, GAsyncResult *res, gpointer data)
{
  Loaded *l = data;
  finish_load(l, g_task_propagate_boolean(G_TASK(res), NULL));
}

/* A document can be closed while its file is read or written; the root widget keeps it alive. */
static void on_loaded(GObject *source, GAsyncResult *res, gpointer root)
{
  g_autoptr(GtkWidget) hold = root;
  Doc *d = g_object_get_data(G_OBJECT(root), "doc");
  Loaded *l = g_new0(Loaded, 1);
  l->d = d;
  l->root = g_steal_pointer(&hold);
  l->incoming = g_steal_pointer(&d->incoming);
  l->ok = gtk_source_file_loader_load_finish(GTK_SOURCE_FILE_LOADER(source), res, &l->error);
  if (!d->page || !l->ok) {
    finish_load(l, FALSE);
    return;
  }
  GFile *loc = gtk_source_file_get_location(d->file);
  l->path = loc ? g_file_get_path(loc) : NULL;
  if (!l->path) {
    finish_load(l, FALSE);
    return;
  }
  GTask *task = g_task_new(NULL, d->read_cancel, scan_done, l);
  g_task_set_task_data(task, l, NULL);
  g_task_run_in_thread(task, scan_worker);
  g_object_unref(task);
}

static void load(Doc *d, GFile *f)
{
  if (d->loading || d->saving)
    return;
  cancel_search_actions(d);
  d->reloading = gtk_source_file_get_location(d->file) != NULL;
  if (!d->reloading)
    gtk_source_file_set_location(d->file, f);
  g_clear_object(&d->incoming);
  d->incoming = gtk_source_buffer_new(NULL);
  d->loading = TRUE;
  if (current(d->editor) == d)
    update_count(d->editor);
  gtk_text_view_set_editable(GTK_TEXT_VIEW(d->view), FALSE);
  adw_tab_page_set_loading(d->page, TRUE);
  start_file_read(d, on_loaded, g_object_ref(d->root));
  g_autofree char *uri = g_file_get_uri(f);
  gtk_recent_manager_add_item(gtk_recent_manager_get_default(), uri);
  update_title(d);
}

static void on_reload_answer(AdwAlertDialog *a, const char *response, GtkWidget *root)
{
  Doc *d = g_object_get_data(G_OBJECT(root), "doc");
  if (d->page && !strcmp(response, "reload"))
    load(d, gtk_source_file_get_location(d->file));
}

static void on_reload(AdwBanner *b, gpointer data)
{
  Doc *d = data;
  if (!d->page || d->saving || d->loading)
    return;
  /* A lossy document is shown read-only, but can still be reloaded if unmodified. */
  if (!gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)) && modified(d))
    return;
  cancel_search_actions(d);
  if (!modified(d)) {
    load(d, gtk_source_file_get_location(d->file));
    return;
  }
  AdwDialog *dialog = adw_alert_dialog_new("Discard your changes?", "Reloading replaces your edits with the version on disk.");
  AdwAlertDialog *a = ADW_ALERT_DIALOG(dialog);
  adw_alert_dialog_add_responses(a, "cancel", "_Cancel", "reload", "_Reload", NULL);
  adw_alert_dialog_set_response_appearance(a, "reload", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response(a, "cancel");
  adw_alert_dialog_set_close_response(a, "cancel");
  g_signal_connect_object(a, "response", G_CALLBACK(on_reload_answer), d->root, 0);
  adw_dialog_present(dialog, d->editor->window);
}

/* --- Saving -------------------------------------------------------------- */

static void save_as(Doc *d);
static void write_file(Doc *d, GFile *target, GtkSourceFileSaverFlags flags);

static void on_overwrite(AdwAlertDialog *a, const char *response, gpointer data)
{
  Doc *d = data;
  if (!strcmp(response, "overwrite"))
    write_file(d, gtk_source_file_get_location(d->file), GTK_SOURCE_FILE_SAVER_FLAGS_IGNORE_MODIFICATION_TIME);
  else
    d->close_after = d->editor->quitting = FALSE;
}

static void on_saved(GObject *source, GAsyncResult *res, gpointer root)
{
  g_autoptr(GtkWidget) hold = root;
  Doc *d = g_object_get_data(G_OBJECT(root), "doc");
  Editor *ed = d->editor;
  g_autoptr(GError) e = NULL;
  gboolean ok = gtk_source_file_saver_save_finish(GTK_SOURCE_FILE_SAVER(source), res, &e);
  d->saving = FALSE;
  if (!d->page)
    return;
  adw_tab_page_set_loading(d->page, FALSE);
  gtk_text_view_set_editable(GTK_TEXT_VIEW(d->view), TRUE);
  if (g_error_matches(e, GTK_SOURCE_FILE_SAVER_ERROR, GTK_SOURCE_FILE_SAVER_ERROR_EXTERNALLY_MODIFIED)) {
    AdwDialog *a = adw_alert_dialog_new("Overwrite the other changes?", "The file was changed by another program since it was opened. Saving replaces those changes with yours.");
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(a), "cancel", "_Cancel", "overwrite", "_Overwrite", NULL);
    adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(a), "overwrite", ADW_RESPONSE_DESTRUCTIVE);
    adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(a), "cancel");
    g_signal_connect(a, "response", G_CALLBACK(on_overwrite), d);
    adw_dialog_present(a, ed->window);
    return;
  }
  if (!ok) {
    GFile *target = gtk_source_file_saver_get_location(GTK_SOURCE_FILE_SAVER(source));
    d->close_after = ed->quitting = FALSE;
    show_file_error(d, "Cannot save the file", target, e->message);
    return;
  }
  gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), FALSE);
  if (!d->language_chosen)
    guess_language(d);
  watch(d);
  update_title(d);
  gboolean quitting = ed->quitting;
  if (d->close_after)
    adw_tab_view_close_page(ADW_TAB_VIEW(ed->tabs), d->page);
  if (quitting)
    gtk_window_close(GTK_WINDOW(ed->window));
}

static void write_file(Doc *d, GFile *target, GtkSourceFileSaverFlags flags)
{
  if (d->saving || d->loading || !gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)))
    return;
  cancel_search_actions(d);
  d->saving = TRUE;
  /* GtkSourceFileSaver reads the live buffer in chunks, then marks it clean. */
  gtk_text_view_set_editable(GTK_TEXT_VIEW(d->view), FALSE);
  adw_tab_page_set_loading(d->page, TRUE);
  GFile *here = gtk_source_file_get_location(d->file);
  g_autoptr(GtkSourceFileSaver) s = here && g_file_equal(here, target) ? gtk_source_file_saver_new(d->buffer, d->file)
                                                                        : gtk_source_file_saver_new_with_target(d->buffer, d->file, target);
  gtk_source_file_saver_set_flags(s, flags);
  gtk_source_file_saver_save_async(s, G_PRIORITY_DEFAULT, NULL, NULL, NULL, NULL, on_saved, g_object_ref(d->root));
}

static void on_save_target(GObject *source, GAsyncResult *res, gpointer root)
{
  g_autoptr(GtkWidget) hold = root;
  Doc *d = g_object_get_data(G_OBJECT(root), "doc");
  g_autoptr(GFile) f = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), res, NULL);
  if (!d->page)
    return;
  if (f)
    write_file(d, f, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  else
    d->close_after = d->editor->quitting = FALSE;
}

static void save_as(Doc *d)
{
  if (!gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)))
    return;
  cancel_search_actions(d);
  g_autoptr(GtkFileDialog) dlg = gtk_file_dialog_new();
  GFile *f = gtk_source_file_get_location(d->file);
  if (f) {
    gtk_file_dialog_set_initial_file(dlg, f);
  } else {
    g_autofree char *name = g_strconcat(d->untitled, ".txt", NULL);
    const char *docs = g_get_user_special_dir(G_USER_DIRECTORY_DOCUMENTS);
    g_autoptr(GFile) dir = g_file_new_for_path(docs ? docs : g_get_home_dir());
    gtk_file_dialog_set_initial_folder(dlg, dir);
    gtk_file_dialog_set_initial_name(dlg, name);
  }
  gtk_file_dialog_save(dlg, GTK_WINDOW(d->editor->window), NULL, on_save_target, g_object_ref(d->root));
}

static void save(Doc *d)
{
  GFile *f = gtk_source_file_get_location(d->file);
  if (!gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)))
    return;
  if (f)
    write_file(d, f, GTK_SOURCE_FILE_SAVER_FLAGS_NONE);
  else
    save_as(d);
}

/* --- Closing ------------------------------------------------------------- */

static void on_close_answer(AdwAlertDialog *a, const char *response, gpointer data)
{
  Doc *d = data;
  Editor *e = d->editor;
  if (!strcmp(response, "save")) {
    d->close_after = TRUE;
    save(d);
  } else if (!strcmp(response, "discard")) {
    gboolean quitting = e->quitting;
    gtk_text_buffer_set_modified(GTK_TEXT_BUFFER(d->buffer), FALSE);
    adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), d->page);
    if (quitting)
      gtk_window_close(GTK_WINDOW(e->window));
  } else {
    e->quitting = FALSE;
  }
}

/* An accepted close invalidates the UI before cancelling the read, even
 * if the loader/scanner has already arranged to deliver its result. */
static void detach_doc(Doc *d)
{
  d->page = NULL;
  cancel_file_read(d);
  clear_doc_search(d);
  g_clear_object(&d->monitor);
}

static void on_doc_window_destroy(GtkWidget *window, GtkWidget *root)
{
  /* The in-flight callback holds the root, not the editor window. Do not
   * inspect widgets or the editor here, including on forced destruction. */
  Doc *d = g_object_get_data(G_OBJECT(root), "doc");
  if (d)
    detach_doc(d);
}

static void on_doc_window_unrealize(GtkWidget *window, GtkWidget *root)
{
  /* gtk_window_destroy releases the application, then unrealizes the
   * window. A retained window may not emit destroy until later. Merely
   * hiding or unrealizing an application window is not an accepted close. */
  if (!gtk_window_get_application(GTK_WINDOW(window)))
    on_doc_window_destroy(window, root);
}

static gboolean on_close_page(AdwTabView *t, AdwTabPage *p, gpointer data)
{
  Editor *e = data;
  Doc *d = page_doc(p);
  cancel_search_actions(d);
  if (!modified(d) && !d->saving) {
    detach_doc(d);
    adw_tab_view_close_page_finish(t, p, TRUE);
    return GDK_EVENT_STOP;
  }
  adw_tab_view_close_page_finish(t, p, FALSE);
  if (d->saving)
    d->close_after = TRUE;
  if (d->saving || d->loading)
    return GDK_EVENT_STOP;
  g_autofree char *name = doc_name(d);
  adw_tab_view_set_selected_page(t, p);
  g_autofree char *body = g_strdup_printf("If you close “%s” without saving, your changes will be lost.", name);
  AdwDialog *a = adw_alert_dialog_new("Save changes before closing?", body);
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(a), "cancel", "_Cancel", "discard", "_Discard", "save", "_Save", NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(a), "discard", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(a), "save", ADW_RESPONSE_SUGGESTED);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(a), "save");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(a), "cancel");
  g_signal_connect(a, "response", G_CALLBACK(on_close_answer), d);
  adw_dialog_present(a, e->window);
  return GDK_EVENT_STOP;
}

static gboolean on_close_window(GtkWindow *w, gpointer data)
{
  Editor *e = data;
  AdwTabView *t = ADW_TAB_VIEW(e->tabs);
  Doc *selected = current(e);
  if (selected)
    cancel_search_actions(selected);
  for (int i = 0; i < adw_tab_view_get_n_pages(t); i++) {
    AdwTabPage *p = adw_tab_view_get_nth_page(t, i);
    Doc *d = page_doc(p);
    cancel_search_actions(d);
    /* A modified reload must keep its old buffer until the read finishes.
     * A window containing only unmodified reads can close immediately. */
    if (d->loading && modified(d))
      return TRUE;
    if (modified(d) || d->saving) {
      e->quitting = TRUE; /* continues after the answer */
      if (!d->saving)
        adw_tab_view_close_page(t, p);
      return TRUE;
    }
  }
  /* A load may finish after the whole window (including its tabs) is gone. */
  e->quitting = TRUE;
  for (int i = 0; i < adw_tab_view_get_n_pages(t); i++) {
    Doc *d = page_doc(adw_tab_view_get_nth_page(t, i));
    detach_doc(d);
  }
  return FALSE;
}

/* --- Creating documents -------------------------------------------------- */

static void doc_free(gpointer data)
{
  Doc *d = data;
  g_clear_object(&d->monitor);
  cancel_file_read(d);
  g_clear_object(&d->read_cancel);
  clear_doc_search(d);
  g_clear_object(&d->incoming);
  g_signal_handlers_disconnect_by_data(d->buffer, d);
  g_object_unref(d->file);
  g_object_unref(d->buffer);
  g_free(d->untitled);
  g_free(d);
}

static void on_modified(GtkTextBuffer *b, gpointer d) { update_title(d); }
static void on_cursor(GObject *b, GParamSpec *p, gpointer data)
{
  Doc *d = data;
  if (!d->executing_search)
    cancel_search_actions(d); /* the user has moved; do not jump back later */
  if (d->page && current(d->editor) == d)
    update_position(d->editor);
}

static void on_buffer_changed(GtkTextBuffer *buffer, gpointer data)
{
  Doc *d = data;
  if (!d->executing_search)
    cancel_search_actions(d);
}

static void update_count(Editor *e)
{
  Doc *d = current(e);
  const char *text = gtk_editable_get_text(GTK_EDITABLE(e->search));
  int n = d && d->search ? gtk_source_search_context_get_occurrences_count(d->search) : 0;
  gboolean pending = !query_matches_entry(e) || (d && d->loading) || n < 0;
  g_autofree char *s = !*text ? g_strdup("") : pending ? g_strdup("…") : n == 0 ? g_strdup("Not found") : g_strdup_printf("%d found", n);
  gtk_label_set_label(GTK_LABEL(e->count), s);
}
static void schedule_search_action(Doc *d);

static void on_occurrences(GObject *o, GParamSpec *p, Doc *d)
{
  if (d->page && current(d->editor) == d)
    update_count(d->editor);
  schedule_search_action(d);
}

static gboolean start_doc_search(Doc *d, gboolean highlight)
{
  /* GtkSourceView schedules even the initial empty-query tag scan. With
   * no search text, tab changes and buffer loads need no context at all. */
  if (d->loading || !query_matches_entry(d->editor))
    return FALSE;
  if (!gtk_source_search_settings_get_search_text(d->editor->search_settings)) {
    clear_doc_search(d);
    return FALSE;
  }
  if (!d->search) {
    d->search = gtk_source_search_context_new(d->buffer, d->editor->search_settings);
    g_signal_connect(d->search, "notify::occurrences-count", G_CALLBACK(on_occurrences), d);
  }
  gtk_source_search_context_set_highlight(d->search, highlight);
  return TRUE;
}

static void sync_doc_search(Editor *e)
{
  Doc *selected = current(e);
  AdwTabView *tabs = ADW_TAB_VIEW(e->tabs);
  /* Drop hidden contexts before creating the selected context, so there is
   * never more than one listener to a new search query. */
  for (int i = 0; i < adw_tab_view_get_n_pages(tabs); i++) {
    Doc *d = page_doc(adw_tab_view_get_nth_page(tabs, i));
    if (d != selected || !query_matches_entry(e))
      clear_doc_search(d);
  }
  if (selected)
    start_doc_search(selected, gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(e->search_bar)));
}

static void connect_buffer(Doc *d)
{
  Editor *e = d->editor;
  if (current(e) == d) {
    start_doc_search(d, gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(e->search_bar)));
    update_count(e);
  }
  g_signal_connect(d->buffer, "changed", G_CALLBACK(on_buffer_changed), d);
  g_signal_connect(d->buffer, "modified-changed", G_CALLBACK(on_modified), d);
  g_signal_connect(d->buffer, "notify::cursor-position", G_CALLBACK(on_cursor), d);
  g_signal_connect(d->buffer, "notify::has-selection", G_CALLBACK(on_cursor), d);
}

static Doc *doc_new(Editor *e)
{
  static int number;
  Doc *d = g_new0(Doc, 1);
  d->editor = e;
  d->untitled = ++number == 1 ? g_strdup("Untitled") : g_strdup_printf("Untitled %d", number);
  d->file = gtk_source_file_new();
  d->buffer = gtk_source_buffer_new(NULL);
  d->view = gtk_source_view_new_with_buffer(d->buffer);
  gtk_widget_add_css_class(d->view, "editor-text");
  andesite_label(d->view, "Text");
  gtk_text_view_set_monospace(GTK_TEXT_VIEW(d->view), TRUE);
  gtk_text_view_set_left_margin(GTK_TEXT_VIEW(d->view), 8);
  gtk_text_view_set_right_margin(GTK_TEXT_VIEW(d->view), 8);
  gtk_text_view_set_top_margin(GTK_TEXT_VIEW(d->view), 6);
  gtk_text_view_set_bottom_margin(GTK_TEXT_VIEW(d->view), 60);
  gtk_source_view_set_auto_indent(GTK_SOURCE_VIEW(d->view), TRUE);
  gtk_source_view_set_tab_width(GTK_SOURCE_VIEW(d->view), 4);
  gtk_source_view_set_smart_home_end(GTK_SOURCE_VIEW(d->view), GTK_SOURCE_SMART_HOME_END_BEFORE);
  apply_scheme(d);
  apply_prefs(d);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), d->view);
  gtk_widget_set_vexpand(scroll, TRUE);
  d->banner = adw_banner_new("");
  g_signal_connect(d->banner, "button-clicked", G_CALLBACK(on_reload), d);
  d->root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append(GTK_BOX(d->root), d->banner);
  gtk_box_append(GTK_BOX(d->root), scroll);
  g_object_set_data_full(G_OBJECT(d->root), "doc", d, doc_free);
  g_signal_connect_object(e->window, "unrealize", G_CALLBACK(on_doc_window_unrealize), d->root, 0);
  g_signal_connect_object(e->window, "destroy", G_CALLBACK(on_doc_window_destroy), d->root, 0);
  connect_buffer(d);
  d->page = adw_tab_view_append(ADW_TAB_VIEW(e->tabs), d->root);
  adw_tab_view_set_selected_page(ADW_TAB_VIEW(e->tabs), d->page);
  update_title(d);
  gtk_widget_grab_focus(d->view);
  return d;
}

static void open_file(Editor *e, GFile *f)
{
  AdwTabView *t = ADW_TAB_VIEW(e->tabs);
  for (int i = 0; i < adw_tab_view_get_n_pages(t); i++) {
    Doc *d = page_doc(adw_tab_view_get_nth_page(t, i));
    GFile *g = gtk_source_file_get_location(d->file);
    if (g && g_file_equal(f, g)) {
      adw_tab_view_set_selected_page(t, d->page);
      return;
    }
  }
  /* an untouched empty tab is used instead of left behind */
  Doc *d = current(e);
  if (!d || gtk_source_file_get_location(d->file) || modified(d) || gtk_text_buffer_get_char_count(GTK_TEXT_BUFFER(d->buffer)))
    d = doc_new(e);
  load(d, f);
}

/* --- Search -------------------------------------------------------------- */

static void select_match(Doc *d, GtkTextIter *a, GtkTextIter *b)
{
  gtk_text_buffer_select_range(GTK_TEXT_BUFFER(d->buffer), a, b);
  if (d->view)
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(d->view), gtk_text_buffer_get_insert(GTK_TEXT_BUFFER(d->buffer)), 0.15, FALSE, 0, 0);
}

static SearchAction *search_action_new(SearchActionKind kind)
{
  SearchAction *action = g_new0(SearchAction, 1);
  action->kind = kind;
  action->repeats = 1;
  return action;
}

/* A synchronous find on an unscanned buffer can search its entire contents
 * on the GUI thread. Let GtkSourceView's existing idle scanner finish first.
 * Once the count is ready, its iterator search is cheap. One queued action
 * per idle turn preserves ordering without leaving a burst of key presses
 * to starve the UI. */
static gboolean search_ready(Doc *d)
{
  return d->search && !d->loading && query_matches_entry(d->editor) &&
         gtk_source_search_context_get_occurrences_count(d->search) >= 0;
}

static void perform_find(Doc *d, SearchActionKind kind)
{
  GtkTextIter a, b, ma, mb;
  gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(d->buffer), &a, &b);
  gboolean ok = kind == FIND_PREVIOUS
    ? gtk_source_search_context_backward(d->search, &a, &ma, &mb, NULL)
    : gtk_source_search_context_forward(d->search, kind == FIND_FROM_START ? &a : &b, &ma, &mb, NULL);
  if (ok)
    select_match(d, &ma, &mb);
}

static void process_search_action(Doc *d)
{
  if (d->loading || !query_matches_entry(d->editor)) {
    cancel_search_actions(d);
    return;
  }
  if (d->executing_search || !search_ready(d) || g_queue_is_empty(&d->search_actions))
    return;
  SearchAction *action = g_queue_pop_head(&d->search_actions);
  d->executing_search = TRUE;
  perform_find(d, action->kind);
  d->executing_search = FALSE;
  if (--action->repeats)
    g_queue_push_head(&d->search_actions, action);
  else
    g_free(action);
  if (!--d->search_steps)
    d->search_queue_full = FALSE;
  schedule_search_action(d);
}

static gboolean search_action_idle(gpointer data)
{
  Doc *d = data;
  d->search_idle = 0;
  process_search_action(d);
  return G_SOURCE_REMOVE;
}

static void schedule_search_action(Doc *d)
{
  if (!d->executing_search && !d->search_idle && search_ready(d) && !g_queue_is_empty(&d->search_actions))
    d->search_idle = g_idle_add(search_action_idle, d);
}

#define MAX_SEARCH_ACTIONS 128

static void request_search_action(Doc *d, SearchActionKind kind)
{
  if (!d->search || d->loading || !query_matches_entry(d->editor))
    return;
  if (d->search_steps >= MAX_SEARCH_ACTIONS) {
    if (!d->search_queue_full && d->editor->tabs)
      andesite_toast(d->editor->tabs, "The search is still running; try again when the count is ready");
    d->search_queue_full = TRUE;
    return;
  }
  gboolean empty = g_queue_is_empty(&d->search_actions);
  SearchAction *last = g_queue_peek_tail(&d->search_actions);
  /* Compress auto-repeat, but bound the total accepted navigation steps
   * too: an explicit replacement may finish these steps synchronously. */
  if (last && last->kind == kind && kind != FIND_FROM_START)
    last->repeats++;
  else
    g_queue_push_tail(&d->search_actions, search_action_new(kind));
  d->search_steps++;
  if (empty && !d->search_idle)
    process_search_action(d); /* keep a warm, already scanned find immediate */
  else
    schedule_search_action(d);
}

/* Replace is an explicit text mutation. Preserve the old synchronous
 * selection and edit-before-save behavior: finish preceding navigation
 * first (possibly requiring a cold scan), then edit now, never in a timer. */
static guint replace_matches(Doc *d, const char *replacement, gboolean all)
{
  if (!d->search || d->loading || !query_matches_entry(d->editor))
    return 0;
  g_clear_handle_id(&d->search_idle, g_source_remove);
  d->executing_search = TRUE;
  while (!g_queue_is_empty(&d->search_actions)) {
    SearchAction *action = g_queue_pop_head(&d->search_actions);
    for (guint i = 0; i < action->repeats; i++)
      perform_find(d, action->kind);
    g_free(action);
  }
  d->search_steps = 0;
  d->search_queue_full = FALSE;
  guint n;
  if (all)
    n = gtk_source_search_context_replace_all(d->search, replacement, -1, NULL);
  else {
    GtkTextIter a, b;
    gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(d->buffer), &a, &b);
    n = gtk_source_search_context_replace(d->search, &a, &b, replacement, -1, NULL);
  }
  d->executing_search = FALSE;
  if (!all)
    request_search_action(d, FIND_NEXT);
  return n;
}

static void set_search_query(Editor *e, Doc *d, const char *text)
{
  if (d && g_strcmp0(gtk_source_search_settings_get_search_text(e->search_settings), *text ? text : NULL))
    clear_doc_search(d);
  gtk_source_search_settings_set_search_text(e->search_settings, text);
  e->query_pending = FALSE;
}

static void on_search_entry_changed(GtkEditable *entry, gpointer data)
{
  Editor *e = data;
  note_search_entry(e, e->tabs ? current(e) : NULL, gtk_editable_get_text(entry));
  if (e->tabs && e->count)
    update_count(e);
}

/* An explicit Enter/F3/Replace during GtkSearchEntry's debounce applies the
 * text the user sees first. Do not repeat that initial search when the
 * later delayed notification arrives for the already applied query. */
static void apply_entry_query(Editor *e, Doc *d)
{
  const char *text = gtk_editable_get_text(GTK_EDITABLE(e->search));
  gboolean changed = !query_matches_entry(e);
  if (changed)
    set_search_query(e, d, text);
  if (d && (changed || !d->search) &&
      start_doc_search(d, gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(e->search_bar))))
    request_search_action(d, FIND_FROM_START);
  update_count(e);
}

static gboolean prepare_search_action(Editor *e, Doc *d)
{
  apply_entry_query(e, d);
  if (!d)
    return FALSE;
  if (d->loading) {
    andesite_toast(e->tabs, "Wait until the file has finished opening");
    return FALSE;
  }
  return start_doc_search(d, gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(e->search_bar)));
}

static void find(Editor *e, gboolean forward)
{
  Doc *d = current(e);
  if (prepare_search_action(e, d))
    request_search_action(d, forward ? FIND_NEXT : FIND_PREVIOUS);
}

static void on_search_text(GtkSearchEntry *s, gpointer data)
{
  Editor *e = data;
  apply_entry_query(e, current(e));
}

static void on_search_mode(GObject *o, GParamSpec *p, gpointer data)
{
  Editor *e = data;
  gboolean on = gtk_search_bar_get_search_mode(GTK_SEARCH_BAR(e->search_bar));
  Doc *d = current(e);
  if (d) {
    start_doc_search(d, on);
    if (!on)
      gtk_widget_grab_focus(d->view);
  }
}

static void on_search_enter(GtkSearchEntry *s, gpointer e) { find(e, TRUE); }

static void open_search(Editor *e, gboolean replace)
{
  Doc *d = current(e);
  GtkTextIter a, b;
  if (d && gtk_text_buffer_get_selection_bounds(GTK_TEXT_BUFFER(d->buffer), &a, &b) && gtk_text_iter_get_line(&a) == gtk_text_iter_get_line(&b)) {
    g_autofree char *text = gtk_text_buffer_get_text(GTK_TEXT_BUFFER(d->buffer), &a, &b, FALSE);
    gtk_editable_set_text(GTK_EDITABLE(e->search), text);
  }
  gtk_widget_set_visible(e->replace_row, replace);
  gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(e->search_bar), TRUE);
  gtk_widget_grab_focus(e->search);
  gtk_editable_select_region(GTK_EDITABLE(e->search), 0, -1);
}

static void act_replace_one(GSimpleAction *x, GVariant *p, gpointer data)
{
  Editor *e = data;
  Doc *d = current(e);
  if (!d || !prepare_search_action(e, d) || !gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)))
    return;
  replace_matches(d, gtk_editable_get_text(GTK_EDITABLE(e->replace)), FALSE);
}

static void act_replace_all(GSimpleAction *x, GVariant *p, gpointer data)
{
  Editor *e = data;
  Doc *d = current(e);
  if (!d)
    return;
  gboolean ready = prepare_search_action(e, d);
  if (!gtk_text_view_get_editable(GTK_TEXT_VIEW(d->view)))
    return;
  guint n = ready ? replace_matches(d, gtk_editable_get_text(GTK_EDITABLE(e->replace)), TRUE) : 0;
  andesite_toast(e->tabs, n == 1 ? "%u place replaced" : "%u places replaced", n);
}

/* --- Actions ------------------------------------------------------------- */

static void act_new(GSimpleAction *a, GVariant *p, gpointer e) { doc_new(e); }
static void on_open_done(GObject *source, GAsyncResult *res, gpointer data)
{
  g_autoptr(GtkWindow) window = data;
  g_autoptr(GListModel) files = gtk_file_dialog_open_multiple_finish(GTK_FILE_DIALOG(source), res, NULL);
  if (!gtk_window_get_application(window))
    return;
  Editor *e = g_object_get_data(G_OBJECT(window), "editor");
  for (guint i = 0; files && i < g_list_model_get_n_items(files); i++) {
    g_autoptr(GFile) f = g_list_model_get_item(files, i);
    open_file(e, f);
  }
}
static void act_open(GSimpleAction *a, GVariant *p, gpointer data)
{
  Editor *e = data;
  g_autoptr(GtkFileDialog) d = gtk_file_dialog_new();
  Doc *doc = current(e);
  GFile *f = doc ? gtk_source_file_get_location(doc->file) : NULL;
  g_autoptr(GFile) dir = f ? g_file_get_parent(f) : NULL;
  if (dir)
    gtk_file_dialog_set_initial_folder(d, dir);
  gtk_file_dialog_open_multiple(d, GTK_WINDOW(e->window), NULL, on_open_done, g_object_ref(e->window));
}
static void act_save(GSimpleAction *a, GVariant *p, gpointer e) { if (current(e)) save(current(e)); }
static void act_save_as(GSimpleAction *a, GVariant *p, gpointer e) { if (current(e)) save_as(current(e)); }
static void act_close(GSimpleAction *a, GVariant *p, gpointer data)
{
  Editor *e = data;
  Doc *d = current(e);
  if (d)
    adw_tab_view_close_page(ADW_TAB_VIEW(e->tabs), d->page);
}
static void act_find(GSimpleAction *a, GVariant *p, gpointer e) { open_search(e, FALSE); }
static void act_replace(GSimpleAction *a, GVariant *p, gpointer e) { open_search(e, TRUE); }
static void act_find_next(GSimpleAction *a, GVariant *p, gpointer e) { find(e, TRUE); }
static void act_find_previous(GSimpleAction *a, GVariant *p, gpointer e) { find(e, FALSE); }

static void go_to(Doc *d, int line)
{
  GtkTextIter it;
  gtk_text_buffer_get_iter_at_line(GTK_TEXT_BUFFER(d->buffer), &it, MAX(line - 1, 0));
  gtk_text_buffer_place_cursor(GTK_TEXT_BUFFER(d->buffer), &it);
  gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(d->view), gtk_text_buffer_get_insert(GTK_TEXT_BUFFER(d->buffer)), 0.2, FALSE, 0, 0);
  gtk_widget_grab_focus(d->view);
}
static void on_line(AdwAlertDialog *a, const char *response, gpointer data)
{
  Editor *e = data;
  GtkWidget *spin = adw_alert_dialog_get_extra_child(a);
  if (!strcmp(response, "go") && current(e))
    go_to(current(e), gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(spin)));
}
static void act_line(GSimpleAction *a, GVariant *p, gpointer data)
{
  Editor *e = data;
  Doc *d = current(e);
  if (!d)
    return;
  AdwDialog *dlg = adw_alert_dialog_new("Go to Line", NULL);
  GtkWidget *spin = gtk_spin_button_new_with_range(1, gtk_text_buffer_get_line_count(GTK_TEXT_BUFFER(d->buffer)), 1);
  gtk_spin_button_set_activates_default(GTK_SPIN_BUTTON(spin), TRUE);
  adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dlg), spin);
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dlg), "cancel", "_Cancel", "go", "_Go", NULL);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dlg), "go");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dlg), "cancel");
  g_signal_connect(dlg, "response", G_CALLBACK(on_line), e);
  adw_dialog_set_focus(dlg, spin);
  adw_dialog_present(dlg, e->window);
}

static void toggle_pref(GSimpleAction *a, GVariant *v, gpointer data)
{
  Editor *e = data;
  const char *name = g_action_get_name(G_ACTION(a));
  pref_set(name, g_variant_get_boolean(v));
  g_simple_action_set_state(a, v);
  for (int i = 0; i < adw_tab_view_get_n_pages(ADW_TAB_VIEW(e->tabs)); i++)
    apply_prefs(page_doc(adw_tab_view_get_nth_page(ADW_TAB_VIEW(e->tabs), i)));
}

static void act_language(GSimpleAction *a, GVariant *p, gpointer e)
{
  Doc *d = current(e);
  const char *id = g_variant_get_string(p, NULL);
  if (!d)
    return;
  d->language_chosen = TRUE;
  gtk_source_buffer_set_language(d->buffer, *id ? gtk_source_language_manager_get_language(gtk_source_language_manager_get_default(), id) : NULL);
  update_title(d);
}

static GMenuModel *language_menu(void)
{
  GMenu *m = g_menu_new();
  GtkSourceLanguageManager *lm = gtk_source_language_manager_get_default();
  const char *const *ids = gtk_source_language_manager_get_language_ids(lm);
  g_autoptr(GTree) sections = g_tree_new((GCompareFunc)strcmp);
  g_menu_append(m, "Plain Text", "win.language::");
  for (int i = 0; ids && ids[i]; i++) {
    GtkSourceLanguage *l = gtk_source_language_manager_get_language(lm, ids[i]);
    if (gtk_source_language_get_hidden(l))
      continue;
    const char *section = gtk_source_language_get_section(l);
    GMenu *s = g_tree_lookup(sections, section);
    if (!s)
      g_tree_insert(sections, (gpointer)section, s = g_menu_new());
    g_autofree char *action = g_strconcat("win.language::", ids[i], NULL);
    g_menu_append(s, gtk_source_language_get_name(l), action);
  }
  for (GTreeNode *n = g_tree_node_first(sections); n; n = g_tree_node_next(n)) {
    /* GtkPopoverMenu creates widgets for every linked item, even in a page
     * that has never been visited. Link just the category until it opens. */
    g_autoptr(GMenu) page = g_menu_new();
    g_object_set_data_full(G_OBJECT(page), "language-rows", g_tree_node_value(n), g_object_unref);
    g_menu_append_submenu(m, g_tree_node_key(n), G_MENU_MODEL(page));
  }
  return G_MENU_MODEL(m);
}

static void on_language_page(GtkPopoverMenu *popover, GParamSpec *pspec, gpointer data)
{
  g_autofree char *visible = NULL;
  g_object_get(popover, "visible-submenu", &visible, NULL);
  GMenuModel *menu = gtk_popover_menu_get_menu_model(popover);
  if (!menu || !visible)
    return;
  for (int i = 0; i < g_menu_model_get_n_items(menu); i++) {
    g_autofree char *name = NULL;
    if (!g_menu_model_get_item_attribute(menu, i, G_MENU_ATTRIBUTE_LABEL, "s", &name) || !g_str_equal(name, visible))
      continue;
    g_autoptr(GMenuModel) page = g_menu_model_get_item_link(menu, i, G_MENU_LINK_SUBMENU);
    if (!page)
      continue; /* A custom category can share the Plain Text action's label. */
    /* Transfer the already ordered rows in one update; revisiting adds no rows. */
    g_autoptr(GMenuModel) rows = g_object_steal_data(G_OBJECT(page), "language-rows");
    if (rows)
      g_menu_append_section(G_MENU(page), NULL, rows);
    return;
  }
}

/* Language metadata and the popover are only needed if it is opened.
 * In particular, starting an untitled plain-text document should not read
 * all the language descriptions or create their menu widgets. */
static void create_language_popup(GtkMenuButton *button, gpointer data)
{
  if (!gtk_menu_button_get_menu_model(button)) {
    g_autoptr(GMenuModel) languages = language_menu();
    gtk_menu_button_set_menu_model(button, languages);
    GtkPopover *popover = gtk_menu_button_get_popover(button);
    g_signal_connect(popover, "notify::visible-submenu", G_CALLBACK(on_language_page), NULL);
  }
}

static void on_switched(GObject *o, GParamSpec *p, gpointer data)
{
  Editor *e = data;
  Doc *d = current(e);
  sync_doc_search(e);
  if (d) {
    update_title(d);
    update_count(e);
  } else if (!e->quitting) {
    gtk_window_close(GTK_WINDOW(e->window));
  }
}

static void on_dark(GObject *o, GParamSpec *p, gpointer data)
{
  Editor *e = data;
  for (int i = 0; i < adw_tab_view_get_n_pages(ADW_TAB_VIEW(e->tabs)); i++)
    apply_scheme(page_doc(adw_tab_view_get_nth_page(ADW_TAB_VIEW(e->tabs), i)));
}

static gboolean on_drop(GtkDropTarget *t, const GValue *value, double x, double y, gpointer data)
{
  g_autoptr(GSList) files = gdk_file_list_get_files(g_value_get_boxed(value));
  for (GSList *l = files; l; l = l->next)
    open_file(data, l->data);
  return files != NULL;
}

static void editor_free(gpointer data)
{
  Editor *e = data;
  g_object_unref(e->search_settings);
  g_free(e);
}

static void on_destroy(GtkWidget *w, gpointer e) { g_signal_handlers_disconnect_by_data(adw_style_manager_get_default(), e); }

static GtkWidget *button(const char *icon, const char *tip, const char *action)
{
  GtkWidget *b = gtk_button_new_from_icon_name(icon);
  gtk_widget_set_tooltip_text(b, tip);
  gtk_actionable_set_action_name(GTK_ACTIONABLE(b), action);
  return b;
}

static Editor *editor_new(GtkApplication *app)
{
  static const GActionEntry actions[] = {
    { "new", act_new }, { "open", act_open }, { "save", act_save }, { "save-as", act_save_as }, { "close", act_close },
    { "find", act_find }, { "replace", act_replace }, { "find-next", act_find_next }, { "find-previous", act_find_previous },
    { "replace-one", act_replace_one }, { "replace-all", act_replace_all }, { "line", act_line }, { "language", act_language, "s" },
  };
  static const struct { const char *name; gboolean on; } toggles[] = {
    { "line-numbers", TRUE }, { "current-line", TRUE }, { "wrap", TRUE }, { "spaces", FALSE },
  };
  Editor *e = g_new0(Editor, 1);
  e->window = adw_application_window_new(app);
  g_object_set_data_full(G_OBJECT(e->window), "editor", e, editor_free);
  gtk_window_set_icon_name(GTK_WINDOW(e->window), "org.andesite.TextEditor");
  gtk_window_set_default_size(GTK_WINDOW(e->window), 860, 640);
  gtk_widget_set_size_request(e->window, 360, 300);
  g_action_map_add_action_entries(G_ACTION_MAP(e->window), actions, G_N_ELEMENTS(actions), e);
  for (guint i = 0; i < G_N_ELEMENTS(toggles); i++) {
    g_autoptr(GSimpleAction) a = g_simple_action_new_stateful(toggles[i].name, NULL, g_variant_new_boolean(pref(toggles[i].name, toggles[i].on)));
    g_signal_connect(a, "change-state", G_CALLBACK(toggle_pref), e);
    g_action_map_add_action(G_ACTION_MAP(e->window), G_ACTION(a));
  }
  e->search_settings = gtk_source_search_settings_new();
  gtk_source_search_settings_set_wrap_around(e->search_settings, TRUE);

  GtkWidget *header = adw_header_bar_new(), *view = adw_toolbar_view_new();
  e->title = adw_window_title_new("Text Editor", NULL);
  adw_header_bar_set_title_widget(ADW_HEADER_BAR(header), e->title);
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), button("document-open-symbolic", "Open (Ctrl+O)", "win.open"));
  adw_header_bar_pack_start(ADW_HEADER_BAR(header), button("tab-new-symbolic", "New (Ctrl+N)", "win.new"));
  g_autoptr(GMenu) menu = g_menu_new();
  GMenu *s1 = g_menu_new(), *s2 = g_menu_new(), *s3 = g_menu_new();
  g_menu_append(s1, "Save _As…", "win.save-as");
  g_menu_append(s2, "_Find…", "win.find");
  g_menu_append(s2, "_Replace…", "win.replace");
  g_menu_append(s2, "_Go to Line…", "win.line");
  g_menu_append(s3, "Line _Numbers", "win.line-numbers");
  g_menu_append(s3, "_Wrap Long Lines", "win.wrap");
  g_menu_append(s3, "Highlight _Current Line", "win.current-line");
  g_menu_append(s3, "Tab Key Inserts _Spaces", "win.spaces");
  GMenu *all[] = { s1, s2, s3 };
  for (int i = 0; i < 3; i++) {
    g_menu_append_section(menu, NULL, G_MENU_MODEL(all[i]));
    g_object_unref(all[i]);
  }
  GtkWidget *mb = gtk_menu_button_new();
  gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(mb), "open-menu-symbolic");
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(mb), G_MENU_MODEL(menu));
  gtk_menu_button_set_primary(GTK_MENU_BUTTON(mb), TRUE);
  gtk_widget_set_tooltip_text(mb, "Menu");
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), mb);
  GtkWidget *save_button = button("document-save-symbolic", "Save (Ctrl+S)", "win.save");
  adw_header_bar_pack_end(ADW_HEADER_BAR(header), save_button);

  e->search = gtk_search_entry_new();
  andesite_label(e->search, "Find");
  gtk_widget_set_size_request(e->search, 300, -1);
  g_signal_connect(e->search, "changed", G_CALLBACK(on_search_entry_changed), e);
  g_signal_connect(e->search, "search-changed", G_CALLBACK(on_search_text), e);
  g_signal_connect(e->search, "activate", G_CALLBACK(on_search_enter), e);
  e->count = gtk_label_new("");
  gtk_label_set_width_chars(GTK_LABEL(e->count), 11);
  gtk_widget_add_css_class(e->count, "dim-label");
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *rows = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_box_append(GTK_BOX(row), e->search);
  gtk_box_append(GTK_BOX(row), button("go-up-symbolic", "Previous", "win.find-previous"));
  gtk_box_append(GTK_BOX(row), button("go-down-symbolic", "Next", "win.find-next"));
  gtk_box_append(GTK_BOX(row), e->count);
  e->replace = gtk_entry_new();
  gtk_widget_set_size_request(e->replace, 300, -1);
  gtk_entry_set_placeholder_text(GTK_ENTRY(e->replace), "Replace with");
  andesite_label(e->replace, "Replace with");
  e->replace_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  GtkWidget *one = gtk_button_new_with_mnemonic("_Replace"), *every = gtk_button_new_with_mnemonic("Replace _All");
  gtk_actionable_set_action_name(GTK_ACTIONABLE(one), "win.replace-one");
  gtk_actionable_set_action_name(GTK_ACTIONABLE(every), "win.replace-all");
  gtk_box_append(GTK_BOX(e->replace_row), e->replace);
  gtk_box_append(GTK_BOX(e->replace_row), one);
  gtk_box_append(GTK_BOX(e->replace_row), every);
  gtk_box_append(GTK_BOX(rows), row);
  gtk_box_append(GTK_BOX(rows), e->replace_row);
  e->search_bar = gtk_search_bar_new();
  gtk_search_bar_set_child(GTK_SEARCH_BAR(e->search_bar), rows);
  gtk_search_bar_connect_entry(GTK_SEARCH_BAR(e->search_bar), GTK_EDITABLE(e->search));
  g_signal_connect(e->search_bar, "notify::search-mode-enabled", G_CALLBACK(on_search_mode), e);

  e->tabs = GTK_WIDGET(adw_tab_view_new());
  AdwTabBar *bar = adw_tab_bar_new();
  adw_tab_bar_set_view(bar, ADW_TAB_VIEW(e->tabs));
  g_signal_connect(e->tabs, "close-page", G_CALLBACK(on_close_page), e);
  g_signal_connect(e->tabs, "notify::selected-page", G_CALLBACK(on_switched), e);

  GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  e->status = gtk_label_new("");
  gtk_label_set_xalign(GTK_LABEL(e->status), 0);
  gtk_widget_set_hexpand(e->status, TRUE);
  gtk_widget_add_css_class(e->status, "caption");
  gtk_widget_add_css_class(e->status, "dim-label");
  gtk_widget_add_css_class(e->status, "numeric");
  gtk_widget_set_margin_start(e->status, 12);
  e->language = gtk_menu_button_new();
  gtk_menu_button_set_create_popup_func(GTK_MENU_BUTTON(e->language), create_language_popup, NULL, NULL);
  gtk_menu_button_set_direction(GTK_MENU_BUTTON(e->language), GTK_ARROW_UP);
  gtk_widget_add_css_class(e->language, "flat");
  gtk_widget_add_css_class(e->language, "caption");
  gtk_widget_set_tooltip_text(e->language, "Kind of text, for the colors");
  gtk_box_append(GTK_BOX(bottom), e->status);
  gtk_box_append(GTK_BOX(bottom), e->language);

  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), header);
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), GTK_WIDGET(bar));
  adw_toolbar_view_add_top_bar(ADW_TOOLBAR_VIEW(view), e->search_bar);
  adw_toolbar_view_add_bottom_bar(ADW_TOOLBAR_VIEW(view), bottom);
  adw_toolbar_view_set_content(ADW_TOOLBAR_VIEW(view), e->tabs);
  e->overlay = adw_toast_overlay_new();
  adw_toast_overlay_set_child(ADW_TOAST_OVERLAY(e->overlay), view);
  adw_application_window_set_content(ADW_APPLICATION_WINDOW(e->window), e->overlay);

  GtkDropTarget *drop = gtk_drop_target_new(GDK_TYPE_FILE_LIST, GDK_ACTION_COPY);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(drop), GTK_PHASE_CAPTURE);
  g_signal_connect(drop, "drop", G_CALLBACK(on_drop), e);
  gtk_widget_add_controller(view, GTK_EVENT_CONTROLLER(drop));
  g_signal_connect(adw_style_manager_get_default(), "notify::dark", G_CALLBACK(on_dark), e);
  g_signal_connect(e->window, "close-request", G_CALLBACK(on_close_window), e);
  g_signal_connect(e->window, "destroy", G_CALLBACK(on_destroy), e);
  return e;
}

static Editor *active(GApplication *app)
{
  GtkWindow *w = gtk_application_get_active_window(GTK_APPLICATION(app));
  Editor *e = w ? g_object_get_data(G_OBJECT(w), "editor") : NULL;
  return e ? e : editor_new(GTK_APPLICATION(app));
}

static void on_activate(GApplication *app, gpointer data)
{
  Editor *e = active(app);
  if (!current(e))
    doc_new(e);
  gtk_window_present(GTK_WINDOW(e->window));
}

static void on_open(GApplication *app, GFile **files, int n, const char *hint, gpointer data)
{
  Editor *e = active(app);
  for (int i = 0; i < n; i++)
    open_file(e, files[i]);
  gtk_window_present(GTK_WINDOW(e->window));
}

static void on_startup(GApplication *app, gpointer data)
{
  gtk_source_init();
  /* the colour schemes bring a background of their own, which would not match the window */
  g_autoptr(GtkCssProvider) p = gtk_css_provider_new();
  gtk_css_provider_load_from_string(p, "textview.editor-text, textview.editor-text text, textview.editor-text gutter { background-color: @view_bg_color; }");
  gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(p), GTK_STYLE_PROVIDER_PRIORITY_USER);
}

int main(int argc, char **argv)
{
  static const struct { const char *action, *keys[3]; } accels[] = {
    { "win.new", { "<Ctrl>n", "<Ctrl>t" } }, { "win.open", { "<Ctrl>o" } }, { "win.save", { "<Ctrl>s" } }, { "win.save-as", { "<Ctrl><Shift>s" } },
    { "win.close", { "<Ctrl>w" } }, { "win.find", { "<Ctrl>f" } }, { "win.replace", { "<Ctrl>h" } }, { "win.find-next", { "<Ctrl>g", "F3" } },
    { "win.find-previous", { "<Ctrl><Shift>g", "<Shift>F3" } }, { "win.line", { "<Ctrl>l" } }, { "window.close", { "<Ctrl>q" } },
  };
  andesite_early_init();
  g_autoptr(AdwApplication) app = andesite_application_new("org.andesite.TextEditor", G_APPLICATION_HANDLES_OPEN);
  for (guint i = 0; i < G_N_ELEMENTS(accels); i++)
    gtk_application_set_accels_for_action(GTK_APPLICATION(app), accels[i].action, accels[i].keys);
  g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
  g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
  g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
  return g_application_run(G_APPLICATION(app), argc, argv);
}
