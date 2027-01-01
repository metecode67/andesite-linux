/* Drive the real progress reader with a private pipe, never an installer, disk
 * page or answer file. Only /bin/true supplies a successful process exit. */
#define main installer_application_main
#include "installer.c"
#undef main
#include <gio/gunixinputstream.h>
#include <unistd.h>

/* A headless compositor need not send toplevel-suspended. Exercise that
 * notification independently of mapping, using the same widget callbacks. */
static gboolean suspended;
gboolean __real_gtk_window_is_suspended(GtkWindow *w);
gboolean __wrap_gtk_window_is_suspended(GtkWindow *w)
{
	return suspended || __real_gtk_window_is_suspended(w);
}

#define WAIT_UNTIL(expr) G_STMT_START { \
	gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND; \
	while (!(expr) && g_get_monotonic_time() < deadline) { \
		g_main_context_iteration(NULL, FALSE); \
		g_usleep(1000); \
	} \
	g_assert_true(expr); \
} G_STMT_END

static void send_line(int fd, const char *text, const char *label)
{
	gsize len = strlen(text);
	g_assert_cmpint(write(fd, text, len), ==, (ssize_t)len);
	WAIT_UNTIL(g_str_equal(gtk_label_get_text(GTK_LABEL(bar_text)), label));
}

int main(void)
{
	adw_init();
	g_autoptr(GtkWindow) window = g_object_ref_sink(GTK_WINDOW(gtk_window_new()));
	/* No navigation table: successful EOF cannot enter another installer page. */
	Flow f = { .window = window };
	gtk_window_set_child(window, page_progress(&f));
	job = g_subprocess_new(G_SUBPROCESS_FLAGS_NONE, NULL, "/bin/true", NULL);
	g_assert_nonnull(job);
	int pipefd[2];
	g_assert_cmpint(pipe(pipefd), ==, 0);
	g_autoptr(GInputStream) input = g_unix_input_stream_new(pipefd[0], TRUE);
	lines = g_data_input_stream_new(input);
	g_data_input_stream_read_line_async(lines, G_PRIORITY_DEFAULT, NULL, line_read, &f);
	gtk_window_present(window);
	WAIT_UNTIL(gtk_widget_get_mapped(bar));
	g_assert_cmpuint(glide_timer, ==, 0);
	send_line(pipefd[1], "PROGRESS 1 First\n", "First");
	g_assert_cmpuint(glide_timer, !=, 0);
	WAIT_UNTIL(glide_timer == 0);
	g_assert_cmpfloat(gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(bar)), ==, 0.01);

	send_line(pipefd[1], "PROGRESS 60 Moving\n", "Moving");
	WAIT_UNTIL(shown > 0.01);
	gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
	g_assert_false(gtk_widget_get_mapped(bar));
	g_assert_cmpuint(glide_timer, ==, 0);
	g_assert_cmpuint(tips_timer, ==, 0);
	double last = shown;
	send_line(pipefd[1], "PROGRESS 80 Hidden\n", "Hidden");
	g_assert_cmpuint(glide_timer, ==, 0);
	g_assert_cmpfloat(shown, ==, last);
	gtk_window_present(window);
	WAIT_UNTIL(gtk_widget_get_mapped(bar));
	g_assert_cmpfloat(gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(bar)), ==, 0.8);
	g_assert_cmpuint(tips_timer, !=, 0);

	suspended = TRUE;
	g_object_notify(G_OBJECT(window), "suspended");
	send_line(pipefd[1], "PROGRESS 90 Suspended\n", "Suspended");
	g_assert_true(gtk_widget_get_mapped(bar));
	g_assert_cmpuint(glide_timer, ==, 0);
	g_assert_cmpuint(tips_timer, ==, 0);
	g_assert_cmpfloat(shown, ==, 0.8);
	suspended = FALSE;
	g_object_notify(G_OBJECT(window), "suspended");
	g_assert_cmpfloat(gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(bar)), ==, 0.9);
	g_assert_cmpuint(tips_timer, !=, 0);

	send_line(pipefd[1], "PROGRESS 100 Finish\n", "Finish");
	g_assert_cmpuint(glide_timer, !=, 0);
	g_assert_cmpint(write(pipefd[1], "DONE\n", 5), ==, 5);
	close(pipefd[1]);
	WAIT_UNTIL(job == NULL);
	g_assert_cmpuint(glide_timer, ==, 0);
	g_assert_cmpuint(tips_timer, ==, 0);
	g_assert_cmpfloat(gtk_progress_bar_get_fraction(GTK_PROGRESS_BAR(bar)), ==, 1.);
	gtk_window_destroy(window);
	return 0;
}
