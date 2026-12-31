/* The real file pages and store, driven by the repository's private mock daemon. */
#include "software.h"
#include <glib/gstdio.h>

void show_details(const char *package) { g_assert_not_reached(); }

static GtkWidget *button(GtkWidget *widget, const char *text)
{
    if (GTK_IS_BUTTON(widget) && g_strcmp0(gtk_button_get_label(GTK_BUTTON(widget)), text) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = button(child, text);
        if (found)
            return found;
    }
    return NULL;
}

static gboolean has_warning(GtkWidget *widget)
{
    if (ADW_IS_PREFERENCES_ROW(widget) && g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)),
                                                   "Only install files you trust") == 0)
        return TRUE;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
        if (has_warning(child))
            return TRUE;
    return FALSE;
}

static void tick(void)
{
    g_main_context_iteration(NULL, FALSE);
    g_usleep(1000);
}

static void wait_button(GtkWidget *page)
{
    gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (!button(page, "Install") && g_get_monotonic_time() < end)
        tick();
    g_assert_nonnull(button(page, "Install"));
}

static void wait_job(gboolean running)
{
    gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    for (;;) {
        AndesiteJob *job = store_job("mpv");
        if (running ? (job && g_str_equal(andesite_job_get_state(job), "running")) : !job)
            return;
        g_assert_true(g_get_monotonic_time() < end);
        tick();
    }
}

int main(int argc, char **argv)
{
    g_assert_cmpint(argc, ==, 3);

    /* test-session supplies an isolated HOME and bus. Never contact the actual
     * system daemon or package manager, even if they exist on the test host. */
    const char *session = g_getenv("DBUS_SESSION_BUS_ADDRESS");
    g_assert_nonnull(session);
    g_setenv("DBUS_SYSTEM_BUS_ADDRESS", session, TRUE);
    g_setenv("MOCK_LIVE", "1", TRUE);
    g_autofree char *quarry = g_build_filename(g_get_home_dir(), "quarry", NULL);
    g_autofree char *path = g_strconcat(g_get_home_dir(), ":", g_getenv("PATH"), NULL);
    g_assert_true(g_file_set_contents(quarry,
        "#!/bin/sh\nprintf 'name = mpv\\nversion = 0.9\\nsize = 42\\nsummary = %s\\n' \"$4\"\n", -1, NULL));
    g_assert_cmpint(g_chmod(quarry, 0700), ==, 0);
    g_setenv("PATH", path, TRUE);

    g_autoptr(GError) error = NULL;
    g_autoptr(GSubprocess) mock = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE, &error, argv[1], argv[2], NULL);
    g_assert_no_error(error);
    g_assert_nonnull(mock);
    g_autoptr(GDataInputStream) output = g_data_input_stream_new(g_subprocess_get_stdout_pipe(mock));
    g_autofree char *ready = g_data_input_stream_read_line(output, NULL, NULL, &error);
    g_assert_no_error(error);
    g_assert_cmpstr(ready, ==, "mock: ready");

    adw_init();
    g_autoptr(AdwApplication) app = adw_application_new("org.andesite.Software.FilePageTest", G_APPLICATION_NON_UNIQUE);
    g_application_set_default(G_APPLICATION(app));

    /* Two separately chosen files carrying the same package name. */
    g_autoptr(AdwNavigationPage) first = g_object_ref_sink(file_page_new("/first.qpk"));
    wait_button(GTK_WIDGET(first));
    g_autoptr(AdwNavigationPage) second = g_object_ref_sink(file_page_new("/second.qpk"));
    wait_button(GTK_WIDGET(second));
    g_assert_true(has_warning(GTK_WIDGET(first)));
    g_assert_true(has_warning(GTK_WIDGET(second)));

    g_signal_emit_by_name(button(GTK_WIDGET(second), "Install"), "clicked");
    wait_job(TRUE);
    andesite_job_cancel(store_job("mpv"));
    wait_job(FALSE);
    wait_button(GTK_WIDGET(second));
    g_assert_true(has_warning(GTK_WIDGET(first)));
    g_assert_true(has_warning(GTK_WIDGET(second)));

    /* Completing a retry must change only the originating page. The earlier
     * page has the same name but a different file; it must retain its warning. */
    g_signal_emit_by_name(button(GTK_WIDGET(second), "Install"), "clicked");
    wait_job(TRUE);
    wait_job(FALSE);
    g_assert_true(has_warning(GTK_WIDGET(first)));
    g_assert_false(has_warning(GTK_WIDGET(second)));
    g_assert_nonnull(button(GTK_WIDGET(first), "Install"));

    g_subprocess_force_exit(mock);
    g_assert_true(g_subprocess_wait(mock, NULL, NULL));
    return 0;
}
