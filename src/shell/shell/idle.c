/* What happens without input: lock, screen off, suspend. And the night light's clock. */
#include "shell.h"

static IdleTimer *lock_timer, *off_timer, *sleep_timer;
static guint night_id;
static gboolean live, can_suspend;

static void update_live(gpointer data) { live = andesite_get_bool("Host", "Live", FALSE); }

static void on_lock_idle(gboolean idle, gpointer data)
{
    /* The live session has no password to come back with. */
    if (idle && !live)
        lock_screen();
}

static void on_off_idle(gboolean idle, gpointer data) { wl_screens_power(!idle); }

static void on_sleep_idle(gboolean idle, gpointer data)
{
    if (idle && can_suspend)
        andesite_call("Power", "Suspend", NULL, NULL, NULL, NULL, NULL);
}

static void update_timers(gpointer data)
{
    can_suspend = andesite_get_bool("Power", "CanSuspend", FALSE);
    GSettings *s = andesite_settings();
    static int last[3] = { -1, -1, -1 };
    gboolean battery = andesite_get_bool("Power", "OnBattery", FALSE);
    int now[3] = { g_settings_get_int(s, "lock-after"), g_settings_get_int(s, "screen-off-after"),
                   g_settings_get_int(s, battery ? "suspend-after-battery" : "suspend-after-ac") };
    if (memcmp(now, last, sizeof now) == 0)
        return; /* a new timer would start from zero */
    memcpy(last, now, sizeof now);
    IdleTimer **timers[] = { &lock_timer, &off_timer, &sleep_timer };
    static const IdleFunc fns[] = { on_lock_idle, on_off_idle, on_sleep_idle };
    for (int i = 0; i < 3; i++) {
        wl_idle_remove(*timers[i]);
        *timers[i] = now[i] ? wl_idle_add((guint)now[i] * 60000, fns[i], NULL) : NULL;
    }
}

/* --- Night light ---------------------------------------------------------- */

static gboolean update_night(gpointer data)
{
    GSettings *s = andesite_settings();
    g_autoptr(GDateTime) time = g_date_time_new_now_local();
    int now = g_date_time_get_hour(time) * 60 + g_date_time_get_minute(time);
    int from = g_settings_get_int(s, "night-light-from"), to = g_settings_get_int(s, "night-light-to");
    gboolean schedule = g_settings_get_boolean(s, "night-light-schedule");
    gboolean evening = from <= to ? now >= from && now < to : now >= from || now < to;
    gboolean on = g_settings_get_boolean(s, "night-light") || (schedule && evening);
    static int shown = 6500;
    int want = on ? g_settings_get_int(s, "night-light-temperature") : 6500;
    if (want != shown) {
        shown = want;
        wl_set_temperature(want);
    }
    g_clear_handle_id(&night_id, g_source_remove);
    if (schedule) {
        /* Until the next change; look again at least once an hour, the clock may be set. */
        int next = evening ? (to - now + 1440) % 1440 : (from - now + 1440) % 1440;
        night_id = g_timeout_add_seconds(CLAMP(next * 60 - g_date_time_get_second(time), 1, 3600), update_night, NULL);
    }
    return G_SOURCE_REMOVE;
}

static void on_setting(GSettings *s, const char *key, gpointer data)
{
    if (g_str_has_prefix(key, "night-light"))
        update_night(NULL);
    else if (g_str_has_prefix(key, "lock-after") || g_str_has_prefix(key, "screen-off") || g_str_has_prefix(key, "suspend-after"))
        update_timers(NULL);
}

static void on_about_to_sleep(GVariant *params, gpointer data)
{
    if (!live)
        lock_screen();
}

static void on_resumed(GVariant *params, gpointer data)
{
    wl_screens_power(TRUE);
    if (g_settings_get_boolean(andesite_settings(), "night-light-schedule"))
        update_night(NULL);
}

void idle_init(void)
{
    g_signal_connect(andesite_settings(), "changed", G_CALLBACK(on_setting), NULL);
    andesite_watch("Host", shell_app(), update_live, NULL);
    andesite_watch("Power", shell_app(), update_timers, NULL);
    andesite_on_signal("Power", "AboutToSleep", shell_app(), on_about_to_sleep, NULL);
    andesite_on_signal("Power", "Resumed", shell_app(), on_resumed, NULL);
    update_night(NULL);
}
