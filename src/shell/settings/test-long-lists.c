/* The time zone and keyboard layout lists are long system files. Opening their
 * dialogs returns at once, the files are parsed in a thread, and the views only
 * build the rows on screen. */
#include "settings.h"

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

static GtkWidget *find_title(GtkWidget *widget, const char *title)
{
    if (ADW_IS_PREFERENCES_ROW(widget) && g_strcmp0(adw_preferences_row_get_title(ADW_PREFERENCES_ROW(widget)), title) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_title(child, title);
        if (found)
            return found;
    }
    return NULL;
}

static GtkWidget *find_tooltip(GtkWidget *widget, const char *tip)
{
    if (GTK_IS_BUTTON(widget) && g_strcmp0(gtk_widget_get_tooltip_text(widget), tip) == 0)
        return widget;
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child; child = gtk_widget_get_next_sibling(child)) {
        GtkWidget *found = find_tooltip(child, tip);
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

static guint model_items(GtkWidget *view)
{
    return g_list_model_get_n_items(G_LIST_MODEL(gtk_list_view_get_model(GTK_LIST_VIEW(view))));
}

static gboolean wait_items(GtkWidget *view, guint minimum)
{
    gint64 end = g_get_monotonic_time() + 10 * G_TIME_SPAN_SECOND;
    while (model_items(view) < minimum && g_get_monotonic_time() < end) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    return model_items(view) >= minimum;
}

static void test_time_zone(void)
{
    if (!g_file_test("/usr/share/zoneinfo/tzdata.zi", G_FILE_TEST_EXISTS) &&
        !g_file_test("/usr/share/zoneinfo/zone1970.tab", G_FILE_TEST_EXISTS)) {
        g_test_skip("no time zone list installed");
        return;
    }
    GtkWidget *window = adw_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 500, 500);
    GtkWidget *page = page_time_new();
    adw_window_set_content(ADW_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    run_for(50 * G_TIME_SPAN_MILLISECOND);

    GtkWidget *row = find_title(page, "Time zone");
    g_assert_nonnull(row);
    gint64 start = g_get_monotonic_time();
    g_signal_emit_by_name(row, "activated");
    gint64 elapsed_us = g_get_monotonic_time() - start;
    g_assert_cmpfloat(elapsed_us / 1000.0, <, 100.0);

    GtkWidget *view = find_widget(window, GTK_TYPE_LIST_VIEW);
    g_assert_nonnull(view);
    g_assert_cmpuint(model_items(view), ==, 0); /* the worker cannot have answered before a main loop turn */
    g_assert_true(wait_items(view, 100));
    guint total = model_items(view);
    g_assert_cmpuint(total, >, 100);

    GtkWidget *search = find_widget(window, GTK_TYPE_SEARCH_ENTRY);
    g_assert_nonnull(search);
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(search), 0);
    gtk_editable_set_text(GTK_EDITABLE(search), "berlin");
    run_for(50 * G_TIME_SPAN_MILLISECOND);
    guint found = model_items(view);
    g_assert_cmpuint(found, >, 0);
    g_assert_cmpuint(found, <, total);
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(20 * G_TIME_SPAN_MILLISECOND);
}

static void test_keyboard(void)
{
    if (!g_file_test("/usr/share/X11/xkb/rules/evdev.lst", G_FILE_TEST_EXISTS)) {
        g_test_skip("no XKB rules installed");
        return;
    }
    GtkWidget *window = adw_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 500, 500);
    GtkWidget *page = page_input_new();
    adw_window_set_content(ADW_WINDOW(window), page);
    gtk_window_present(GTK_WINDOW(window));
    run_for(50 * G_TIME_SPAN_MILLISECOND);

    /* The system layout is named without loading the whole XKB list. */
    g_assert_nonnull(find_title(page, "English (US)"));
    GtkWidget *add = find_tooltip(page, "Add a layout");
    g_assert_nonnull(add);
    gint64 start = g_get_monotonic_time();
    g_signal_emit_by_name(add, "clicked");
    gint64 elapsed_us = g_get_monotonic_time() - start;
    g_assert_cmpfloat(elapsed_us / 1000.0, <, 100.0);

    GtkWidget *view = find_widget(window, GTK_TYPE_LIST_VIEW);
    g_assert_nonnull(view);
    g_assert_cmpuint(model_items(view), ==, 0);
    g_assert_true(wait_items(view, 100));
    guint total = model_items(view);
    g_assert_cmpuint(total, >, 100);

    GtkWidget *search = find_widget(window, GTK_TYPE_SEARCH_ENTRY);
    g_assert_nonnull(search);
    gtk_search_entry_set_search_delay(GTK_SEARCH_ENTRY(search), 0);
    gtk_editable_set_text(GTK_EDITABLE(search), "german");
    run_for(50 * G_TIME_SPAN_MILLISECOND);
    guint found = model_items(view);
    g_assert_cmpuint(found, >, 0);
    g_assert_cmpuint(found, <, total);

    g_signal_emit_by_name(view, "activate", 0);
    run_for(50 * G_TIME_SPAN_MILLISECOND);
    g_auto(GStrv) layouts = g_settings_get_strv(andesite_settings(), "keyboard-layouts");
    g_assert_nonnull(layouts[0]);
    g_assert_cmpstr(layouts[0], ==, "de");
    g_assert_null(layouts[1]);
    gtk_window_destroy(GTK_WINDOW(window));
    run_for(20 * G_TIME_SPAN_MILLISECOND);
}

static void test_keyboard_variant_title(void)
{
    if (!g_file_test("/usr/share/X11/xkb/rules/evdev.lst", G_FILE_TEST_EXISTS)) {
        g_test_skip("no XKB rules installed");
        return;
    }
    const char *want[] = { "us(intl)", NULL }, *none[] = { NULL };
    g_settings_set_strv(andesite_settings(), "keyboard-layouts", want);
    GtkWidget *window = adw_window_new();
    GtkWidget *page = page_input_new();
    adw_window_set_content(ADW_WINDOW(window), page);
    g_assert_nonnull(find_title(page, "English (US, intl., with dead keys)"));
    gtk_window_destroy(GTK_WINDOW(window));
    g_settings_set_strv(andesite_settings(), "keyboard-layouts", none);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/long-lists/time-zone", test_time_zone);
    g_test_add_func("/long-lists/keyboard", test_keyboard);
    g_test_add_func("/long-lists/keyboard-variant-title", test_keyboard_variant_title);
    return g_test_run();
}
