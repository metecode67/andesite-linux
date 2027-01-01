/* Check the actual deferred scroll sources without ever dispatching a
 * callback after its list has been destroyed. The visible-list case also
 * verifies the normal scroll and re-selection behavior in isolated GTK. */
#include "setup.h"

static guint last_source, scheduled, chosen_count;

guint __real_g_timeout_add(guint interval, GSourceFunc function, gpointer data);

guint __wrap_g_timeout_add(guint interval, GSourceFunc function, gpointer data)
{
	guint id = __real_g_timeout_add(interval, function, data);
	if (interval == 60) {
		last_source = id;
		scheduled++;
	}
	return id;
}

static GSource *pending(guint id)
{
	return g_main_context_find_source_by_id(g_main_context_default(), id);
}

static guint select_later(GtkWidget *box, guint index)
{
	guint before = scheduled;
	choice_list_select(box, index);
	g_assert_cmpuint(scheduled, ==, before + 1);
	g_assert_nonnull(pending(last_source));
	return last_source;
}

static void chosen(Flow *flow, guint index) { chosen_count++; }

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

static void iterate(void)
{
	g_main_context_iteration(NULL, FALSE);
	g_usleep(1000);
}

int main(void)
{
	adw_init();
	const char *titles[101] = {0};
	char labels[100][16];
	for (guint i = 0; i < 100; i++) {
		g_snprintf(labels[i], sizeof labels[i], "Item %u", i);
		titles[i] = labels[i];
	}

	Flow flow = {0};
	GtkWidget *box = g_object_ref_sink(choice_list(&flow, titles, NULL, chosen));

	/* No main-loop dispatch between these selections. Replacing and then
	 * freeing the list must synchronously remove each pending source. */
	guint first = select_later(box, 99);
	guint second = select_later(box, 98);
	g_assert_null(pending(first));
	g_object_unref(box);
	g_assert_null(pending(second));

	/* A list that stays open should still scroll to its selection. */
	g_autoptr(GtkWidget) window = g_object_ref_sink(gtk_window_new());
	gtk_window_set_default_size(GTK_WINDOW(window), 320, 180);
	box = g_object_ref_sink(choice_list(&flow, titles, NULL, chosen));
	gtk_window_set_child(GTK_WINDOW(window), box);
	gtk_window_present(GTK_WINDOW(window));

	GtkWidget *view = find_widget(box, GTK_TYPE_LIST_VIEW);
	GtkWidget *scroll = find_widget(box, GTK_TYPE_SCROLLED_WINDOW);
	g_assert_nonnull(view);
	g_assert_nonnull(scroll);
	GtkAdjustment *adjustment = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
	gint64 end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	while ((!gtk_widget_get_mapped(view) || gtk_adjustment_get_page_size(adjustment) <= 0) &&
	       g_get_monotonic_time() < end)
		iterate();
	g_assert_true(gtk_widget_get_mapped(view));
	g_assert_cmpfloat(gtk_adjustment_get_page_size(adjustment), >, 0.0);

	guint visible = select_later(box, 99);
	end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	while ((pending(visible) || gtk_adjustment_get_value(adjustment) <= 0) &&
	       g_get_monotonic_time() < end)
		iterate();
	g_assert_null(pending(visible));
	g_assert_cmpfloat(gtk_adjustment_get_value(adjustment), >, 0.0);
	GtkSingleSelection *selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(view)));
	g_assert_cmpuint(gtk_single_selection_get_selected(selection), ==, 99);

	/* A completed scroll no longer owns a source. Reschedule and let that
	 * source finish while the list remains live; no stale ID may be removed. */
	guint final = select_later(box, 0);
	g_assert_cmpuint(gtk_single_selection_get_selected(selection), ==, 0);
	end = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
	while (pending(final) && g_get_monotonic_time() < end)
		iterate();
	g_assert_null(pending(final));
	gtk_window_set_child(GTK_WINDOW(window), NULL);
	g_object_unref(box);
	gtk_window_destroy(GTK_WINDOW(window));
	g_assert_cmpuint(chosen_count, ==, 0);

	g_print("ok\n");
	return 0;
}
