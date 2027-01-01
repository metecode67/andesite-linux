/* Exercise the real search entry, sidebar, and page selection. The placeholder
 * pages only keep this test independent of hardware, accounts and services. */
#define main settings_program_main
#include "main.c"
#undef main

#define X(name) GtkWidget *page_##name##_new(void) { return gtk_label_new(#name); }
PAGES(X)
#undef X

static GtkEditable *editable(void) { return GTK_EDITABLE(app.search); }

static void press_return(void)
{
    /* The child GtkText emits activate for Return. Let GtkSearchEntry forward
     * it normally: do not flush the deferred search-changed signal ourselves. */
    GtkEditable *text = gtk_editable_get_delegate(editable());
    g_assert_true(GTK_IS_TEXT(text));
    g_signal_emit_by_name(text, "activate");
}

static void search_screen(void)
{
    gtk_editable_set_text(editable(), "screen");
    gint64 end = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    GtkListBoxRow *first = NULL;
    while (!(first = gtk_list_box_get_row_at_index(app.results, 0)) && g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_nonnull(first);
    g_assert_cmpstr(g_object_get_data(G_OBJECT(first), "page"), ==, "look");
}

static void append(const char *suffix)
{
    int pos = g_utf8_strlen(gtk_editable_get_text(editable()), -1);
    gtk_editable_insert_text(editable(), suffix, -1, &pos);
}

static void run_case(gconstpointer which)
{
    g_autoptr(AdwApplication) application = adw_application_new("org.andesite.TestSettingsReturn", G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(application), NULL, NULL));
    open_page(GTK_APPLICATION(application), "about");
    gtk_widget_grab_focus(GTK_WIDGET(app.search));
    const char *page = "about", *query = "";
    if (g_str_equal(which, "first")) {
        /* A fresh entry has no results yet. */
        gtk_editable_set_text(editable(), "password");
        press_return();
        page = "users";
    } else if (g_str_equal(which, "changed")) {
        search_screen();
        append(" lock sleep");
        press_return();
        page = "power";
    } else if (g_str_equal(which, "no-match")) {
        search_screen();
        append(" qqqx");
        press_return();
        query = "screen qqqx";
    } else if (g_str_equal(which, "keyword")) {
        gtk_editable_set_text(editable(), "narrator");
        press_return();
        page = "look";
    } else {
        search_screen();
        GtkListBoxRow *row = gtk_list_box_get_row_at_index(app.results, 1);
        g_assert_nonnull(row);
        g_signal_emit_by_name(app.results, "row-activated", row);
        page = "notifications"; /* Not the highest-ranked row: respect the clicked result. */
    }
    g_assert_cmpstr(gtk_stack_get_visible_child_name(app.stack), ==, page);
    g_assert_cmpstr(gtk_editable_get_text(editable()), ==, query);
    gtk_window_destroy(GTK_WINDOW(app.window));
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_data_func("/settings/search-return/fresh-query", "first", run_case);
    g_test_add_data_func("/settings/search-return/refined-query", "changed", run_case);
    g_test_add_data_func("/settings/search-return/no-match", "no-match", run_case);
    g_test_add_data_func("/settings/search-return/keyword", "keyword", run_case);
    g_test_add_data_func("/settings/search-return/second-row", "clicked", run_case);
    return g_test_run();
}
