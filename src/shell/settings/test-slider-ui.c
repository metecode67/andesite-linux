/* Exercise row_slider() with real scales and the distro's keyfile backend. */
#include "settings.h"

static GtkRange *find_scale(GtkWidget *widget)
{
    if (GTK_IS_SCALE(widget))
        return GTK_RANGE(widget);
    for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
         child = gtk_widget_get_next_sibling(child)) {
        GtkRange *found = find_scale(child);
        if (found)
            return found;
    }
    return NULL;
}

static void pump(unsigned milliseconds)
{
    gint64 end = g_get_monotonic_time() + milliseconds * 1000;
    do {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        if (milliseconds)
            g_usleep(1000);
    } while (g_get_monotonic_time() < end);
}

static void count_change(GSettings *settings, const char *key, int *count)
{
    (*count)++;
}

static void test_sliders(void)
{
    GSettings *settings = andesite_settings();
    g_autoptr(GSettings) other = g_settings_new("org.andesite.desktop");
    g_settings_reset(settings, "dock-size");
    g_settings_reset(settings, "text-scale");

    GtkWidget *window = gtk_window_new();
    AdwPreferencesPage *page = page_new();
    AdwPreferencesGroup *group = group_new(page, "Sliders", NULL);
    GtkRange *size = find_scale(row_slider(group, "Size", NULL, "dock-size", 32, 80, 4, NULL, NULL));
    GtkRange *text = find_scale(row_slider(group, "Text size", NULL, "text-scale", 0.75, 2.0, 0.05, NULL, NULL));
    g_assert_nonnull(size);
    g_assert_nonnull(text);
    gtk_window_set_child(GTK_WINDOW(window), GTK_WIDGET(page));
    gtk_window_present(GTK_WINDOW(window));
    pump(5);
    g_assert_cmpfloat(gtk_range_get_value(size), ==, 48);
    g_assert_cmpfloat(gtk_range_get_value(text), ==, 1.0);

    int size_changes = 0, text_changes = 0;
    gulong size_handler = g_signal_connect(settings, "changed::dock-size", G_CALLBACK(count_change), &size_changes);
    gulong text_handler = g_signal_connect(settings, "changed::text-scale", G_CALLBACK(count_change), &text_changes);
    for (int i = 0; i < 20; i++) {
        gtk_range_set_value(size, 50 + i);
        gtk_range_set_value(text, 0.80 + i * 0.05);
    }
    g_assert_cmpint(size_changes, ==, 0);
    g_assert_cmpint(text_changes, ==, 0);
    gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (!size_changes || !text_changes) {
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        pump(5);
    }
    pump(150);
    g_assert_cmpint(size_changes, ==, 1);
    g_assert_cmpint(text_changes, ==, 1);
    g_assert_cmpint(g_settings_get_int(other, "dock-size"), ==, 69);
    g_assert_cmpfloat_with_epsilon(g_settings_get_double(other, "text-scale"), 1.75, 0.00001);

    /* An edit from another settings object must cancel a queued local edit. */
    gtk_range_set_value(size, 70);
    g_assert_true(g_settings_set_int(other, "dock-size", 35));
    pump(150);
    g_assert_cmpfloat(gtk_range_get_value(size), ==, 35);
    g_assert_cmpint(g_settings_get_int(settings, "dock-size"), ==, 35);

    /* Destroy the actual window before timers can fire. */
    gtk_range_set_value(size, 76);
    gtk_range_set_value(text, 1.35);
    gtk_window_destroy(GTK_WINDOW(window));
    pump(0);
    g_assert_cmpint(g_settings_get_int(other, "dock-size"), ==, 76);
    g_assert_cmpfloat_with_epsilon(g_settings_get_double(other, "text-scale"), 1.35, 0.00001);
    g_signal_handler_disconnect(settings, size_handler);
    g_signal_handler_disconnect(settings, text_handler);
}

int main(int argc, char **argv)
{
    /* test-session provides a fresh HOME and XDG_CONFIG_HOME. */
    g_setenv("GSETTINGS_BACKEND", "keyfile", TRUE);
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/settings/sliders/keyfile", test_sliders);
    return g_test_run();
}
