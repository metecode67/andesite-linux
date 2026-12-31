/* Destroying a choice list before its deferred scroll fires must not touch freed memory,
 * while a list that stays open must still scroll the selected row into view. */
#include "setup.h"
#include <string.h>

static void chosen(Flow *flow, guint index)
{
	(void) flow;
	(void) index;
}

static void run_for(gint64 microseconds)
{
	gint64 end = g_get_monotonic_time() + microseconds;
	while (g_get_monotonic_time() < end) {
		while (g_main_context_iteration(NULL, FALSE))
			;
		g_usleep(1000);
	}
}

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

int main(int argc, char **argv)
{
	gtk_init();

	static const char *titles[101];
	static char labels[100][16];
	for (guint i = 0; i < 100; i++) {
		g_snprintf(labels[i], sizeof labels[i], "Item %u", i);
		titles[i] = labels[i];
	}
	Flow flow = { 0 };

	/* A selection schedules a 60 ms scroll. Destroy the list at once, and
	 * replace the pending source once, so nothing may run after the Choice
	 * is freed. */
	GtkWidget *window = gtk_window_new();
	gtk_window_set_default_size(GTK_WINDOW(window), 320, 180);
	GtkWidget *box = choice_list(&flow, titles, NULL, chosen);
	gtk_window_set_child(GTK_WINDOW(window), box);
	choice_list_select(box, 99);
	choice_list_select(box, 98);
	gtk_window_destroy(GTK_WINDOW(window));
	run_for(200 * G_TIME_SPAN_MILLISECOND);

	/* While the window stays open the deferred scroll still happens. */
	window = gtk_window_new();
	gtk_window_set_default_size(GTK_WINDOW(window), 320, 180);
	box = choice_list(&flow, titles, NULL, chosen);
	gtk_window_set_child(GTK_WINDOW(window), box);
	gtk_window_present(GTK_WINDOW(window));
	run_for(100 * G_TIME_SPAN_MILLISECOND);
	choice_list_select(box, 99);

	GtkWidget *view = find_widget(box, GTK_TYPE_LIST_VIEW);
	g_assert_nonnull(view);
	GtkWidget *scroll = find_widget(box, GTK_TYPE_SCROLLED_WINDOW);
	g_assert_nonnull(scroll);
	GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
	gint64 end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	while (gtk_adjustment_get_value(adjustment) <= 0 && g_get_monotonic_time() < end)
		run_for(10 * G_TIME_SPAN_MILLISECOND);
	g_assert_cmpfloat(gtk_adjustment_get_value(adjustment), >, 0.0);
	GtkSingleSelection *selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(view)));
	g_assert_cmpuint(gtk_single_selection_get_selected(selection), ==, 99);
	gtk_window_destroy(GTK_WINDOW(window));
	run_for(100 * G_TIME_SPAN_MILLISECOND);

	g_print("ok\n");
	return 0;
}
