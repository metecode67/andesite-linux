#include "jobs.h"
#include "andesite.h"
#include <glib/gstdio.h>
#include <string.h>

struct _FilesJob {
  GObject parent_instance;
  char *title;
  FileOp *op;
  GCancellable *cancellable;
  GtkWidget *parent;      /* weak */
  gboolean use_active_window; /* only for requests started without a parent */
  FilesJobDone done;
  gpointer done_data;
  gboolean undoable;
  guint show_id;
  gboolean shown;
  gint64 started;
  guint64 last_bytes;
  gint64 last_time;
  double speed;
};
G_DEFINE_FINAL_TYPE(FilesJob, files_job, G_TYPE_OBJECT)

static GListStore *jobs;

/* --- Undo stack ---------------------------------------------------------- */

typedef struct {
  OpKind kind;          /* what was done */
  gboolean created;     /* an empty new item */
  GPtrArray *results;
} Undo;
static GPtrArray *undo_stack;

static void undo_free(Undo *u)
{
  g_ptr_array_unref(u->results);
  g_free(u);
}

static void result_free(gpointer p)
{
  OpResult *r = p;
  g_free(r->from);
  g_free(r->to);
  g_free(r);
}

static void undo_push(OpKind kind, gboolean created, GPtrArray *results)
{
  if (!results->len)
    return;
  if (!undo_stack)
    undo_stack = g_ptr_array_new_with_free_func((GDestroyNotify)undo_free);
  Undo *u = g_new0(Undo, 1);
  u->kind = kind;
  u->created = created;
  u->results = g_ptr_array_new_with_free_func(result_free);
  for (guint i = 0; i < results->len; i++) {
    OpResult *r = results->pdata[i], *copy = g_new0(OpResult, 1);
    copy->from = g_strdup(r->from);
    copy->to = g_strdup(r->to);
    g_ptr_array_add(u->results, copy);
  }
  g_ptr_array_add(undo_stack, u);
  if (undo_stack->len > 50)
    g_ptr_array_remove_index(undo_stack, 0);
}

static void push_one(OpKind kind, gboolean created, const char *from, const char *to)
{
  OpResult r = { (char *)from, (char *)to };
  g_autoptr(GPtrArray) a = g_ptr_array_new();
  g_ptr_array_add(a, &r);
  undo_push(kind, created, a);
}

void files_undo_push_rename(const char *from, const char *to) { push_one(OP_MOVE, FALSE, from, to); }
void files_undo_push_created(const char *path) { push_one(OP_COPY, TRUE, path, path); }
gboolean files_undo_available(void) { return undo_stack && undo_stack->len; }

/* --- Job object ---------------------------------------------------------- */

static void files_job_finalize(GObject *o)
{
  FilesJob *j = FILES_JOB(o);
  g_clear_handle_id(&j->show_id, g_source_remove);
  g_clear_weak_pointer(&j->parent);
  file_op_free(j->op);
  g_clear_object(&j->cancellable);
  g_free(j->title);
  G_OBJECT_CLASS(files_job_parent_class)->finalize(o);
}
static void files_job_class_init(FilesJobClass *c) { G_OBJECT_CLASS(c)->finalize = files_job_finalize; }
static void files_job_init(FilesJob *j) { j->started = j->last_time = g_get_monotonic_time(); }

GListModel *files_jobs(void)
{
  if (!jobs)
    jobs = g_list_store_new(FILES_TYPE_JOB);
  return G_LIST_MODEL(jobs);
}

const char *files_job_title(FilesJob *j) { return j->title; }
void files_job_cancel(FilesJob *j) { g_cancellable_cancel(j->cancellable); }

double files_job_fraction(FilesJob *j)
{
  if (!j->op)
    return -1;
  OpProgress p;
  file_op_get_progress(j->op, &p);
  if (p.bytes_total)
    return CLAMP((double)p.bytes_done / p.bytes_total, 0, 1);
  return p.items_total ? CLAMP((double)p.items_done / p.items_total, 0, 1) : -1;
}

char *files_job_detail(FilesJob *j)
{
  if (g_cancellable_is_cancelled(j->cancellable))
    return g_strdup("Cancelling…");
  if (!j->op)
    return g_strdup("");
  OpProgress p;
  file_op_get_progress(j->op, &p);
  if (!p.items_total)
    return g_strdup("Preparing…");
  if (!p.bytes_total)
    return g_strdup_printf("%" G_GUINT64_FORMAT " of %" G_GUINT64_FORMAT " items", p.items_done, p.items_total);
  gint64 now = g_get_monotonic_time();
  if (now - j->last_time > 400000) {
    double v = p.bytes_done > j->last_bytes ? (p.bytes_done - j->last_bytes) / ((now - j->last_time) / 1e6) : 0;
    j->speed = j->speed ? j->speed * 0.7 + v * 0.3 : v;
    j->last_time = now;
    j->last_bytes = p.bytes_done;
  }
  g_autofree char *done = g_format_size(p.bytes_done), *total = g_format_size(p.bytes_total);
  if (j->speed < 1 || now - j->started < 2 * G_USEC_PER_SEC)
    return g_strdup_printf("%s of %s", done, total);
  g_autofree char *rate = g_format_size((guint64)j->speed);
  g_autofree char *left = andesite_format_duration((gint64)((p.bytes_total - MIN(p.bytes_done, p.bytes_total)) / j->speed) + 1);
  return g_strdup_printf("%s of %s, %s/s, %s left", done, total, rate, left);
}

static gboolean show_job(gpointer data)
{
  FilesJob *j = data;
  j->show_id = 0;
  j->shown = TRUE;
  files_jobs();
  g_list_store_append(jobs, j);
  return G_SOURCE_REMOVE;
}

static void hide_job(FilesJob *j)
{
  guint pos;
  g_clear_handle_id(&j->show_id, g_source_remove);
  if (j->shown && g_list_store_find(jobs, j, &pos))
    g_list_store_remove(jobs, pos);
  j->shown = FALSE;
}

FilesJob *files_job_begin(const char *title, GCancellable *cancellable)
{
  FilesJob *j = g_object_new(FILES_TYPE_JOB, NULL);
  j->title = g_strdup(title);
  j->cancellable = g_object_ref(cancellable);
  j->show_id = g_timeout_add(400, show_job, j);
  if (g_application_get_default())
    g_application_hold(g_application_get_default());
  return j;
}

void files_job_end(FilesJob *j)
{
  hide_job(j);
  if (g_application_get_default())
    g_application_release(g_application_get_default());
  g_object_unref(j);
}

/* --- Questions from the worker ------------------------------------------- */

typedef struct {
  gint refs;
  FilesJob *job;
  GMutex lock;
  GCond cond;
  gboolean answered;
  /* question */
  gboolean is_conflict;
  char *source, *target, *message;
  gboolean both_dirs, can_replace;
  /* answer */
  char *response;
  gboolean all;
  /* widgets, main thread only */
  GtkWidget *check;
  AdwDialog *dialog;
  GtkWidget *parent;
  gulong parent_destroy_id;
  GtkApplication *app;    /* held while watching the true toplevel */
  GtkWindow *owner;
  gulong owner_removed_id;
} Question;

static Question *question_ref(Question *q)
{
  g_atomic_int_inc(&q->refs);
  return q;
}

static void question_unref(Question *q)
{
  if (!g_atomic_int_dec_and_test(&q->refs))
    return;
  g_mutex_clear(&q->lock);
  g_cond_clear(&q->cond);
  g_clear_object(&q->job);
  g_free(q->response);
  g_free(q);
}

static void question_destroy_notify(gpointer data) { question_unref(data); }
static void question_closure_unref(gpointer data, GClosure *closure) { question_unref(data); }

static Question *question_new(FilesJob *job, gboolean is_conflict)
{
  Question *q = g_new0(Question, 1);
  q->refs = 1;
  q->job = g_object_ref(job);
  q->is_conflict = is_conflict;
  g_mutex_init(&q->lock);
  g_cond_init(&q->cond);
  return q;
}

static void question_answer(Question *q, const char *response, gboolean read_check)
{
  g_mutex_lock(&q->lock);
  if (!q->answered) {
    g_free(q->response);
    q->response = g_strdup(response);
    q->all = read_check && q->check && gtk_check_button_get_active(GTK_CHECK_BUTTON(q->check));
    q->answered = TRUE;
    g_cond_signal(&q->cond);
  }
  g_mutex_unlock(&q->lock);
}

static void question_cancel(Question *q) { question_answer(q, "cancel", FALSE); }

static void on_answer(AdwDialog *d, const char *response, gpointer data)
{
  question_answer(data, response, TRUE);
}

static char *describe(const char *path)
{
  GStatBuf st;
  if (g_lstat(path, &st))
    return g_strdup("");
  g_autoptr(GDateTime) t = g_date_time_new_from_unix_local(st.st_mtime);
  g_autofree char *when = g_date_time_format(t, "%x %H:%M");
  if (S_ISDIR(st.st_mode))
    return g_strdup_printf("Folder, changed %s", when);
  g_autofree char *size = g_format_size(st.st_size);
  return g_strdup_printf("%s, changed %s", size, when);
}

static void clear_parent_handlers(Question *q)
{
  if (q->parent && q->parent_destroy_id) {
    GtkWidget *parent = q->parent;
    gulong id = q->parent_destroy_id;
    q->parent = NULL;
    q->parent_destroy_id = 0;
    g_signal_handler_disconnect(parent, id);
  } else {
    q->parent = NULL;
    q->parent_destroy_id = 0;
  }
  if (q->owner_removed_id) {
    gulong id = q->owner_removed_id;
    q->owner_removed_id = 0;
    q->owner = NULL;
    g_signal_handler_disconnect(q->app, id);
    g_clear_object(&q->app);
  }
}

static void on_dialog_closed(AdwDialog *dialog, gpointer data)
{
  Question *q = data;
  if (q->dialog != dialog)
    return;
  q->dialog = NULL;
  clear_parent_handlers(q);
  /* AdwAlertDialog closes before it emits the chosen button response. An
   * ordinary close emits the configured cancel response. Do not preempt either. */
}

static void on_dialog_destroy(GtkWidget *widget, gpointer data)
{
  Question *q = data;
  AdwDialog *dialog = (AdwDialog *)widget;
  if (q->dialog == dialog) {
    q->dialog = NULL;
    clear_parent_handlers(q);
  }
  question_cancel(q);
}

static void cancel_owner_question(Question *q)
{
  clear_parent_handlers(q);
  question_cancel(q);
  if (q->dialog) {
    AdwDialog *dialog = q->dialog;
    q->dialog = NULL;
    adw_dialog_force_close(dialog);
  }
}

static void on_parent_destroy(GtkWidget *parent, gpointer data)
{
  Question *q = data;
  q->parent = NULL;
  q->parent_destroy_id = 0;
  cancel_owner_question(q);
}

static void on_owner_removed(GtkApplication *app, GtkWindow *window, gpointer data)
{
  Question *q = data;
  if (q->owner == window)
    cancel_owner_question(q);
}

static GtkWindow *registered_owner(GtkApplication *app, GtkWidget *parent)
{
  GtkRoot *root = parent ? gtk_widget_get_root(parent) : NULL;
  /* A destroyed window can still be referenced (and still be a GtkRoot). */
  return GTK_IS_WINDOW(root) && app && g_list_find(gtk_application_get_windows(app), root) ? GTK_WINDOW(root) : NULL;
}

static gboolean pose(gpointer data)
{
  Question *q = data;
  g_mutex_lock(&q->lock);
  gboolean answered = q->answered;
  g_mutex_unlock(&q->lock);
  if (answered || g_cancellable_is_cancelled(q->job->cancellable)) {
    question_cancel(q);
    return G_SOURCE_REMOVE;
  }
  g_autofree char *name = g_filename_display_basename(q->is_conflict ? q->target : q->source);
  AdwDialog *dialog;
  GtkApplication *app = GTK_APPLICATION(g_application_get_default());
  GtkWidget *parent = q->job->parent;
  if (!parent && q->job->use_active_window && app)
    parent = GTK_WIDGET(gtk_application_get_active_window(app));
  GtkWindow *owner = registered_owner(app, parent);
  if (!owner) { /* never divert a closed parent's question to an unrelated window */
    question_cancel(q);
    return G_SOURCE_REMOVE;
  }
  if (q->is_conflict) {
    g_autofree char *a = describe(q->target), *b = describe(q->source);
    g_autofree char *body = NULL;
    if (q->both_dirs)
      body = g_strdup("A folder with this name exists here. Merging keeps everything in it and asks again for files that exist in both.");
    else
      body = g_strdup_printf("%s\n\nHere now: %s\nNew: %s", q->can_replace ? "Replacing overwrites its contents." : "The two cannot replace each other.", a, b);
    dialog = adw_alert_dialog_new(NULL, body);
    adw_alert_dialog_format_heading(ADW_ALERT_DIALOG(dialog), "“%s” already exists", name);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", "_Cancel", "skip", "_Skip", "both", "_Keep Both", NULL);
    if (q->can_replace) {
      adw_alert_dialog_add_response(ADW_ALERT_DIALOG(dialog), "replace", q->both_dirs ? "_Merge" : "_Replace");
      adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(dialog), "replace",
        q->both_dirs ? ADW_RESPONSE_SUGGESTED : ADW_RESPONSE_DESTRUCTIVE);
    }
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "both");
  } else {
    dialog = adw_alert_dialog_new("Something went wrong", q->message);
    adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(dialog), "cancel", "_Cancel", "skip", "_Skip", "retry", "_Try Again", NULL);
    adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(dialog), "retry");
  }
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(dialog), "cancel");
  OpProgress p = { 0 };
  file_op_get_progress(q->job->op, &p);
  if (file_op_get_count(q->job->op) > 1 || p.items_total > 1) {
    q->check = gtk_check_button_new_with_mnemonic("_Do this for everything else too");
    gtk_widget_set_halign(q->check, GTK_ALIGN_CENTER);
    adw_alert_dialog_set_extra_child(ADW_ALERT_DIALOG(dialog), q->check);
  }
  q->dialog = dialog;
  q->parent = parent;
  q->app = g_object_ref(app);
  q->owner = owner;
  q->owner_removed_id = g_signal_connect_data(app, "window-removed", G_CALLBACK(on_owner_removed),
    question_ref(q), question_closure_unref, 0);
  q->parent_destroy_id = g_signal_connect_data(parent, "destroy", G_CALLBACK(on_parent_destroy),
    question_ref(q), question_closure_unref, 0);
  g_signal_connect_data(dialog, "response", G_CALLBACK(on_answer), question_ref(q), question_closure_unref, 0);
  g_signal_connect_data(dialog, "closed", G_CALLBACK(on_dialog_closed), question_ref(q), question_closure_unref, 0);
  g_signal_connect_data(dialog, "destroy", G_CALLBACK(on_dialog_destroy), question_ref(q), question_closure_unref, 0);
  adw_dialog_present(dialog, parent);
  return G_SOURCE_REMOVE;
}

static gboolean close_cancelled_question(gpointer data)
{
  Question *q = data;
  if (q->dialog) {
    AdwDialog *dialog = q->dialog;
    adw_dialog_force_close(dialog);
  }
  question_cancel(q);
  return G_SOURCE_REMOVE;
}

static void on_question_cancelled(GCancellable *cancellable, gpointer data)
{
  Question *q = data;
  g_main_context_invoke_full(NULL, G_PRIORITY_DEFAULT, close_cancelled_question,
    question_ref(q), question_destroy_notify);
}

static void ask(Question *q)
{
  gulong cancel_handler = g_signal_connect_data(q->job->cancellable, "cancelled", G_CALLBACK(on_question_cancelled),
    question_ref(q), question_closure_unref, 0);
  g_main_context_invoke_full(NULL, G_PRIORITY_DEFAULT, pose, question_ref(q), question_destroy_notify);
  if (g_cancellable_is_cancelled(q->job->cancellable))
    g_main_context_invoke_full(NULL, G_PRIORITY_DEFAULT, close_cancelled_question,
      question_ref(q), question_destroy_notify);
  g_mutex_lock(&q->lock);
  while (!q->answered)
    g_cond_wait(&q->cond, &q->lock);
  g_mutex_unlock(&q->lock);
  g_signal_handler_disconnect(q->job->cancellable, cancel_handler);
}

static ConflictAnswer on_conflict(FileOp *op, const char *source, const char *target, gboolean both_dirs,
                                  gboolean can_replace, gboolean *all, gpointer data)
{
  Question *q = question_new(data, TRUE);
  q->source = (char *)source;
  q->target = (char *)target;
  q->both_dirs = both_dirs;
  q->can_replace = can_replace;
  ask(q);
  g_autofree char *r = g_steal_pointer(&q->response);
  *all = q->all;
  ConflictAnswer answer = !strcmp(r, "replace") ? CONFLICT_REPLACE : !strcmp(r, "both") ? CONFLICT_KEEP_BOTH
                        : !strcmp(r, "skip") ? CONFLICT_SKIP : CONFLICT_CANCEL;
  question_unref(q);
  return answer;
}

static TroubleAnswer on_trouble(FileOp *op, const char *path, const GError *error, gboolean *all, gpointer data)
{
  Question *q = question_new(data, FALSE);
  q->source = (char *)path;
  q->message = error->message;
  ask(q);
  g_autofree char *r = g_steal_pointer(&q->response);
  *all = q->all;
  TroubleAnswer answer = !strcmp(r, "retry") ? TROUBLE_RETRY : !strcmp(r, "skip") ? TROUBLE_SKIP : TROUBLE_CANCEL;
  /* The operation keeps the original I/O error when a retry is declined.
   * Do not ask about it again from an outer copy loop or after completion. */
  if (answer == TROUBLE_CANCEL)
    g_cancellable_cancel(q->job->cancellable);
  question_unref(q);
  return answer;
}

/* --- Running ------------------------------------------------------------- */

static void run_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancellable)
{
  GError *e = NULL;
  if (file_op_run(FILES_JOB(source)->op, cancellable, &e))
    g_task_return_boolean(task, TRUE);
  else
    g_task_return_error(task, e);
}

static const char *plural(guint n) { return n == 1 ? "item" : "items"; }

static void on_toast_undo(AdwToast *toast, gpointer window) { files_undo(window); }

static void toast_undo(FilesJob *j, const char *text)
{
  GtkWidget *o = j->parent ? gtk_widget_get_ancestor(j->parent, ADW_TYPE_TOAST_OVERLAY) : NULL;
  if (!o)
    return;
  AdwToast *t = adw_toast_new(text);
  adw_toast_set_button_label(t, "_Undo");
  g_signal_connect_object(t, "button-clicked", G_CALLBACK(on_toast_undo), o, 0);
  adw_toast_overlay_add_toast(ADW_TOAST_OVERLAY(o), t);
}

static void offer_delete(FilesJob *j, const char *why);

static void on_done(GObject *source, GAsyncResult *res, gpointer data)
{
  FilesJob *j = FILES_JOB(source);
  g_autoptr(GError) e = NULL;
  gboolean ok = g_task_propagate_boolean(G_TASK(res), &e);
  GPtrArray *results = file_op_get_results(j->op);
  OpKind kind = file_op_get_kind(j->op);

  hide_job(j);
  if (j->undoable && kind != OP_DELETE && kind != OP_RESTORE)
    undo_push(kind, FALSE, results);
  if (e && !g_cancellable_is_cancelled(j->cancellable) && !g_error_matches(e, G_IO_ERROR, G_IO_ERROR_CANCELLED) &&
      registered_owner(GTK_APPLICATION(g_application_get_default()), j->parent)) {
    if (kind == OP_TRASH && g_error_matches(e, G_IO_ERROR, G_IO_ERROR_NOT_SUPPORTED)) {
      offer_delete(j, e->message);
    } else {
      AdwDialog *d = adw_alert_dialog_new("The operation stopped", e->message);
      adw_alert_dialog_add_response(ADW_ALERT_DIALOG(d), "close", "_Close");
      adw_dialog_present(d, j->parent);
    }
  } else if (ok && kind == OP_TRASH && results->len && j->undoable) {
    g_autofree char *name = g_filename_display_basename(((OpResult *)results->pdata[0])->from);
    g_autofree char *text = results->len == 1 ? g_strdup_printf("“%s” moved to the trash", name)
                                              : g_strdup_printf("%u items moved to the trash", results->len);
    g_autofree char *safe = g_markup_escape_text(text, -1);
    toast_undo(j, safe);
  }
  if (j->done)
    j->done(ok, results, j->done_data);
  g_application_release(g_application_get_default());
}

void files_job_start(GtkWidget *parent, FileOp *op, gboolean undoable, FilesJobDone done, gpointer user_data)
{
  static const char *const verbs[] = { "Copying", "Moving", "Moving to the trash:", "Deleting", "Restoring" };
  g_autoptr(FilesJob) j = g_object_new(FILES_TYPE_JOB, NULL);
  guint n = file_op_get_count(op);
  g_autofree char *dest = file_op_get_dest(op) ? g_filename_display_basename(file_op_get_dest(op)) : NULL;
  j->op = op;
  j->undoable = undoable;
  j->done = done;
  j->done_data = user_data;
  j->cancellable = g_cancellable_new();
  j->title = dest ? g_strdup_printf("%s %u %s to “%s”", verbs[file_op_get_kind(op)], n, plural(n), dest)
                  : g_strdup_printf("%s %u %s", verbs[file_op_get_kind(op)], n, plural(n));
  j->use_active_window = parent == NULL;
  g_set_weak_pointer(&j->parent, parent);
  file_op_set_callbacks(op, on_conflict, on_trouble, j);
  j->show_id = g_timeout_add(400, show_job, j);
  /* Closing the last window must not end a copy half-way. */
  g_application_hold(g_application_get_default());
  g_autoptr(GTask) t = g_task_new(j, j->cancellable, on_done, NULL);
  g_task_set_check_cancellable(t, FALSE);
  g_task_run_in_thread(t, run_thread);
}

void files_jobs_trash(GtkWidget *parent, const char *const *paths)
{
  files_job_start(parent, file_op_new(OP_TRASH, paths, NULL), TRUE, NULL, NULL);
}

static void on_delete_confirmed(AdwAlertDialog *d, const char *response, gpointer data)
{
  char **paths = data;
  GtkWidget *parent = g_object_get_data(G_OBJECT(d), "parent");
  if (!strcmp(response, "delete") && parent)
    files_job_start(parent, file_op_new(OP_DELETE, (const char *const *)paths, NULL), FALSE, NULL, NULL);
}

static void confirm_delete(GtkWidget *parent, char **paths /* taken */, const char *why)
{
  guint n = g_strv_length(paths);
  if (!n || !parent) {
    g_strfreev(paths);
    return;
  }
  g_autofree char *name = g_filename_display_basename(paths[0]);
  g_autofree char *heading = n == 1 ? g_strdup_printf("Delete “%s” for good?", name) : g_strdup_printf("Delete %u items for good?", n);
  g_autofree char *body = g_strconcat(why ? why : "", why ? ".\n\n" : "", "This cannot be undone.", NULL);
  AdwDialog *d = adw_alert_dialog_new(heading, body);
  adw_alert_dialog_add_responses(ADW_ALERT_DIALOG(d), "cancel", "_Cancel", "delete", "_Delete", NULL);
  adw_alert_dialog_set_response_appearance(ADW_ALERT_DIALOG(d), "delete", ADW_RESPONSE_DESTRUCTIVE);
  adw_alert_dialog_set_default_response(ADW_ALERT_DIALOG(d), "cancel");
  adw_alert_dialog_set_close_response(ADW_ALERT_DIALOG(d), "cancel");
  g_object_set_data_full(G_OBJECT(d), "parent", g_object_ref(parent), g_object_unref);
  g_signal_connect_data(d, "response", G_CALLBACK(on_delete_confirmed), paths, (GClosureNotify)(void (*)(void))g_strfreev, 0);
  adw_dialog_present(d, parent);
}

void files_jobs_delete(GtkWidget *parent, const char *const *paths)
{
  confirm_delete(parent, g_strdupv((char **)paths), NULL);
}

/* The drive has no trash: what is left could only be deleted. */
static void offer_delete(FilesJob *j, const char *why)
{
  g_autoptr(GHashTable) done = g_hash_table_new(g_str_hash, g_str_equal);
  GPtrArray *results = file_op_get_results(j->op);
  g_autoptr(GStrvBuilder) b = g_strv_builder_new();
  for (guint i = 0; i < results->len; i++)
    g_hash_table_add(done, ((OpResult *)results->pdata[i])->from);
  g_auto(GStrv) left = file_op_dup_paths(j->op);
  for (int i = 0; left[i]; i++)
    if (!g_hash_table_contains(done, left[i]) && g_file_test(left[i], G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK))
      g_strv_builder_add(b, left[i]);
  confirm_delete(j->parent, g_strv_builder_end(b), why);
}

/* Listing the trash can take time on a full or slow drive. Count it in a
 * worker, then ask on the main loop; a destroyed window cancels the request. */
typedef struct {
  GWeakRef parent;
  GCancellable *cancel;
  char **paths;
} EmptyTrash;

static void empty_trash_free(gpointer p)
{
  EmptyTrash *e = p;
  g_weak_ref_clear(&e->parent);
  g_clear_object(&e->cancel);
  g_strfreev(e->paths);
  g_free(e);
}

static void empty_trash_thread(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
  EmptyTrash *e = data;
  if (g_cancellable_is_cancelled(cancel)) {
    g_task_return_boolean(task, FALSE);
    return;
  }
  g_autoptr(GPtrArray) items = trash_list();
  if (g_cancellable_is_cancelled(cancel)) {
    g_task_return_boolean(task, FALSE);
    return;
  }
  e->paths = g_new0(char *, items->len + 1);
  for (guint i = 0; i < items->len; i++)
    e->paths[i] = g_strdup(((TrashItem *)items->pdata[i])->path);
  g_task_return_boolean(task, TRUE);
}

static void on_empty_trash_listed(GObject *source, GAsyncResult *res, gpointer data)
{
  GTask *task = G_TASK(res);
  EmptyTrash *e = g_task_get_task_data(task);
  gboolean ok = g_task_propagate_boolean(task, NULL);
  GtkWidget *parent = g_weak_ref_get(&e->parent);
  if (!parent)
    return;
  g_object_set_data(G_OBJECT(parent), "files-empty-trash", NULL);
  if (ok && !g_cancellable_is_cancelled(e->cancel))
    confirm_delete(parent, g_steal_pointer(&e->paths), NULL);
  g_object_unref(parent);
}

void files_jobs_empty_trash(GtkWidget *parent)
{
  if (!parent || g_object_get_data(G_OBJECT(parent), "files-empty-trash"))
    return;
  EmptyTrash *e = g_new0(EmptyTrash, 1);
  g_weak_ref_init(&e->parent, parent);
  e->cancel = g_cancellable_new();
  g_object_set_data_full(G_OBJECT(parent), "files-empty-trash", g_object_ref(e->cancel), g_object_unref);
  g_signal_connect_object(parent, "destroy", G_CALLBACK(g_cancellable_cancel), e->cancel, G_CONNECT_SWAPPED);
  g_autoptr(GTask) task = g_task_new(NULL, e->cancel, on_empty_trash_listed, NULL);
  g_task_set_task_data(task, e, empty_trash_free);
  g_task_run_in_thread(task, empty_trash_thread);
}

/* --- Undo ---------------------------------------------------------------- */

void files_undo(GtkWidget *parent)
{
  if (!files_undo_available())
    return;
  Undo *u = g_ptr_array_steal_index(undo_stack, undo_stack->len - 1);
  FileOp *op = NULL;
  switch (u->kind) {
  case OP_COPY: {
    /* The copies go to the trash, not to nowhere: they may have been edited since. */
    g_autoptr(GStrvBuilder) b = g_strv_builder_new();
    guint n = 0;
    for (guint i = 0; i < u->results->len; i++) {
      const char *p = ((OpResult *)u->results->pdata[i])->to;
      if (g_file_test(p, G_FILE_TEST_EXISTS | G_FILE_TEST_IS_SYMLINK)) {
        g_strv_builder_add(b, p);
        n++;
      }
    }
    g_auto(GStrv) paths = g_strv_builder_end(b);
    if (n)
      op = file_op_new(OP_TRASH, (const char *const *)paths, NULL);
    break;
  }
  case OP_MOVE:
    op = file_op_new_pairs(OP_MOVE, u->results, TRUE);
    break;
  case OP_TRASH:
    op = file_op_new_pairs(OP_RESTORE, u->results, TRUE);
    break;
  case OP_RESTORE:
  case OP_DELETE:
    break;
  }
  if (op)
    files_job_start(parent, op, FALSE, NULL, NULL);
  else
    andesite_toast(parent, "There is nothing left to undo");
  undo_free(u);
}
