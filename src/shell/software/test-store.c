/* Use the real Software store and progress widgets with a fake Packages service.
 * No package operation, D-Bus connection, or privilege is used. */
#include "store.c"

typedef struct { GAsyncReadyCallback done; gpointer data; } Request;
static Request requests[20];
static guint calls;
static gboolean reply_ok;

void andesite_call(const char *iface, const char *method, GVariant *params, const char *reason,
                   GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    g_assert_cmpstr(iface, ==, "Packages");
    if (params)
        g_variant_unref(g_variant_ref_sink(params));
    g_assert_cmpuint(calls, <, G_N_ELEMENTS(requests));
    requests[calls++] = (Request){callback, user_data};
}
GVariant *andesite_call_finish(GAsyncResult *result, GError **error)
{
    if (reply_ok)
        return g_variant_ref_sink(g_variant_new("(o)", "/org/andesite/TestJob"));
    if (error)
        *error = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_CANCELLED, "Cancelled");
    return NULL;
}
static void deliver(guint i, gboolean ok)
{
    Request r = requests[i];
    g_assert_nonnull(r.done);
    requests[i].done = NULL;
    reply_ok = ok;
    r.done(NULL, NULL, r.data);
}
void andesite_on_signal(const char *iface, const char *signal, gpointer lifetime, AndesiteSignalFunc fn, gpointer user_data) {}
void andesite_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer user_data) {}
gboolean andesite_system_available(void) { return TRUE; }
const char *andesite_dict_string(GVariant *dict, const char *key) { return ""; }
gboolean andesite_dict_bool(GVariant *dict, const char *key) { return FALSE; }
guint64 andesite_dict_uint(GVariant *dict, const char *key) { return 0; }
char **andesite_dict_strv(GVariant *dict, const char *key) { return g_new0(char *, 1); }
void andesite_toast(GtkWidget *widget, const char *format, ...) {}
void andesite_describe(gpointer widget, const char *text) {}
char *andesite_error_text(const GError *error) { return NULL; }
GPtrArray *foreign_apps(void) { return NULL; }
GPtrArray *foreign_images(void) { return NULL; }
gboolean foreign_package(const char *package) { return FALSE; }
const char *foreign_title(void) { return "Debian"; }
void foreign_load(void) {}
void show_details(const char *package) {}

struct _AndesiteJob { GObject parent; gboolean cancelled, finished; };
G_DEFINE_FINAL_TYPE(AndesiteJob, andesite_job, G_TYPE_OBJECT)
static void andesite_job_init(AndesiteJob *self) {}
static void andesite_job_class_init(AndesiteJobClass *klass)
{
    g_signal_new("finished", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0,
                 NULL, NULL, NULL, G_TYPE_NONE, 2, G_TYPE_BOOLEAN, G_TYPE_STRING);
}
AndesiteJob *andesite_job_new(const char *object_path) { return g_object_new(ANDESITE_TYPE_JOB, NULL); }
double andesite_job_get_percent(AndesiteJob *self) { return 33; }
const char *andesite_job_get_message(AndesiteJob *self) { return "Fixture running"; }
const char *andesite_job_get_state(AndesiteJob *self) { return self->cancelled ? "cancelled" : "running"; }
gboolean andesite_job_is_finished(AndesiteJob *self) { return self->finished; }
void andesite_job_cancel(AndesiteJob *self) { self->cancelled = TRUE; }
static void finish(const char *key, gboolean ok)
{
    g_autoptr(AndesiteJob) job = g_object_ref(store_job(key));
    job->finished = TRUE;
    g_signal_emit_by_name(job, "finished", ok, "Fixture done");
}
static void click(GtkButton *button, gpointer data)
{
    const char *key = data;
    const char *names[] = {key, NULL};
    store_start(GTK_WIDGET(button), "Install", names, key, "Fixture install");
}
static void press(GtkWidget *button, const char *key, GObject *owner)
{
    if (button)
        g_signal_emit_by_name(button, "clicked");
    else {
        const char *names[] = {key, NULL};
        store_start((GtkWidget *)owner, "Install", names, key, "Fixture install");
    }
}
static void noop(gpointer data) {}
typedef struct { gboolean watching, found, ok; } Observer;
static void result_watch(gpointer data)
{
    Observer *o = data;
    if (o->watching && !store_job("demo") && store_take_result("demo", &o->ok))
        o->found = TRUE;
}
int main(int argc, char **argv)
{
    gboolean gtk = argc > 1 && g_str_equal(argv[1], "--gtk");
    GtkWidget *window = NULL, *button = NULL, *other = NULL, *bar = NULL;
    GObject *owner;
    if (gtk) {
        gtk_init();
        adw_init();
        window = gtk_window_new();
        GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
        gtk_window_set_child(GTK_WINDOW(window), box);
        button = gtk_button_new_with_label("Install Demo");
        gtk_box_append(GTK_BOX(box), button);
        g_signal_connect(button, "clicked", G_CALLBACK(click), "demo");
        other = gtk_button_new_with_label("Install Other");
        gtk_box_append(GTK_BOX(box), other);
        g_signal_connect(other, "clicked", G_CALLBACK(click), "other");
        bar = job_bar_new("demo");
        gtk_box_append(GTK_BOX(box), bar);
        gtk_window_present(GTK_WINDOW(window));
        owner = g_object_ref(G_OBJECT(window));
    } else
        owner = g_object_new(G_TYPE_OBJECT, NULL);
    store_watch(owner, noop, NULL);
    Observer o = {0};
    store_watch(owner, result_watch, &o);

    press(button, "demo", owner);
    press(button, "demo", owner);
    g_assert_cmpuint(calls, ==, 1);
    press(other, "other", owner); /* a different key isn't silently discarded */
    g_assert_cmpuint(calls, ==, 2);
    deliver(0, FALSE); /* rejected authentication */
    press(button, "demo", owner);
    press(button, "demo", owner);
    g_assert_cmpuint(calls, ==, 3);
    deliver(2, TRUE); /* real store gets a job object */
    g_assert_nonnull(store_job("demo"));
    if (gtk) {
        g_assert_true(gtk_widget_get_visible(bar));
        JobBar *b = g_object_get_data(G_OBJECT(bar), "job-bar");
        g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(b->label)), ==, "Fixture running");
    }
    press(button, "demo", owner); /* still running, no duplicate */
    g_assert_cmpuint(calls, ==, 3);
    finish("demo", TRUE);
    g_assert_null(store_job("demo"));
    if (gtk) g_assert_false(gtk_widget_get_visible(bar));

    /* The preceding success may remain unread (the original observer wasn't
     * interested). An unrelated completion will notify all pages while a new
     * request waits on authorization. It must never consume that old success. */
    o.watching = TRUE;
    press(button, "demo", owner);
    g_assert_cmpuint(calls, ==, 4);
    deliver(1, TRUE);
    finish("other", TRUE);
    g_print("unrelated completion while new request pending: stale result=%s\n", o.found ? "yes" : "no");
    g_assert_false(o.found);
    deliver(3, FALSE);
    g_assert_true(o.found);
    g_assert_false(o.ok);
    o.found = FALSE;

    /* Failure is observable and does not strand the key; one final retry. */
    press(button, "demo", owner);
    press(button, "demo", owner);
    g_assert_cmpuint(calls, ==, 5);
    deliver(4, TRUE);
    if (gtk) {
        g_assert_true(gtk_widget_get_visible(bar));
        JobBar *b = g_object_get_data(G_OBJECT(bar), "job-bar");
        g_signal_emit_by_name(b->cancel, "clicked");
        g_assert_true(store_job("demo")->cancelled);
    }
    finish("demo", FALSE);
    g_assert_true(o.found);
    g_assert_false(o.ok);
    o.found = FALSE;

    press(button, "demo", owner);
    press(button, "demo", owner);
    g_assert_cmpuint(calls, ==, 6);
    deliver(5, TRUE);
    finish("demo", TRUE);
    g_assert_true(o.found);
    g_assert_true(o.ok);
    if (gtk) gtk_window_destroy(GTK_WINDOW(window));
    g_object_unref(owner);
    g_print("one request per key, independent other key, real job transition, no stale result, cancel/retry: passed\n");
    return 0;
}
