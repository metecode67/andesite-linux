/* The Notifications page appears at once; its app rows follow without stopping
 * the main loop, and closing the page while they load is safe. */
#include "page-notifications.c"
#include <glib/gstdio.h>

#define APP_COUNT 800

static GtkWidget *find_apps_group(GtkWidget *widget)
{
    if (ADW_IS_PREFERENCES_GROUP(widget) &&
        g_strcmp0(adw_preferences_group_get_title(ADW_PREFERENCES_GROUP(widget)), "Apps") == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_apps_group(child);
        if (found)
            return found;
    }
    return NULL;
}

static GtkWidget *find_listbox(GtkWidget *widget)
{
    if (GTK_IS_LIST_BOX(widget))
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_listbox(child);
        if (found)
            return found;
    }
    return NULL;
}

static guint count_rows(GtkWidget *list)
{
    guint n = 0;
    for (GtkWidget *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row))
        if (ADW_IS_SWITCH_ROW(row))
            n++;
    return n;
}

static GtkWidget *find_switch_row(GtkWidget *list, const char *title)
{
    for (GtkWidget *row = gtk_widget_get_first_child(list); row; row = gtk_widget_get_next_sibling(row))
        if (ADW_IS_SWITCH_ROW(row) &&
            g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(row)), title) == 0)
            return row;
    return NULL;
}

static void make_apps(const char *data)
{
    g_autofree char *dir = g_build_filename(data, "applications", NULL);
    g_assert_cmpint(g_mkdir_with_parents(dir, 0755), ==, 0);
    for (guint i = 0; i < APP_COUNT; i++) {
        g_autofree char *name = g_strdup_printf("app-%04u.desktop", i);
        g_autofree char *path = g_build_filename(dir, name, NULL);
        g_autofree char *contents = g_strdup_printf(
            "[Desktop Entry]\nType=Application\nName=App %04u\nExec=/bin/true\nIcon=application-x-executable\n", i);
        g_assert_true(g_file_set_contents(path, contents, -1, NULL));
    }
}

static void remove_tree(const char *path)
{
    GDir *dir = g_dir_open(path, 0, NULL);
    if (dir) {
        const char *name;
        while ((name = g_dir_read_name(dir))) {
            g_autofree char *child = g_build_filename(path, name, NULL);
            if (g_file_test(child, G_FILE_TEST_IS_DIR))
                remove_tree(child);
            else
                g_unlink(child);
        }
        g_dir_close(dir);
    }
    g_rmdir(path);
}

static void test_page_opens_before_apps(void)
{
    const char *muted[] = { "app-0042.desktop", NULL };
    g_settings_set_strv(andesite_settings(), "muted-apps", muted);

    GtkWidget *window = gtk_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 600);
    gtk_window_present(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;

    gint64 start = g_get_monotonic_time();
    GtkWidget *page = page_notifications_new();
    gtk_window_set_child(GTK_WINDOW(window), page);
    double page_ms = (g_get_monotonic_time() - start) / 1000.0;
    g_print("notifications: page opened in %.1f ms\n", page_ms);
    g_assert_cmpfloat(page_ms, <, 150.0);

    GtkWidget *group = find_apps_group(page);
    g_assert_nonnull(group);
    GtkWidget *list = find_listbox(group);
    g_assert_nonnull(list);
    g_assert_cmpuint(count_rows(list), <, APP_COUNT);

    guint additions = 0, turns = 0;
    double slowest_ms = 0, slowest_all_ms = 0;
    gint64 fill_start = g_get_monotonic_time();
    gint64 deadline = fill_start + 15 * G_TIME_SPAN_SECOND;
    while (count_rows(list) < APP_COUNT && g_get_monotonic_time() < deadline) {
        guint before = count_rows(list);
        gint64 a = g_get_monotonic_time();
        gboolean ran = g_main_context_iteration(NULL, FALSE);
        double elapsed_ms = (g_get_monotonic_time() - a) / 1000.0;
        if (ran) {
            turns++;
            slowest_all_ms = MAX(slowest_all_ms, elapsed_ms);
            if (count_rows(list) > before) {
                additions++;
                slowest_ms = MAX(slowest_ms, elapsed_ms);
            }
        } else {
            g_usleep(1000);
        }
    }
    guint rows = count_rows(list);
    double fill_ms = (g_get_monotonic_time() - fill_start) / 1000.0;
    g_print("notifications: %u rows filled in %.1f ms, %u main loop turns (%u adding), slowest %.1f ms (adding %.1f ms)\n",
            rows, fill_ms, turns, additions, slowest_all_ms, slowest_ms);
    g_assert_cmpuint(rows, ==, APP_COUNT);
    g_assert_cmpuint(additions, >, 1);
    g_assert_cmpfloat(slowest_all_ms, <, 150.0);

    GtkWidget *row = find_switch_row(list, "App 0042");
    g_assert_nonnull(row);
    g_assert_false(adw_switch_row_get_active(ADW_SWITCH_ROW(row)));
    adw_switch_row_set_active(ADW_SWITCH_ROW(row), TRUE);
    g_auto(GStrv) remaining = g_settings_get_strv(andesite_settings(), "muted-apps");
    g_assert_false(g_strv_contains((const char *const *)remaining, "app-0042.desktop"));

    gtk_window_destroy(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static void test_close_while_loading(void)
{
    g_settings_set_strv(andesite_settings(), "muted-apps", NULL);

    GtkWidget *window = gtk_window_new();
    GtkWidget *page = page_notifications_new();
    gtk_window_set_child(GTK_WINDOW(window), page);
    gtk_window_destroy(GTK_WINDOW(window));
    gint64 end = g_get_monotonic_time() + 500 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }

    window = gtk_window_new();
    page = page_notifications_new();
    gtk_window_set_child(GTK_WINDOW(window), page);
    GtkWidget *group = find_apps_group(page);
    g_assert_nonnull(group);
    GtkWidget *list = find_listbox(group);
    g_assert_nonnull(list);
    end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (count_rows(list) == 0 && g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_cmpuint(count_rows(list), >, 0);
    g_assert_cmpuint(count_rows(list), <, APP_COUNT);
    gtk_window_destroy(GTK_WINDOW(window));
    end = g_get_monotonic_time() + 500 * G_TIME_SPAN_MILLISECOND;
    while (g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
}

/* Run in a fresh process, before GIO has cached the desktop application list. */
static int run_without_apps(void)
{
    g_autofree char *data = g_dir_make_tmp("andesite-notif-empty-data-XXXXXX", NULL);
    g_autofree char *home = g_dir_make_tmp("andesite-notif-empty-home-XXXXXX", NULL);
    g_assert_nonnull(data);
    g_assert_nonnull(home);
    g_setenv("XDG_DATA_DIRS", data, TRUE);
    g_setenv("XDG_DATA_HOME", home, TRUE);
    adw_init();

    GtkWidget *window = gtk_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 800, 600);
    GtkWidget *page = page_notifications_new();
    gtk_window_set_child(GTK_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    /* The page's owner and the outstanding worker/row idle hold separate
     * references. Wait until just the owner remains, not a guessed delay. */
    AppsState *state = g_object_get_data(G_OBJECT(page), "notification-apps");
    g_assert_nonnull(state);
    gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
    while (state->refs > 1 || state->idle_id) {
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        if (!g_main_context_iteration(NULL, FALSE))
            g_usleep(1000);
    }
    g_assert_cmpint(state->refs, ==, 1);
    g_assert_false(state->closed);
    g_assert_false(g_cancellable_is_cancelled(state->cancel));
    g_assert_null(state->apps);
    g_assert_cmpuint(state->idle_id, ==, 0);

    GtkWidget *group = find_apps_group(page);
    g_assert_nonnull(group);
    GtkWidget *list = find_listbox(group);
    g_assert_nonnull(list);
    g_assert_cmpuint(count_rows(list), ==, 0);
    gtk_window_destroy(GTK_WINDOW(window));
    while (g_main_context_iteration(NULL, FALSE))
        ;
    remove_tree(data);
    remove_tree(home);
    g_print("ok\n");
    return 0;
}

static void test_without_apps(void)
{
    g_autofree char *self = g_file_read_link("/proc/self/exe", NULL);
    g_assert_nonnull(self);
    const char *argv[] = { self, "--without-apps", NULL };
    g_autoptr(GError) error = NULL;
    gint status = 0;
    g_assert_true(g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL, &status, &error));
    g_assert_no_error(error);
    g_assert_true(g_spawn_check_wait_status(status, &error));
}

int main(int argc, char **argv)
{
    if (argc == 2 && g_str_equal(argv[1], "--without-apps"))
        return run_without_apps();
    g_test_init(&argc, &argv, NULL);

    g_autofree char *data = g_dir_make_tmp("andesite-notif-data-XXXXXX", NULL);
    g_autofree char *home = g_dir_make_tmp("andesite-notif-home-XXXXXX", NULL);
    g_assert_nonnull(data);
    g_assert_nonnull(home);
    make_apps(data);
    g_setenv("XDG_DATA_DIRS", data, TRUE);
    g_setenv("XDG_DATA_HOME", home, TRUE);
    adw_init();

    g_test_add_func("/notifications/no-apps", test_without_apps);
    g_test_add_func("/notifications/page-opens-before-apps", test_page_opens_before_apps);
    g_test_add_func("/notifications/close-while-loading", test_close_while_loading);
    int result = g_test_run();
    remove_tree(data);
    remove_tree(home);
    return result;
}
