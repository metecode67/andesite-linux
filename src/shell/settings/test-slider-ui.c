/* Exercise row_slider() and Display brightness with real scales and a fixture. */
#include "settings.h"
#include <math.h>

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

/* --- Display brightness fixture: real GtkScale, fake Backlight service -------- */

#define MAX_BRIGHTNESS_CALLS 64

static GtkWidget *backlight_scale;
static gpointer backlight_data;
static AndesiteFunc backlight_notify;
static gboolean backlight_available = TRUE;
static double backlight_value = 0.5;
static int brightness_calls;
static double brightness_sent[MAX_BRIGHTNESS_CALLS];

gboolean fixture_get_bool(const char *iface, const char *property, gboolean fallback)
{
    if (g_str_equal(iface, "Backlight") && g_str_equal(property, "Available"))
        return backlight_available;
    return fallback;
}

double fixture_get_double(const char *iface, const char *property, double fallback)
{
    if (g_str_equal(iface, "Backlight") && g_str_equal(property, "Brightness"))
        return backlight_value;
    return fallback;
}

void fixture_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    if (g_str_equal(iface, "Backlight")) {
        backlight_scale = lifetime;
        backlight_notify = fn;
        backlight_data = data;
    }
    fn(data);
}

void fixture_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    (void)widget;
    (void)reason;
    g_assert_cmpstr(iface, ==, "Backlight");
    g_assert_cmpstr(method, ==, "SetBrightness");
    double value = 0;
    g_variant_get(params, "(d)", &value);
    g_variant_unref(g_variant_ref_sink(params));
    g_assert_cmpint(brightness_calls, <, MAX_BRIGHTNESS_CALLS);
    brightness_sent[brightness_calls++] = value;
}

static void reset_brightness_fixture(void)
{
    backlight_scale = NULL;
    backlight_data = NULL;
    backlight_notify = NULL;
    backlight_available = TRUE;
    backlight_value = 0.5;
    brightness_calls = 0;
    memset(brightness_sent, 0, sizeof brightness_sent);
}

static GtkWidget *display_window(void)
{
    reset_brightness_fixture();
    GtkWidget *window = gtk_window_new();
    gtk_window_set_default_size(GTK_WINDOW(window), 600, 500);
    gtk_window_set_child(GTK_WINDOW(window), page_display_new());
    gtk_window_present(GTK_WINDOW(window));
    pump(10);
    g_assert_nonnull(backlight_scale);
    return window;
}

static void notify_backlight(double value)
{
    backlight_value = value;
    g_assert_nonnull(backlight_notify);
    backlight_notify(backlight_data);
}

static void wait_brightness_calls(int count, unsigned milliseconds)
{
    gint64 deadline = g_get_monotonic_time() + milliseconds * 1000;
    while (brightness_calls < count) {
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        pump(5);
    }
}

static void test_brightness_rapid_changes(void)
{
    GtkWidget *window = display_window();
    GtkRange *scale = GTK_RANGE(backlight_scale);
    g_assert_cmpint(brightness_calls, ==, 0);

    for (int i = 0; i < 20; i++)
        gtk_range_set_value(scale, 0.20 + i * 0.03);
    g_assert_cmpint(brightness_calls, ==, 0);
    wait_brightness_calls(1, 3000);
    pump(150);
    g_assert_cmpint(brightness_calls, ==, 1);
    g_assert_cmpfloat_with_epsilon(brightness_sent[0], 0.77, 0.0001);
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 0.77, 0.0001);
    gtk_window_destroy(GTK_WINDOW(window));
    pump(30);
}

static void test_brightness_echo_and_external(void)
{
    GtkWidget *window = display_window();
    GtkRange *scale = GTK_RANGE(backlight_scale);

    /* First value is sent; then a newer local value waits for the timer. */
    gtk_range_set_value(scale, 0.45);
    wait_brightness_calls(1, 3000);
    g_assert_cmpfloat_with_epsilon(brightness_sent[0], 0.45, 0.0001);
    gtk_range_set_value(scale, 0.77);
    g_assert_cmpint(brightness_calls, ==, 1);

    /* A delayed echo of our own earlier SetBrightness must not cancel .77. */
    notify_backlight(0.45);
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 0.77, 0.0001);
    wait_brightness_calls(2, 3000);
    g_assert_cmpint(brightness_calls, ==, 2);
    g_assert_cmpfloat_with_epsilon(brightness_sent[1], 0.77, 0.0001);

    /* A real external change cancels a queued local value and moves the scale. */
    gtk_range_set_value(scale, 0.88);
    notify_backlight(0.33);
    pump(150);
    g_assert_cmpint(brightness_calls, ==, 2);
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 0.33, 0.0001);
    gtk_window_destroy(GTK_WINDOW(window));
    pump(30);
}

static void test_brightness_rate_bound(void)
{
    GtkWidget *window = display_window();
    GtkRange *scale = GTK_RANGE(backlight_scale);
    double final_value = 0;
    for (int i = 0; i < 15; i++) {
        final_value = 0.20 + i * 0.03;
        gtk_range_set_value(scale, final_value);
        pump(20);
    }
    /* A long drag must send while moving, not only after the final pause. */
    g_assert_cmpint(brightness_calls, >=, 2);
    g_assert_cmpint(brightness_calls, <, 15);
    gint64 deadline = g_get_monotonic_time() + 3 * G_USEC_PER_SEC;
    while (brightness_calls == 0 || fabs(brightness_sent[brightness_calls - 1] - final_value) > 0.0001) {
        g_assert_cmpint(g_get_monotonic_time(), <, deadline);
        pump(5);
    }
    int calls = brightness_calls;
    pump(150);
    g_assert_cmpint(brightness_calls, ==, calls);
    gtk_window_destroy(GTK_WINDOW(window));
    pump(30);
}

static void test_brightness_close_flushes(void)
{
    GtkWidget *window = display_window();
    GtkRange *scale = GTK_RANGE(backlight_scale);

    gtk_range_set_value(scale, 0.67);
    g_assert_cmpint(brightness_calls, ==, 0);
    gtk_window_destroy(GTK_WINDOW(window));
    pump(30);
    g_assert_cmpint(brightness_calls, ==, 1);
    g_assert_cmpfloat_with_epsilon(brightness_sent[0], 0.67, 0.0001);
    pump(150);
    g_assert_cmpint(brightness_calls, ==, 1);
}

int main(int argc, char **argv)
{
    /* test-session provides a fresh HOME and XDG_CONFIG_HOME. */
    g_setenv("GSETTINGS_BACKEND", "keyfile", TRUE);
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/settings/sliders/keyfile", test_sliders);
    g_test_add_func("/settings/display/brightness-rapid", test_brightness_rapid_changes);
    g_test_add_func("/settings/display/brightness-echo-external", test_brightness_echo_and_external);
    g_test_add_func("/settings/display/brightness-rate", test_brightness_rate_bound);
    g_test_add_func("/settings/display/brightness-close", test_brightness_close_flushes);
    return g_test_run();
}
