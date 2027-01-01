/* The time zone page reads a zone file for every city; that must happen off the
 * main loop so the page opens at once and stays responsive. */
#include "setup.h"
#include "account-names.h"
#include <glib/gi18n.h>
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

static guint zone_count(GtkWidget *box)
{
	GtkWidget *view = find_widget(box, GTK_TYPE_LIST_VIEW);
	if (!view)
		return 0;
	GtkSelectionModel *model = gtk_list_view_get_model(GTK_LIST_VIEW(view));
	return model ? g_list_model_get_n_items(G_LIST_MODEL(model)) : 0;
}

static gboolean loaded(Flow *f, GtkWidget *box, guint expected)
{
	return zone_count(box) == expected && f->a.timezone && g_str_equal(f->a.timezone, "America/New_York");
}

static GtkWidget *summary_label(Flow *f) { return gtk_label_new(NULL); }

static void show_summary(Flow *f)
{
	GtkWidget *label = gtk_stack_get_child_by_name(GTK_STACK(f->stack), "summary");
	gtk_label_set_text(GTK_LABEL(label), f->a.timezone);
}

static const FlowPage test_pages[] = {
	{ .id = "timezone", .title = "Time zone", .build = page_timezone, .enter = page_timezone_enter },
	{ .id = "summary", .title = "Ready to install", .build = summary_label, .enter = show_summary },
};

static char *write_zone_tab(void)
{
	g_autofree char *dir = g_dir_make_tmp("andesite-zones-XXXXXX", NULL);
	g_assert_nonnull(dir);
	g_autofree char *path = g_build_filename(dir, "zone.tab", NULL);
	GString *tab = g_string_new("# many cities with a slow zone list\n");
	for (guint i = 0; i < 4000; i++)
		g_string_append(tab, "US\t+404251-0740023\tAmerica/New_York\tEastern\n");
	g_assert_true(g_file_set_contents(path, tab->str, -1, NULL));
	g_string_free(tab, TRUE);
	g_setenv("ANDESITE_ZONEINFO_TAB", path, TRUE);
	return g_steal_pointer(&dir);
}

static void remove_zone_tab(char *dir)
{
	g_autofree char *path = g_build_filename(dir, "zone.tab", NULL);
	g_unlink(path);
	g_rmdir(dir);
	g_free(dir);
}

/* A fresh process is needed because the zone list is cached in static state. */
static int run_late_timezone_test(gboolean leave)
{
	adw_init();
	char *dir = write_zone_tab();
	g_autoptr(AdwApplication) app = adw_application_new(NULL, G_APPLICATION_NON_UNIQUE);
	g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
	Flow *f = flow_new(GTK_APPLICATION(app), test_pages, G_N_ELEMENTS(test_pages), FALSE);
	GtkWidget *box = gtk_stack_get_child_by_name(GTK_STACK(f->stack), "timezone");
	gtk_window_present(f->window);
	g_assert_cmpstr(f->a.timezone, ==, "UTC");
	g_assert_null(find_widget(box, GTK_TYPE_LIST_VIEW));
	/* No main-loop turn has dispatched the worker's result yet. */
	if (leave)
		g_signal_emit_by_name(f->next, "clicked");
	else
		gtk_widget_set_visible(GTK_WIDGET(f->window), FALSE);

	gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
	while (find_widget(box, GTK_TYPE_SPINNER) && g_get_monotonic_time() < end) {
		g_main_context_iteration(NULL, FALSE);
		g_usleep(1000);
	}
	g_assert_null(find_widget(box, GTK_TYPE_SPINNER)); /* parsed catalogue was accepted */
	g_assert_null(find_widget(box, GTK_TYPE_LIST_VIEW));
	g_assert_cmpstr(f->a.timezone, ==, "UTC");
	if (leave) {
		GtkWidget *summary = gtk_stack_get_visible_child(GTK_STACK(f->stack));
		g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(summary)), ==, "UTC");
		g_signal_emit_by_name(f->back, "clicked");
	} else
		gtk_window_present(f->window);
	end = g_get_monotonic_time() + 5 * G_TIME_SPAN_SECOND;
	while (!loaded(f, box, 4001) && g_get_monotonic_time() < end)
		run_for(1000);
	g_assert_true(loaded(f, box, 4001));
	/* An explicit choice survives a second Next/Back. */
	GtkListView *view = GTK_LIST_VIEW(find_widget(box, GTK_TYPE_LIST_VIEW));
	GtkSingleSelection *sel = GTK_SINGLE_SELECTION(gtk_list_view_get_model(view));
	gtk_single_selection_set_selected(sel, 4000); /* UTC is after New York */
	g_assert_cmpstr(f->a.timezone, ==, "UTC");
	g_signal_emit_by_name(f->next, "clicked");
	g_signal_emit_by_name(f->back, "clicked");
	g_assert_cmpstr(f->a.timezone, ==, "UTC");
	g_assert_cmpuint(gtk_single_selection_get_selected(sel), ==, 4000);
	gtk_window_destroy(f->window);
	remove_zone_tab(dir);
	return 0;
}

/* Only this test binary redirects the snapshot loader. Production callers
 * still read their own local system databases; fixtures never touch them. */
static const char *fixture_passwd, *fixture_group;
AccountNames *__real_account_names_read(const char *passwd_path, const char *group_path);

AccountNames *__wrap_account_names_read(const char *passwd_path, const char *group_path)
{
	g_assert_cmpstr(passwd_path, ==, "/etc/passwd");
	g_assert_cmpstr(group_path, ==, "/etc/group");
	return __real_account_names_read(fixture_passwd, fixture_group);
}

static void collect_entry_rows(GtkWidget *widget, GPtrArray *rows)
{
	if (G_TYPE_CHECK_INSTANCE_TYPE(widget, ADW_TYPE_ENTRY_ROW))
		g_ptr_array_add(rows, widget);
	for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child))
		collect_entry_rows(child, rows);
}

static GtkWidget *find_account_note(GtkWidget *widget)
{
	if (GTK_IS_LABEL(widget) && gtk_widget_has_css_class(widget, "warning"))
		return widget;
	for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
		GtkWidget *found = find_account_note(child);
		if (found)
			return found;
	}
	return NULL;
}

static void test_account_names(void)
{
	g_autofree char *dir = g_dir_make_tmp("andesite-account-ui-XXXXXX", NULL);
	g_assert_nonnull(dir);
	g_autofree char *passwd = g_build_filename(dir, "passwd", NULL), *group = g_build_filename(dir, "group", NULL);
	fixture_passwd = passwd;
	fixture_group = group;
	g_assert_true(g_file_set_contents(passwd, "root:x:0:0::/root:/bin/bash\nmessagebus:x:12:12::/:/bin/false\n", -1, NULL));
	g_assert_true(g_file_set_contents(group, "root:x:0:\nwheel:x:10:\n", -1, NULL));

	g_autoptr(GtkWidget) next = g_object_ref_sink(gtk_button_new());
	Flow f = { .assistant = TRUE, .next = next };
	g_autoptr(GtkWidget) window = g_object_ref_sink(gtk_window_new());
	GtkWidget *page = page_account(&f);
	gtk_window_set_child(GTK_WINDOW(window), page);
	page_account_enter(&f);
	g_autoptr(GPtrArray) rows = g_ptr_array_new();
	collect_entry_rows(page, rows);
	g_assert_cmpuint(rows->len, ==, 5);
	GtkEditable *full = rows->pdata[0], *user = rows->pdata[1], *pass = rows->pdata[2], *again = rows->pdata[3];
	GtkWidget *note = find_account_note(page);
	g_assert_nonnull(note);
	gtk_editable_set_text(full, "Ada Lovelace");
	gtk_editable_set_text(pass, "fixture");
	gtk_editable_set_text(again, "fixture");

	const char *taken[] = { "messagebus", "wheel", "greeter" };
	for (guint i = 0; i < G_N_ELEMENTS(taken); i++) {
		gtk_editable_set_text(user, taken[i]);
		g_assert_false(gtk_widget_get_sensitive(next));
		g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(note)), ==,
				_("This account name is already in use or reserved. Choose another name."));
	}
	gtk_editable_set_text(user, "bad:name");
	g_assert_false(gtk_widget_get_sensitive(next));
	gtk_editable_set_text(user, "andesite-fresh");
	g_assert_true(gtk_widget_get_sensitive(next));

	/* The local snapshot is refreshed on returning to the page. */
	g_assert_true(g_file_set_contents(group, "root:x:0:\nandesite-fresh:x:10:\n", -1, NULL));
	page_account_enter(&f);
	g_assert_false(gtk_widget_get_sensitive(next));
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(note)), ==,
			_("This account name is already in use or reserved. Choose another name."));
	g_assert_cmpint(g_unlink(group), ==, 0);
	gtk_editable_set_text(user, "another-fresh");
	page_account_enter(&f);
	g_assert_false(gtk_widget_get_sensitive(next));
	g_assert_cmpstr(gtk_label_get_text(GTK_LABEL(note)), ==, _("Could not check account names. Go back and try again."));
	g_assert_true(g_file_set_contents(group, "root:x:0:\n", -1, NULL));
	page_account_enter(&f);
	g_assert_true(gtk_widget_get_sensitive(next));

	gtk_window_destroy(GTK_WINDOW(window));
	fixture_passwd = fixture_group = NULL;
	g_assert_cmpint(g_unlink(passwd), ==, 0);
	g_assert_cmpint(g_unlink(group), ==, 0);
	g_assert_cmpint(g_rmdir(dir), ==, 0);
}

int main(int argc, char **argv)
{
	if (argc == 2 && g_str_equal(argv[1], "--leave"))
		return run_late_timezone_test(TRUE);
	if (argc == 2 && g_str_equal(argv[1], "--unmap"))
		return run_late_timezone_test(FALSE);

	adw_init();

	char *dir = write_zone_tab();
	g_autoptr(GCancellable) cancel = g_cancellable_new();
	Flow f = {
		.assistant = TRUE, .cancel = cancel,
		.pages = test_pages, .n = G_N_ELEMENTS(test_pages), .at = 0,
		.a.language = g_strdup("en_US.UTF-8"),
	};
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
	remove_zone_tab(dir);
	g_free(f.a.language);

	test_account_names();

	g_print("ok\n");
	return 0;
}
