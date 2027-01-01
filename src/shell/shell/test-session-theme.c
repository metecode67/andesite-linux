/* Exercise the real supervisor entry point with inert bus/child boundaries and
 * a controllable local clock. No compositor, process signals or real settings. */
#define main supervisor_main
#define g_bus_get_sync fake_bus
#define g_dbus_connection_call fake_call
#define g_bus_watch_name_on_connection fake_watch
#define g_find_program_in_path fake_program
#define g_dir_open fake_directory
#define g_subprocess_new fake_subprocess
#define g_date_time_new_now_local fake_now
#define g_timeout_add_seconds fake_timeout
#define g_main_loop_run fake_run
#include "session.c"
#undef main
#undef g_timeout_add_seconds
#undef g_main_loop_run
#include <sys/resource.h>

static int hour = 12;
static guint timer_id, firings, configs, reloads, terminal_scans;
static gboolean labwc_dark, foot_dark;
static GSourceFunc tick;
static gpointer tick_data;
static gboolean benchmark, automatic_start;
static int boundary, cross_on_write;

GDBusConnection *fake_bus(GBusType type, GCancellable *cancellable, GError **error)
{
    /* Only fake_call and fake_watch see this opaque token. */
    return (GDBusConnection *)g_object_new(G_TYPE_OBJECT, NULL);
}

void fake_call(GDBusConnection *connection, const gchar *bus_name, const gchar *object_path,
               const gchar *interface_name, const gchar *method_name, GVariant *parameters,
               const GVariantType *reply_type, GDBusCallFlags flags, gint timeout_msec,
               GCancellable *cancellable, GAsyncReadyCallback callback, gpointer user_data)
{
    g_variant_unref(g_variant_ref_sink(parameters));
}

guint fake_watch(GDBusConnection *connection, const gchar *name, GBusNameWatcherFlags flags,
                 GBusNameAppearedCallback appeared, GBusNameVanishedCallback vanished,
                 gpointer data, GDestroyNotify destroy)
{
    return 0;
}

gchar *fake_program(const gchar *program) { return NULL; }
GDir *fake_directory(const gchar *path, guint flags, GError **error)
{
    if (g_str_equal(path, "/proc"))
        terminal_scans++;
    return NULL;
}
GSubprocess *fake_subprocess(GSubprocessFlags flags, GError **error, const gchar *argv0, ...)
{
    g_assert_cmpstr(argv0, ==, "labwc");
    reloads++;
    return NULL;
}
GDateTime *fake_now(void) { return g_date_time_new_local(2027, 1, 1, hour, 0, 0); }
void config_write_labwc(void)
{
    configs++;
    labwc_dark = session_is_dark();
    if (cross_on_write == 1)
        hour = 19;
}
void config_write_foot(void)
{
    foot_dark = session_is_dark();
    if (cross_on_write == 2)
        hour = 19;
}
void config_apply_displays(void) { }
void portal_start(GDBusConnection *bus, GSettings *interface) { }
void portal_write_gtk3(gboolean dark) { }

static gboolean counted_tick(gpointer data)
{
    firings++;
    return tick(tick_data);
}

guint fake_timeout(guint seconds, GSourceFunc function, gpointer data)
{
    g_assert_cmpuint(seconds, ==, 60);  /* the idle theme check, not child retries */
    g_assert_true(!timer_id || !g_main_context_find_source_by_id(NULL, timer_id));
    tick = function;
    tick_data = data;
    g_autoptr(GSource) source = g_timeout_source_new_seconds(seconds);
    g_source_set_callback(source, counted_tick, NULL, NULL);
    timer_id = g_source_attach(source, NULL);
    return timer_id;
}

static gboolean timer_active(void)
{
    return timer_id && g_main_context_find_source_by_id(NULL, timer_id) != NULL;
}

static void fire(guint id)
{
    GSource *source = g_main_context_find_source_by_id(NULL, id);
    g_assert_nonnull(source);
    g_source_set_ready_time(source, 0);
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static void change(const char *scheme)
{
    g_assert_true(g_settings_set_string(session_settings(), "color-scheme", scheme));
    g_assert_cmpuint(reconfigure_id, !=, 0);
}

static void expect_colours(gboolean dark)
{
    g_assert_cmpint(labwc_dark, ==, dark);
    g_assert_cmpint(foot_dark, ==, dark);
}

void fake_run(GMainLoop *unused)
{
    g_assert_cmpuint(configs, ==, 1);
    if (boundary) {
        g_assert_true(timer_active());
        expect_colours(FALSE);
        hour = 18;
        fire(timer_id);
        g_assert_cmpuint(configs, ==, 1);
        g_assert_true(g_settings_set_string(session_settings(), "accent", "blue"));
        g_assert_cmpuint(reconfigure_id, !=, 0);
        cross_on_write = boundary;
        fire(reconfigure_id);
        cross_on_write = 0;
        g_assert_cmpint(hour, ==, 19);
        /* All configuration writers must agree even if the hour changes while
         * a refresh is in progress. The next tick catches the new hour. */
        g_assert_cmpuint(configs, ==, 2);
        expect_colours(FALSE);
        g_assert_cmpuint(terminal_scans, ==, 0);
        fire(timer_id);
        g_assert_cmpuint(configs, ==, 3);
        expect_colours(TRUE);
        g_assert_cmpuint(terminal_scans, ==, 1);
        fire(timer_id);
        g_assert_cmpuint(configs, ==, 3);
        return;
    }
    if (automatic_start) {
        g_assert_true(timer_active());
        expect_colours(FALSE);
        hour = 19; /* first automatic check after startup crosses a boundary */
        fire(timer_id);
        g_assert_cmpuint(configs, ==, 2);
        g_assert_cmpuint(terminal_scans, ==, 1);
        expect_colours(TRUE);
        return;
    }
    expect_colours(TRUE);
    if (benchmark) {
        struct rusage first, last;
        g_assert_cmpint(getrusage(RUSAGE_SELF, &first), ==, 0);
        gint64 start = g_get_monotonic_time();
        for (guint i = 0; i < 10000; i++)
            if (timer_active())
                fire(timer_id);
        gint64 wall = g_get_monotonic_time() - start;
        g_assert_cmpint(getrusage(RUSAGE_SELF, &last), ==, 0);
        gint64 cpu = ((gint64)last.ru_utime.tv_sec + last.ru_stime.tv_sec -
                      first.ru_utime.tv_sec - first.ru_stime.tv_sec) * G_USEC_PER_SEC +
                      last.ru_utime.tv_usec + last.ru_stime.tv_usec -
                      first.ru_utime.tv_usec - first.ru_stime.tv_usec;
        guint fixed_checks = firings, before = configs;
        change("light");
        fire(reconfigure_id);
        if (timer_active())
            fire(timer_id);
        g_print("fixed-theme: %u checks at 10000 simulated tick opportunities; %"
                G_GINT64_FORMAT " us CPU; %" G_GINT64_FORMAT " us wall; %u manual-change refreshes\n",
                fixed_checks, cpu, wall, configs - before);
        return;
    }

    /* Default dark preference has no time-dependent work. */
    g_assert_false(timer_active());
    change("light");
    fire(reconfigure_id);
    g_assert_cmpuint(configs, ==, 2);
    g_assert_cmpuint(reloads, ==, 1);
    g_assert_cmpuint(terminal_scans, ==, 1);
    expect_colours(FALSE);
    g_assert_false(timer_active());

    /* Automatic mode checks the local clock, including after a missed boundary. */
    change("auto");
    g_assert_true(timer_active());
    fire(reconfigure_id);
    fire(timer_id);
    g_assert_cmpuint(configs, ==, 3);
    g_assert_cmpuint(terminal_scans, ==, 1);
    hour = 19;
    fire(timer_id);
    g_assert_cmpuint(configs, ==, 4);
    g_assert_cmpuint(terminal_scans, ==, 2);
    expect_colours(TRUE);
    fire(timer_id);
    g_assert_cmpuint(configs, ==, 4);
    hour = 7;  /* simulates a jump/resume past the next boundary */
    fire(timer_id);
    g_assert_cmpuint(configs, ==, 5);
    g_assert_cmpuint(terminal_scans, ==, 3);
    expect_colours(FALSE);

    /* Switching to fixed cancels the existing source immediately. A manual
     * setting change already caused a refresh; the next automatic tick must
     * not repeat that refresh with an obsolete cached dark/light value. */
    change("dark");
    g_assert_false(timer_active());
    fire(reconfigure_id);
    g_assert_cmpuint(configs, ==, 6);
    g_assert_cmpuint(terminal_scans, ==, 4);
    expect_colours(TRUE);
    hour = 19;  /* resolved colour unchanged when auto is re-enabled */
    change("auto");
    g_assert_true(timer_active());
    fire(reconfigure_id);
    fire(timer_id);
    g_assert_cmpuint(configs, ==, 7);

    /* An auto clock check while a setting refresh is queued must not run a
     * second refresh or clear the queued one's source ID prematurely. */
    hour = 7;
    g_assert_true(g_settings_set_string(session_settings(), "accent", "blue"));
    guint pending = reconfigure_id;
    g_assert_cmpuint(pending, !=, 0);
    GSource *source = g_main_context_find_source_by_id(NULL, timer_id);
    g_assert_nonnull(source);
    GSource *queued = g_main_context_find_source_by_id(NULL, pending);
    g_assert_nonnull(queued);
    g_assert_true(source != queued);
    g_source_set_ready_time(queued, G_MAXINT64);
    guint previous = firings;
    g_source_set_ready_time(source, 0);
    for (guint i = 0; i < 8 && firings == previous; i++)
        g_main_context_iteration(NULL, FALSE);
    g_assert_cmpuint(firings, ==, previous + 1);
    g_assert_cmpuint(configs, ==, 7);
    g_assert_cmpuint(reconfigure_id, ==, pending);
    fire(pending);
    g_assert_cmpuint(configs, ==, 8);
    g_assert_cmpuint(terminal_scans, ==, 5);
    expect_colours(FALSE);
    fire(timer_id);
    g_assert_cmpuint(configs, ==, 8);
}

int main(int argc, char **argv)
{
    g_setenv("GSETTINGS_BACKEND", "memory", TRUE);
    benchmark = argc > 1 && g_str_equal(argv[1], "--benchmark");
    automatic_start = argc > 1 && g_str_equal(argv[1], "--auto");
    if (argc > 1 && g_str_equal(argv[1], "--boundary-between"))
        boundary = 1;
    if (argc > 1 && g_str_equal(argv[1], "--boundary-after"))
        boundary = 2;
    if (automatic_start || boundary)
        g_assert_true(g_settings_set_string(session_settings(), "color-scheme", "auto"));
    char *command[] = { "andesite-session", "inside", NULL };
    int result = supervisor_main(2, command);
    g_assert_cmpint(result, ==, 0);
    if (!benchmark)
        g_assert_false(timer_active());  /* no clock source after inside() ends */
    return 0;
}
