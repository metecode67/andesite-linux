/* The real decide-destination, Cancel and finish handlers, without a network
 * request. WebKit acknowledges Cancel only when the test delivers failed. */
#include "downloads.c"
#include <glib/gstdio.h>

static GtkApplication *app;
static GThread *ui;
static char *dir;
static gint live_tasks, lookups_on_ui, checked_after_stop, stop, selected;
static GMutex lock;
static GCond go;
static gboolean hold, entered, hold_after_absent;

GtkApplication *browser_app(void) { return app; }
void andesite_toast(GtkWidget *widget, const char *format, ...) { g_assert_not_reached(); }
char *andesite_format_duration(gint64 seconds) { g_assert_not_reached(); }

const char *__wrap_g_get_user_special_dir(GUserDirectory which)
{
    g_assert_cmpint(which, ==, G_USER_DIRECTORY_DOWNLOAD);
    if (g_thread_self() == ui)
        g_atomic_int_inc(&lookups_on_ui);
    return dir;
}

static void pause_first_probe(void)
{
    g_mutex_lock(&lock);
    if (hold && !entered) {
        entered = TRUE;
        g_cond_broadcast(&go);
        gint64 until = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
        while (hold)
            g_assert_true(g_cond_wait_until(&go, &lock, until));
    }
    g_mutex_unlock(&lock);
}

gboolean __real_g_file_test(const char *, GFileTest);
gboolean __wrap_g_file_test(const char *path, GFileTest flags)
{
    g_assert_true(g_thread_self() != ui);
    if (g_atomic_int_get(&stop))
        g_atomic_int_inc(&checked_after_stop);
    if (!hold_after_absent)
        pause_first_probe();
    gboolean exists = __real_g_file_test(path, flags);
    if (hold_after_absent && !exists && flags == G_FILE_TEST_IS_SYMLINK)
        pause_first_probe();
    return exists;
}

static void set_gate(gboolean closed)
{
    g_mutex_lock(&lock);
    if (closed)
        entered = FALSE;
    hold = closed;
    g_cond_broadcast(&go);
    g_mutex_unlock(&lock);
}

static void wait_for_probe(void)
{
    g_mutex_lock(&lock);
    gint64 until = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!entered)
        g_assert_true(g_cond_wait_until(&go, &lock, until));
    g_mutex_unlock(&lock);
}

static void task_gone(gpointer data, GObject *object) { g_atomic_int_add(&live_tasks, -1); }
GTask *__real_g_task_new(gpointer, GCancellable *, GAsyncReadyCallback, gpointer);
GTask *__wrap_g_task_new(gpointer source, GCancellable *c, GAsyncReadyCallback fn, gpointer data)
{
    GTask *task = __real_g_task_new(source, c, fn, data);
    g_atomic_int_inc(&live_tasks);
    g_object_weak_ref(G_OBJECT(task), task_gone, NULL);
    return task;
}

void __wrap_webkit_download_set_allow_overwrite(WebKitDownload *d, gboolean overwrite)
{
    g_assert_false(overwrite);
}
void __wrap_webkit_download_set_destination(WebKitDownload *d, const char *path)
{
    g_assert_true(g_thread_self() == ui);
    selected++;
}
void __wrap_webkit_download_cancel(WebKitDownload *d) { g_atomic_int_set(&stop, TRUE); }
guint64 __wrap_webkit_download_get_received_data_length(WebKitDownload *d) { return 1; }
void __wrap_g_application_send_notification(GApplication *a, const char *id, GNotification *n) {}

static DownloadItem *item_new(void)
{
    DownloadItem *i = g_object_new(DOWNLOAD_TYPE_ITEM, NULL);
    i->download = (WebKitDownload *)g_object_new(G_TYPE_OBJECT, NULL);
    i->active = TRUE;
    g_application_hold(G_APPLICATION(app));
    return i;
}

static void wait_all(void)
{
    gint64 until = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (g_atomic_int_get(&live_tasks) != 0) {
        g_assert_cmpint(g_get_monotonic_time(), <, until);
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(100);
    }
}

static void same_name(void)
{
    DownloadItem *a = item_new(), *b = item_new();
    g_autofree char *one = g_build_filename(dir, "name.txt", NULL);
    g_autofree char *two = g_build_filename(dir, "name (2).txt", NULL);
    selected = 0;
    g_atomic_int_set(&lookups_on_ui, 0);
    g_atomic_int_set(&stop, FALSE);
    g_assert_true(on_destination(a->download, "name.txt", a));
    g_assert_true(on_destination(b->download, "name.txt", b));
    wait_all();
    g_assert_cmpint(selected, ==, 2);
    g_assert_true((g_str_equal(a->path, one) && g_str_equal(b->path, two)) ||
                  (g_str_equal(a->path, two) && g_str_equal(b->path, one)));
    g_assert_cmpint(g_atomic_int_get(&lookups_on_ui), ==, 0);
    finish(a, FALSE, NULL);
    finish(b, FALSE, NULL);
}

static void stop_during_lookup(gconstpointer data)
{
    gboolean click = GPOINTER_TO_INT(data);
    DownloadItem *i = item_new();
    g_autofree char *taken = g_build_filename(dir, "existing.txt", NULL);
    g_assert_true(g_file_set_contents(taken, "keep", -1, NULL));
    g_atomic_int_set(&stop, FALSE);
    g_atomic_int_set(&checked_after_stop, 0);
    selected = 0;
    set_gate(TRUE);
    g_assert_true(on_destination(i->download, "existing.txt", i));
    wait_for_probe();
    if (click) {
        on_cancel(NULL, i); /* failed notification has not arrived yet */
    } else {
        g_atomic_int_set(&stop, TRUE);
        finish(i, FALSE, NULL); /* failure delivered by WebKit */
    }
    set_gate(FALSE);
    wait_all();
    g_assert_cmpint(g_atomic_int_get(&checked_after_stop), ==, 0);
    g_assert_cmpint(selected, ==, 0);
    if (click)
        finish(i, FALSE, NULL);
    g_remove(taken);
}

/* One worker has already observed a free name. A second download gets,
 * writes and finishes it before the first result reaches the main loop. */
static void completed_while_checking(void)
{
    DownloadItem *slow = item_new(), *quick = item_new();
    g_autofree char *first = g_build_filename(dir, "fast.txt", NULL);
    g_autofree char *next = g_build_filename(dir, "fast (2).txt", NULL);
    g_atomic_int_set(&stop, FALSE);
    selected = 0;
    hold_after_absent = TRUE;
    set_gate(TRUE);
    g_assert_true(on_destination(slow->download, "fast.txt", slow));
    wait_for_probe();
    g_assert_true(on_destination(quick->download, "fast.txt", quick));
    gint64 until = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
    while (!selected) {
        g_assert_cmpint(g_get_monotonic_time(), <, until);
        while (g_main_context_iteration(NULL, FALSE)) {}
        g_usleep(100);
    }
    g_assert_cmpstr(quick->path, ==, first);
    g_assert_true(g_file_set_contents(first, "x", 1, NULL));
    quick->private = TRUE;
    on_finished(quick->download, quick);
    set_gate(FALSE);
    wait_all();
    hold_after_absent = FALSE;
    g_assert_cmpint(selected, ==, 2);
    g_assert_cmpstr(slow->path, ==, next);
    finish(slow, FALSE, NULL);
    g_remove(first);
}

static void cancel_before_decision(void)
{
    DownloadItem *i = item_new();
    selected = 0;
    g_atomic_int_set(&stop, FALSE);
    g_atomic_int_set(&checked_after_stop, 0);
    on_cancel(NULL, i);
    g_assert_true(on_destination(i->download, "late.txt", i));
    wait_all();
    g_assert_cmpint(selected, ==, 0);
    g_assert_cmpint(g_atomic_int_get(&checked_after_stop), ==, 0);
    finish(i, FALSE, NULL);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    ui = g_thread_self();
    dir = g_dir_make_tmp("andesite-download-destination-XXXXXX", NULL);
    g_assert_nonnull(dir);
    app = gtk_application_new("org.andesite.TestDownloadDestination", G_APPLICATION_NON_UNIQUE);
    g_test_add_func("/downloads/same-name", same_name);
    g_test_add_func("/downloads/another-download-already-finished", completed_while_checking);
    g_test_add_data_func("/downloads/cancel-in-flight", GINT_TO_POINTER(TRUE), stop_during_lookup);
    g_test_add_data_func("/downloads/failure-in-flight", GINT_TO_POINTER(FALSE), stop_during_lookup);
    g_test_add_func("/downloads/cancel-before-destination", cancel_before_decision);
    int status = g_test_run();
    g_assert_cmpint(g_rmdir(dir), ==, 0);
    g_free(dir);
    g_object_unref(app);
    return status;
}
