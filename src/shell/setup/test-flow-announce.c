/* The first setup page is built before the window is shown. Its announcement
 * must wait until the window is mapped, while later page changes announce at once. */
#include "setup.h"

static char *said;
static int says;
static int unmapped_says;

void __wrap_andesite_say(gpointer widget, const char *text)
{
	says++;
	if (!gtk_widget_get_mapped(GTK_WIDGET(widget))) {
		unmapped_says++;
		return;
	}
	g_free(said);
	said = g_strdup(text);
}

static GtkWidget *first_page(Flow *flow) { return gtk_label_new("first"); }
static GtkWidget *second_page(Flow *flow) { return gtk_label_new("second"); }

/* install_enter() can call flow_go() synchronously when its subprocess fails
 * to start. Use only a harmless dummy page to exercise that ordering. */
static void return_to_second(Flow *flow) { flow_go(flow, 1); }

static void span_loop(int milliseconds)
{
	gint64 end = g_get_monotonic_time() + milliseconds * G_TIME_SPAN_MILLISECOND;
	while (g_get_monotonic_time() < end) {
		while (g_main_context_iteration(NULL, FALSE)) {}
		g_usleep(1000);
	}
}

static void present(Flow *f)
{
	gtk_window_present(f->window);
	gint64 deadline = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
	while (!gtk_widget_get_mapped(GTK_WIDGET(f->window)) && g_get_monotonic_time() < deadline)
		span_loop(10);
	g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(f->window)));
}

int main(void)
{
	adw_init();
	g_autoptr(AdwApplication) app = adw_application_new("org.andesite.FixtureFlow", G_APPLICATION_NON_UNIQUE);
	g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
	static const FlowPage pages[] = {
		{ .id = "one", .title = "First page", .lead = "Choose a language", .build = first_page },
		{ .id = "two", .title = "Second page", .lead = "Choose a keyboard", .build = second_page },
		{ .id = "return", .title = "Transient page", .build = first_page, .enter = return_to_second },
	};
	Flow *f = flow_new(GTK_APPLICATION(app), pages, G_N_ELEMENTS(pages), FALSE);
	gtk_window_set_title(f->window, "Fixture");
	g_assert_cmpint(says, ==, 0);
	g_assert_cmpint(unmapped_says, ==, 0);
	g_assert_null(said);
	present(f);
	g_assert_cmpint(unmapped_says, ==, 0);
	g_assert_nonnull(said);
	g_assert_cmpstr(said, ==, "First page. Choose a language");
	g_assert_cmpint(says, ==, 1);

	g_clear_pointer(&said, g_free);
	flow_next(f);
	g_assert_cmpint(says, ==, 2);
	g_assert_cmpstr(said, ==, "Second page. Choose a keyboard");
	g_clear_pointer(&said, g_free);
	/* The actual current page, not the transient one, is announced. */
	flow_go(f, 2);
	g_assert_cmpuint(f->at, ==, 1);
	g_assert_cmpint(says, ==, 3);
	g_assert_cmpstr(said, ==, "Second page. Choose a keyboard");

	/* Changing pages while hidden only keeps the latest announcement. */
	gtk_widget_set_visible(GTK_WIDGET(f->window), FALSE);
	flow_go(f, 0);
	flow_go(f, 2);
	g_assert_cmpuint(f->at, ==, 1);
	g_assert_cmpint(says, ==, 3);
	present(f);
	g_assert_cmpint(says, ==, 4);
	g_assert_cmpstr(said, ==, "Second page. Choose a keyboard");
	gtk_widget_set_visible(GTK_WIDGET(f->window), FALSE);
	present(f);
	g_assert_cmpint(says, ==, 4);
	g_assert_cmpint(unmapped_says, ==, 0);
	g_clear_pointer(&said, g_free);

	gtk_window_destroy(f->window);
	span_loop(20);

	/* A pre-map redirect should also make the final page the first one spoken. */
	f = flow_new(GTK_APPLICATION(app), pages, G_N_ELEMENTS(pages), FALSE);
	flow_go(f, 2);
	g_assert_cmpint(says, ==, 4);
	g_assert_cmpuint(f->at, ==, 1);
	present(f);
	g_assert_cmpint(says, ==, 5);
	g_assert_cmpstr(said, ==, "Second page. Choose a keyboard");
	g_clear_pointer(&said, g_free);
	gtk_window_destroy(f->window);
	/* A cancelled pre-map window never speaks. */
	f = flow_new(GTK_APPLICATION(app), pages, G_N_ELEMENTS(pages), FALSE);
	gtk_window_destroy(f->window);
	span_loop(20);
	g_assert_cmpint(says, ==, 5);
	g_assert_cmpint(unmapped_says, ==, 0);
	g_assert_null(said);
	g_print("ok\n");
	return 0;
}
