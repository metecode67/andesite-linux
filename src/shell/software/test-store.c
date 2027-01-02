/* Exercise pending-operation suppression, job completion results and watcher
 * notifications in store.c without a daemon or GTK widgets. */
#include "store.c"
#include <stdio.h>
#include <stdarg.h>

static int calls;
static GAsyncReadyCallback callbacks[16];
static gpointer datas[16];

static char *last_toast;
static int toast_calls, notifications;

/* A minimal AndesiteJob with the real "finished" signal contract. */
struct _AndesiteJob {
    GObject parent_instance;
    char *path, *state;
};
static guint finished_signal;

G_DEFINE_FINAL_TYPE(AndesiteJob, andesite_job, G_TYPE_OBJECT)

static void fake_job_finalize(GObject *object)
{
    AndesiteJob *job = (AndesiteJob *)object;
    g_free(job->path);
    g_free(job->state);
    G_OBJECT_CLASS(andesite_job_parent_class)->finalize(object);
}

static void andesite_job_class_init(AndesiteJobClass *klass)
{
    G_OBJECT_CLASS(klass)->finalize = fake_job_finalize;
    finished_signal = g_signal_new("finished", ANDESITE_TYPE_JOB, G_SIGNAL_RUN_LAST,
                                   0, NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_STRING);
}

static void andesite_job_init(AndesiteJob *job) { job->state = g_strdup("running"); }

AndesiteJob *andesite_job_new(const char *object_path)
{
    AndesiteJob *job = g_object_new(ANDESITE_TYPE_JOB, NULL);
    job->path = g_strdup(object_path);
    return job;
}
double andesite_job_get_percent(AndesiteJob *self) { (void)self; return -1; }
const char *andesite_job_get_message(AndesiteJob *self) { (void)self; return ""; }
const char *andesite_job_get_state(AndesiteJob *self) { return self->state; }
gboolean andesite_job_is_finished(AndesiteJob *self)
{
    return !g_str_equal(self->state, "running");
}
void andesite_job_cancel(AndesiteJob *self) { (void)self; }

static const char *fake_job_path(AndesiteJob *job) { return job->path; }
static void fake_job_cancel(AndesiteJob *job)
{
    g_free(job->state);
    job->state = g_strdup("cancelled");
}
static void fake_job_finish(AndesiteJob *job, gboolean ok, const char *message)
{
    if (!g_str_equal(job->state, "cancelled")) {
        g_free(job->state);
        job->state = g_strdup(ok ? "done" : "failed");
    }
    g_signal_emit(job, finished_signal, 0, ok, message ? message : "");
}

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    (void)iface; (void)method; (void)reason; (void)cancellable;
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    if (calls < (int)G_N_ELEMENTS(callbacks)) {
        callbacks[calls] = callback;
        datas[calls] = user_data;
    }
    calls++;
}
GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    return g_task_propagate_pointer(G_TASK(result), error);
}
void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime, AndesiteSignalFunc fn, gpointer user_data)
{ (void)iface; (void)signal; (void)lifetime; (void)fn; (void)user_data; }
void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data)
{ (void)iface; (void)lifetime; (void)fn; (void)user_data; }
gboolean andesite_system_available(void) { return TRUE; }
const char *andesite_dict_string(GVariant *dict, const char *key) { (void)dict; (void)key; return ""; }
gboolean andesite_dict_bool(GVariant *dict, const char *key) { (void)dict; (void)key; return FALSE; }
guint64 andesite_dict_uint(GVariant *dict, const char *key) { (void)dict; (void)key; return 0; }
char **andesite_dict_strv(GVariant *dict, const char *key) { (void)dict; (void)key; return g_new0(char *, 1); }
void andesite_toast(GtkWidget *widget, const char *format, ...)
{
    (void)widget;
    va_list ap;
    va_start(ap, format);
    g_free(last_toast);
    last_toast = g_strdup_vprintf(format, ap);
    va_end(ap);
    toast_calls++;
}
void andesite_describe(gpointer widget, const char *text) { (void)widget; (void)text; }
char *andesite_error_text(const GError *error) { (void)error; return NULL; }
GPtrArray *foreign_apps(void) { return NULL; }
GPtrArray *foreign_images(void) { return NULL; }
gboolean foreign_package(const char *package) { (void)package; return FALSE; }
const char *foreign_title(void) { return "Debian"; }
void foreign_load(void) {}
void show_details(const char *package) { (void)package; }

static void on_watch(gpointer data)
{
    (void)data;
    notifications++;
}

static void deliver_error(int index, const char *message)
{
    if (index < 0 || index >= calls || !callbacks[index]) {
        g_printerr("no pending call at index %d\n", index);
        exit(1);
    }
    GTask *task = g_task_new(NULL, NULL, NULL, NULL);
    g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "%s", message);
    GAsyncReadyCallback callback = callbacks[index];
    gpointer data = datas[index];
    callbacks[index] = NULL;
    datas[index] = NULL;
    callback(NULL, G_ASYNC_RESULT(task), data);
    g_object_unref(task);
}

static void deliver_success(int index, const char *path)
{
    if (index < 0 || index >= calls || !callbacks[index]) {
        g_printerr("no pending call at index %d\n", index);
        exit(1);
    }
    GTask *task = g_task_new(NULL, NULL, NULL, NULL);
    g_task_return_pointer(task, g_variant_ref_sink(g_variant_new("(o)", path)),
                          (GDestroyNotify)g_variant_unref);
    GAsyncReadyCallback callback = callbacks[index];
    gpointer data = datas[index];
    callbacks[index] = NULL;
    datas[index] = NULL;
    callback(NULL, G_ASYNC_RESULT(task), data);
    g_object_unref(task);
}

int main(void)
{
    GObject *widget = g_object_new(G_TYPE_OBJECT, NULL);
    GObject *watch_owner = g_object_new(G_TYPE_OBJECT, NULL);
    store_watch(watch_owner, on_watch, NULL);
    if (notifications != 1) {
        g_printerr("store_watch did not call its watcher once immediately\n");
        return 1;
    }

    /* A double click must not start the same operation twice while pending. */
    store_start((GtkWidget *)widget, "Install", NULL, "demo", "Install demo");
    store_start((GtkWidget *)widget, "Install", NULL, "demo", "Install demo");
    if (calls != 1) {
        g_printerr("expected 1 request while pending, got %d\n", calls);
        return 1;
    }
    int before = notifications;
    deliver_error(calls - 1, "failed");
    if (notifications != before + 1) {
        g_printerr("start failure did not notify watchers\n");
        return 1;
    }

    /* A failed start request clears the pending marker so a retry is allowed. */
    store_start((GtkWidget *)widget, "Install", NULL, "demo", "Install demo");
    if (calls != 2) {
        g_printerr("expected a retry after failure to send a request, got %d\n", calls);
        return 1;
    }
    deliver_error(calls - 1, "failed");

    /* A successful reply creates the job; duplicate starts are ignored while it runs. */
    before = notifications;
    int started = calls;
    store_start((GtkWidget *)widget, "Install", NULL, "success", "Install success");
    if (calls != started + 1) {
        g_printerr("expected one start request, got %d\n", calls - started);
        return 1;
    }
    store_start((GtkWidget *)widget, "Install", NULL, "success", "Install success");
    if (calls != started + 1) {
        g_printerr("duplicate start was sent before the first reply\n");
        return 1;
    }
    deliver_success(started, "/org/andesite/System1/job/7");
    if (notifications != before + 1) {
        g_printerr("start success did not notify watchers\n");
        return 1;
    }
    AndesiteJob *job = store_job("success");
    if (!job || !g_str_equal(fake_job_path(job), "/org/andesite/System1/job/7")) {
        g_printerr("successful reply did not create the job for its key and path\n");
        return 1;
    }
    before = notifications;
    fake_job_finish(job, TRUE, "Finished");
    if (notifications != before + 1) {
        g_printerr("job finish did not notify watchers\n");
        return 1;
    }
    if (store_job("success")) {
        g_printerr("finished job was not removed\n");
        return 1;
    }
    gboolean ok = FALSE;
    if (!store_take_result("success", &ok) || !ok) {
        g_printerr("successful job result was not recorded\n");
        return 1;
    }
    if (store_take_result("success", &ok)) {
        g_printerr("job result was returned twice\n");
        return 1;
    }
    if (toast_calls != 0) {
        g_printerr("successful job showed a toast\n");
        return 1;
    }

    /* A failed job records a negative result and toasts its message. */
    started = calls;
    store_start((GtkWidget *)widget, "Remove", NULL, "failed", "Remove failed");
    deliver_success(started, "/org/andesite/System1/job/8");
    job = store_job("failed");
    if (!job) {
        g_printerr("failed test job was not created\n");
        return 1;
    }
    fake_job_finish(job, FALSE, "disk full");
    ok = TRUE;
    if (!store_take_result("failed", &ok) || ok || !g_str_equal(last_toast ? last_toast : "", "disk full")) {
        g_printerr("failed job result or toast was wrong\n");
        return 1;
    }
    if (toast_calls != 1) {
        g_printerr("failed job showed %d toasts\n", toast_calls);
        return 1;
    }

    /* A cancelled job records failure without a duplicate error toast. */
    started = calls;
    store_start((GtkWidget *)widget, "Remove", NULL, "cancel", "Remove cancel");
    deliver_success(started, "/org/andesite/System1/job/9");
    job = store_job("cancel");
    if (!job) {
        g_printerr("cancel test job was not created\n");
        return 1;
    }
    fake_job_cancel(job);
    fake_job_finish(job, FALSE, "Cancelled");
    ok = TRUE;
    if (!store_take_result("cancel", &ok) || ok || toast_calls != 1) {
        g_printerr("cancelled job result or toast suppression was wrong\n");
        return 1;
    }

    g_free(last_toast);
    g_object_unref(watch_owner);
    g_object_unref(widget);
    g_print("ok\n");
    return 0;
}
