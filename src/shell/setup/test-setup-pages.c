/* The time zone page reads a zone file for every city; that must happen off the
 * main loop so the page opens at once and stays responsive. */
#include "setup.h"
#include <glib/gstdio.h>

static GtkWidget *find_widget(GtkWidget *widget, GType type)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE(widget, type))
		return widget;
	for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
		GtkWidget *found = find_widget(child, type);
		if (found)
			return found;
	}
	return NULL;
}

static void run_for(gint64 microseconds)
{
	gint64 end = g_get_monotonic_time() + microseconds;
	while (g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
}

static gboolean loaded(Flow *f, GtkWidget *box, guint expected)
{
	GtkWidget *view = find_widget(box, GTK_TYPE_LIST_VIEW);
	if (!view)
		return FALSE;
	GtkSelectionModel *model = gtk_list_view_get_model(GTK_LIST_VIEW(view));
	return g_list_model_get_n_items(G_LIST_MODEL(model)) == expected && f->a.timezone && g_str_equal(f->a.timezone, "America/New_York");
}

int main(int argc, char **argv)
{
	gtk_init();

	g_autofree char *dir = g_dir_make_tmp("andesite-zones-XXXXXX", NULL);
	g_assert_nonnull(dir);
	g_autofree char *path = g_build_filename(dir, "zone.tab", NULL);
	GString *tab = g_string_new("# many cities with a slow zone list\n");
	for (guint i = 0; i < 4000; i++)
		g_string_append(tab, "US\t+404251-0740023\tAmerica/New_York\tEastern\n");
	g_assert_true(g_file_set_contents(path, tab->str, -1, NULL));
	g_string_free(tab, TRUE);
	g_setenv("ANDESITE_ZONEINFO_TAB", path, TRUE);

	g_autoptr(GCancellable) cancel = g_cancellable_new();
	Flow f = { .assistant = TRUE, .cancel = cancel, .a.language = g_strdup("en_US.UTF-8") };
	GtkWidget *window = gtk_window_new(), *box;
	gtk_window_set_default_size(GTK_WINDOW(window), 500, 400);

	gint64 start = g_get_monotonic_time();
	box = page_timezone(&f);
	page_timezone_enter(&f);
	gint64 elapsed_us = g_get_monotonic_time() - start;
	g_assert_cmpfloat(elapsed_us / 1000.0, <, 50.0);
	g_assert_true(g_str_equal(f.a.timezone, "UTC"));
	g_assert_null(find_widget(box, GTK_TYPE_LIST_VIEW));
	gtk_window_set_child(GTK_WINDOW(window), box);
	gtk_window_present(GTK_WINDOW(window));

	gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
	while (!loaded(&f, box, 4001) && g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	g_assert_true(loaded(&f, box, 4001));
	/* Let the selection's deferred scroll run before the window goes away. */
	run_for(100 * G_TIME_SPAN_MILLISECOND);

	g_cancellable_cancel(cancel);
	gtk_window_destroy(GTK_WINDOW(window));
	g_unlink(path);
	g_rmdir(dir);
	g_free(f.a.language);
	g_print("ok\n");
	return 0;
}
