/* Exercise the real installer page table and shared close-request handler.
 * No page build/enter/leave callback or installer backend is run. */
#define main installer_application_main
#include "installer.c"
#undef main

static void check_close(Flow *flow, gboolean expected)
{
	g_autoptr(GtkWidget) window = g_object_ref_sink(gtk_window_new());
	gboolean handled = FALSE;
	g_signal_connect(window, "close-request", G_CALLBACK(flow_close_request), flow);
	g_signal_emit_by_name(window, "close-request", &handled);
	g_assert_cmpint(handled, ==, expected);
	gtk_window_destroy(GTK_WINDOW(window));
}

int main(void)
{
	adw_init();
	Flow flow = { .pages = pages, .n = G_N_ELEMENTS(pages) };
	gboolean progress_found = FALSE, done_found = FALSE;
	for (guint i = 0; i < flow.n; i++) {
		flow.at = i;
		gboolean progress = g_str_equal(pages[i].id, "progress");
		gboolean done = g_str_equal(pages[i].id, "done");
		if (progress || done) {
			g_assert_cmpstr(pages[i].next, ==, "");
			progress_found |= progress;
			done_found |= done;
		}

		/* Only installation progress prevents closing the installer. */
		flow.assistant = FALSE;
		check_close(&flow, progress);

		/* The first-start assistant continues to prevent all closing. */
		flow.assistant = TRUE;
		check_close(&flow, TRUE);
	}
	g_assert_true(progress_found);
	g_assert_true(done_found);
	g_print("ok\n");
	return 0;
}
