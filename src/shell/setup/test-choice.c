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

/* Count actual production calls rather than assert a fragile time budget. */
static guint candidate_folds, query_folds;

char **__real_g_str_tokenize_and_fold(const char *text, const char *locale, char ***alternates);

char **__wrap_g_str_tokenize_and_fold(const char *text, const char *locale, char ***alternates)
{
	if (alternates)
		candidate_folds++;
	else
		query_folds++;
	return __real_g_str_tokenize_and_fold(text, locale, alternates);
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

static void check_search(GtkWidget *entry, GListModel *model,
                         const char *const *titles, const char *const *details, const char *query)
{
	gtk_editable_set_text(GTK_EDITABLE(entry), query);
	/* Exercise the normal handler immediately, without waiting for the
	 * search entry's debounce. The filter model is synchronous. */
	g_signal_emit_by_name(entry, "search-changed");
	guint count = 0;
	for (guint i = 0; titles[i]; i++) {
		g_autofree char *text = g_strconcat(titles[i], " ", details ? details[i] : "", NULL);
		for (char *p = text; *p; p++)
			if (*p == '_')
				*p = ' ';
		if (!g_str_match_string(query, text, TRUE))
			continue;
		g_autoptr(GObject) item = g_list_model_get_item(model, count++);
		g_assert_nonnull(item);
		g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(item, "index")), ==, i);
	}
	g_assert_cmpuint(g_list_model_get_n_items(model), ==, count);
}

static void check_search_cache(void)
{
	const char *titles[] = {
		"America/São_Paulo", "İstanbul", "Québec", "Québec", "English (US)",
		"Ελληνικά", "日本語", "foo", "SFO", "foo bar", "Frédéric", "Bar Foo Baz", "", NULL,
	};
	const char *details[] = {
		"UTC−03:00", "Türkiye", "Canada", "Canada", "Keyboard", "Greek",
		"Japanese", "US", "Airport", "Foo", "", "other", "", NULL,
	};
	const char *queries[] = {
		"a", "sao pa", "istan", "QuéB", "queb", "fréd", "fred",
		"foo", "foo baz", "Ελλ", "日本", "UTC", "Keyboard",
		"english key", "not present", "___", "🌍", "  ", "", NULL,
	};
	Flow flow = {0};
	g_autoptr(GtkWidget) box = g_object_ref_sink(choice_list(&flow, titles, details, chosen));
	GtkWidget *entry = find_widget(box, GTK_TYPE_SEARCH_ENTRY);
	GtkWidget *view = find_widget(box, GTK_TYPE_LIST_VIEW);
	g_assert_nonnull(entry);
	g_assert_nonnull(view);
	GListModel *model = G_LIST_MODEL(gtk_list_view_get_model(GTK_LIST_VIEW(view)));
	g_assert_cmpuint(candidate_folds, ==, 0); /* no work before searching */
	for (guint i = 0; queries[i]; i++) {
		guint before = query_folds;
		check_search(entry, model, titles, details, queries[i]);
		/* Each existing item is folded just once, no matter how often
		 * the query changes. The query is folded once per notification. */
		g_assert_cmpuint(candidate_folds, ==, G_N_ELEMENTS(titles) - 1);
		if (*queries[i]) {
			g_assert_cmpuint(query_folds, >, before);
			g_assert_cmpuint(query_folds, <=, before + 2);
		}
	}
	/* A new list must not reuse the prior model's cached words: this one
	 * has the same titles but no detail strings. */
	g_clear_object(&box);
	guint before = candidate_folds;
	box = g_object_ref_sink(choice_list(&flow, titles, NULL, chosen));
	entry = find_widget(box, GTK_TYPE_SEARCH_ENTRY);
	view = find_widget(box, GTK_TYPE_LIST_VIEW);
	model = G_LIST_MODEL(gtk_list_view_get_model(GTK_LIST_VIEW(view)));
	g_assert_cmpuint(candidate_folds, ==, before);
	check_search(entry, model, titles, NULL, "Keyboard");
	g_assert_cmpuint(candidate_folds, ==, before + G_N_ELEMENTS(titles) - 1);
	check_search(entry, model, titles, NULL, "sao pa");
	g_assert_cmpuint(candidate_folds, ==, before + G_N_ELEMENTS(titles) - 1);
}

static void check_filtered_select(void)
{
	const char *titles[] = { "Alpha", "Bravo", "Charlie", NULL };
	Flow flow = { 0 };
	guint before = chosen_count;
	g_autoptr(GtkWidget) box = g_object_ref_sink(choice_list(&flow, titles, NULL, chosen));
	GtkWidget *entry = find_widget(box, GTK_TYPE_SEARCH_ENTRY);
	GtkWidget *view = find_widget(box, GTK_TYPE_LIST_VIEW);
	g_assert_nonnull(entry);
	g_assert_nonnull(view);
	GtkSingleSelection *selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(view)));
	GListModel *model = G_LIST_MODEL(selection);

	/* Filtering hides Alpha; selecting its full index must find it anyway. */
	gtk_editable_set_text(GTK_EDITABLE(entry), "Bravo");
	g_signal_emit_by_name(entry, "search-changed");
	g_assert_cmpuint(g_list_model_get_n_items(model), ==, 1);
	g_autoptr(GObject) only = g_list_model_get_item(model, 0);
	g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(only, "index")), ==, 1);

	guint hidden_source = select_later(box, 0);
	g_assert_cmpuint(gtk_single_selection_get_selected(selection), ==, 0);
	GObject *selected = gtk_single_selection_get_selected_item(selection);
	g_assert_nonnull(selected);
	g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(selected, "index")), ==, 0);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "");
	g_assert_cmpuint(g_list_model_get_n_items(model), ==, 3);
	g_assert_cmpuint(chosen_count, ==, before);

	/* A visible match is selected at its filtered position, not its full index. */
	gtk_editable_set_text(GTK_EDITABLE(entry), "Charlie");
	g_signal_emit_by_name(entry, "search-changed");
	g_assert_cmpuint(g_list_model_get_n_items(model), ==, 1);
	guint visible_source = select_later(box, 2);
	g_assert_null(pending(hidden_source));
	g_assert_cmpuint(gtk_single_selection_get_selected(selection), ==, 0);
	selected = gtk_single_selection_get_selected_item(selection);
	g_assert_nonnull(selected);
	g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(selected, "index")), ==, 2);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "Charlie");
	g_assert_cmpuint(chosen_count, ==, before);

	g_clear_object(&box);
	g_assert_null(pending(visible_source));
}

static void iterate(void)
{
	g_main_context_iteration(NULL, FALSE);
	g_usleep(1000);
}

static void check_pending_filter(void)
{
	const char *titles[] = {"Alpha", "Bravo", "Charlie", NULL};
	Flow flow = {0};
	guint before = chosen_count;
	g_autoptr(GtkWidget) window = g_object_ref_sink(gtk_window_new());
	GtkWidget *box = choice_list(&flow, titles, NULL, chosen);
	gtk_window_set_child(GTK_WINDOW(window), box);
	gtk_window_present(GTK_WINDOW(window));
	GtkWidget *entry = find_widget(box, GTK_TYPE_SEARCH_ENTRY);
	GtkWidget *view = find_widget(box, GTK_TYPE_LIST_VIEW);
	GtkSingleSelection *selection = GTK_SINGLE_SELECTION(gtk_list_view_get_model(GTK_LIST_VIEW(view)));
	gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(entry), 200);

	/* GtkSearchEntry has not yet delivered its deferred search-changed.
	 * The selected default must survive that notification. */
	choice_list_select(box, 1);
	gtk_editable_set_text(GTK_EDITABLE(entry), "Charlie");
	g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(selection)), ==, 3);
	choice_list_select(box, 0);
	gint64 end = g_get_monotonic_time() + 350 * G_TIME_SPAN_MILLISECOND;
	while (g_get_monotonic_time() < end)
		iterate();
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "");
	g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(selection)), ==, 3);
	g_assert_cmpuint(gtk_single_selection_get_selected(selection), ==, 0);
	g_assert_cmpuint(chosen_count, ==, before);

	/* A matching pending query should remain, apply immediately, and
	 * only be folded once even when GTK later sends its notification. */
	gtk_editable_set_text(GTK_EDITABLE(entry), "Charlie");
	guint folds = query_folds;
	choice_list_select(box, G_MAXUINT); /* invalid selection must do nothing */
	g_assert_cmpuint(query_folds, ==, folds);
	g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(selection)), ==, 3);
	choice_list_select(box, 2);
	g_assert_cmpuint(query_folds, ==, folds + 1);
	g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(entry)), ==, "Charlie");
	g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(selection)), ==, 1);
	g_assert_cmpuint(gtk_single_selection_get_selected(selection), ==, 0);
	end = g_get_monotonic_time() + 350 * G_TIME_SPAN_MILLISECOND;
	while (g_get_monotonic_time() < end)
		iterate();
	g_assert_cmpuint(query_folds, ==, folds + 1);
	GObject *item = gtk_single_selection_get_selected_item(selection);
	g_assert_nonnull(item);
	g_assert_cmpuint(GPOINTER_TO_UINT(g_object_get_data(item, "index")), ==, 2);
	g_assert_cmpuint(chosen_count, ==, before);
	gtk_window_destroy(GTK_WINDOW(window));
}

int main(void)
{
	adw_init();
	check_search_cache();
	check_filtered_select();
	check_pending_filter();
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
