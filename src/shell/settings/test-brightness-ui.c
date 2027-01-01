/* Production Display page, GtkScale, timers and widget lifetime. Only the
 * Backlight service is replaced; never read or write a real backlight. */
#include "settings.h"

static GtkRange *scale;
static GtkWindow *window;
static AndesiteFunc update;
static gpointer watched;
static gboolean available;
static double reported, last;
static unsigned calls;

gboolean fixture_bool(const char *iface, const char *prop, gboolean fallback)
{
    g_assert_cmpstr(iface, ==, "Backlight");
    g_assert_cmpstr(prop, ==, "Available");
    return available;
}

double fixture_double(const char *iface, const char *prop, double fallback)
{
    g_assert_cmpstr(iface, ==, "Backlight");
    g_assert_cmpstr(prop, ==, "Brightness");
    return reported;
}

void fixture_watch(const char *iface, gpointer lifetime, AndesiteFunc fn, gpointer data)
{
    g_assert_cmpstr(iface, ==, "Backlight");
    g_assert_true(GTK_IS_SCALE(lifetime));
    scale = GTK_RANGE(lifetime);
    watched = data;
    update = fn;
    fn(data);
}

void fixture_run(GtkWidget *widget, const char *iface, const char *method, GVariant *params, const char *reason)
{
    g_assert_true(widget == GTK_WIDGET(scale));
    g_assert_cmpstr(iface, ==, "Backlight");
    g_assert_cmpstr(method, ==, "SetBrightness");
    g_variant_get(params, "(d)", &last);
    g_variant_unref(g_variant_ref_sink(params));
    calls++;
}

static void pump(unsigned ms)
{
    gint64 until = g_get_monotonic_time() + (gint64)ms * 1000;
    do {
        while (g_main_context_iteration(NULL, FALSE))
            ;
        g_usleep(1000);
    } while (g_get_monotonic_time() < until);
}

static void open_page(void)
{
    calls = 0;
    available = TRUE;
    reported = 0.1;
    last = 0;
    window = GTK_WINDOW(gtk_window_new());
    gtk_window_set_child(window, page_display_new());
    gtk_window_present(window);
    pump(40);
    g_assert_true(gtk_widget_get_mapped(GTK_WIDGET(scale)));
    g_assert_cmpuint(calls, ==, 0);
}

static void notify(double value)
{
    reported = value;
    update(watched);
}

static void test_burst(void)
{
    open_page();
    for (int i = 1; i <= 50; i++)
        gtk_range_set_value(scale, 0.1 + i / 100.);
    pump(180);
    g_test_message("50 changes: %u writes, final %.2f", calls, last);
    g_assert_cmpuint(calls, ==, 1);
    g_assert_cmpfloat_with_epsilon(last, 0.60, 1e-9);
    gtk_window_destroy(window);
}

static void test_sustained(void)
{
    open_page();
    for (int i = 1; i <= 36; i++) {
        gtk_range_set_value(scale, 0.1 + i / 100.);
        if (i != 36)
            pump(12);
    }
    unsigned during = calls;
    pump(200);
    g_test_message("36 paced changes: %u writes before release, %u total, final %.2f", during, calls, last);
    g_assert_cmpuint(during, >, 0);
    g_assert_cmpuint(calls, <, 36);
    g_assert_cmpfloat_with_epsilon(last, 0.46, 1e-9);
    gtk_window_destroy(window);
}

static void test_delayed_readback(gconstpointer data)
{
    open_page();
    gtk_range_set_value(scale, 0.50);
    pump(180);
    g_assert_cmpuint(calls, ==, 1);
    gtk_range_set_value(scale, 0.72);
    g_signal_emit_by_name(scale, "move-slider", GTK_SCROLL_STEP_FORWARD);
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 0.77, 1e-9);
    /* The service can report 4/7 for a .50 request on a coarse device. */
    notify(data ? 4. / 7 : 0.50);
    double shown = gtk_range_get_value(scale);
    pump(180);
    g_test_message("after first readback: shown %.3f; %u writes; final %.2f", shown, calls, last);
    g_assert_cmpfloat_with_epsilon(shown, 0.77, 1e-9);
    g_assert_cmpuint(calls, ==, 2);
    g_assert_cmpfloat_with_epsilon(last, 0.77, 1e-9);
    notify(5. / 7);
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 5. / 7, 1e-9);
    gtk_window_destroy(window);
}

static void test_external(void)
{
    open_page();
    gtk_range_set_value(scale, 0.88);
    notify(0.10); /* unchanged cached snapshot, not a brightness change */
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 0.88, 1e-9);
    notify(0.42); /* real external change, no earlier local write in flight */
    pump(180);
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 0.42, 1e-9);
    g_assert_cmpuint(calls, ==, 0);
    gtk_window_destroy(window);
}

static void test_close(void)
{
    open_page();
    g_autoptr(GtkRange) retained = g_object_ref(scale);
    gtk_range_set_value(scale, 0.73);
    gtk_window_destroy(window);
    unsigned at_close = calls;
    notify(0.73); /* An accessibility client can retain the scale after its row is gone. */
    pump(180);
    g_test_message("immediately after close: %u writes; after timeout: %u", at_close, calls);
    g_assert_cmpuint(at_close, ==, 1);
    g_assert_cmpuint(calls, ==, 1);
    g_assert_cmpfloat_with_epsilon(last, 0.73, 1e-9);
}

static void test_disappears(void)
{
    open_page();
    gtk_range_set_value(scale, 0.88);
    available = FALSE;
    notify(0);
    g_assert_false(gtk_widget_get_mapped(GTK_WIDGET(scale)));
    available = TRUE;
    notify(0.31);
    g_assert_cmpfloat_with_epsilon(gtk_range_get_value(scale), 0.31, 1e-9);
    gtk_window_destroy(window);
    pump(180);
    g_assert_cmpuint(calls, ==, 0);
}

int main(int argc, char **argv)
{
    /* Don't start the user's wlr-randr. Monitor enumeration is not tested. */
    g_setenv("PATH", "/nonexistent", TRUE);
    g_test_init(&argc, &argv, NULL);
    adw_init();
    g_test_add_func("/display/brightness/burst", test_burst);
    g_test_add_func("/display/brightness/sustained", test_sustained);
    g_test_add_data_func("/display/brightness/delayed-exact", NULL, test_delayed_readback);
    g_test_add_data_func("/display/brightness/delayed-rounded", GINT_TO_POINTER(1), test_delayed_readback);
    g_test_add_func("/display/brightness/external", test_external);
    g_test_add_func("/display/brightness/close", test_close);
    g_test_add_func("/display/brightness/device-gone", test_disappears);
    return g_test_run();
}
