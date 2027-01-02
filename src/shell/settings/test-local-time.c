#include "local-time.h"

typedef struct {
    const char *zone;
    int year, month, day, hour, minute;
    int offset_hours;
    gboolean ambiguous;
} ValidLocalCase;

typedef struct {
    const char *zone;
    int year, month, day, hour, minute;
} InvalidLocalCase;

/* A fixed POSIX TZ rule makes this independent of the machine's time zone
 * and future changes to real-world daylight-saving schedules. */
static void test_dst_gap(void)
{
    g_autoptr(GTimeZone) zone = g_time_zone_new_identifier("EST5EDT,M3.2.0/2,M11.1.0/2");
    g_assert_nonnull(zone);
    g_autoptr(GDateTime) before = local_time_exact(zone, 2026, 3, 8, 1, 59);
    g_assert_nonnull(before);
    g_assert_cmpint(g_date_time_get_utc_offset(before), ==, -5 * G_TIME_SPAN_HOUR);
    g_assert_null(local_time_exact(zone, 2026, 3, 8, 2, 0));
    g_assert_null(local_time_exact(zone, 2026, 3, 8, 2, 30));
    g_assert_null(local_time_exact(zone, 2026, 3, 8, 2, 59));
    g_autoptr(GDateTime) after = local_time_exact(zone, 2026, 3, 8, 3, 0);
    g_assert_nonnull(after);
    g_assert_cmpint(g_date_time_get_utc_offset(after), ==, -4 * G_TIME_SPAN_HOUR);
}

static void test_valid_local_time(void)
{
    g_autoptr(GTimeZone) zone = g_time_zone_new_utc();
    g_autoptr(GDateTime) time = local_time_exact(zone, 2026, 3, 8, 2, 30);
    g_assert_nonnull(time);
    g_assert_cmpint(g_date_time_get_hour(time), ==, 2);
    g_assert_cmpint(g_date_time_get_minute(time), ==, 30);
    g_assert_null(local_time_exact(zone, 2026, 2, 30, 12, 0));
}

static void test_fall_back_and_exact_fields(void)
{
    static const ValidLocalCase cases[] = {
        /* The repeated fall-back hour is ambiguous, but is a real local time. */
        { "EST5EDT,M3.2.0/2,M11.1.0/2", 2026, 11, 1, 1, 30, 0, TRUE },
        { "EST5EDT,M3.2.0/2,M11.1.0/2", 2026, 11, 1, 0, 59, -4, FALSE },
        { "EST5EDT,M3.2.0/2,M11.1.0/2", 2026, 11, 1, 2, 0, -5, FALSE },
        { "UTC", 2026, 3, 8, 2, 30, 0, FALSE },
        /* Days on either side of Samoa's skipped 2011-12-30 remain valid. */
        { "Pacific/Apia", 2011, 12, 29, 23, 59, -10, FALSE },
        { "Pacific/Apia", 2011, 12, 31, 0, 0, 14, FALSE },
    };

    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        const ValidLocalCase *c = &cases[i];
        g_test_message("valid %s %04d-%02d-%02d %02d:%02d",
                       c->zone, c->year, c->month, c->day, c->hour, c->minute);
        g_autoptr(GTimeZone) zone = g_time_zone_new_identifier(c->zone);
        g_assert_nonnull(zone);
        g_autoptr(GDateTime) time = local_time_exact(zone, c->year, c->month, c->day, c->hour, c->minute);
        g_assert_nonnull(time);
        g_assert_cmpint(g_date_time_get_year(time), ==, c->year);
        g_assert_cmpint(g_date_time_get_month(time), ==, c->month);
        g_assert_cmpint(g_date_time_get_day_of_month(time), ==, c->day);
        g_assert_cmpint(g_date_time_get_hour(time), ==, c->hour);
        g_assert_cmpint(g_date_time_get_minute(time), ==, c->minute);
        g_assert_cmpint(g_date_time_get_second(time), ==, 0);
        GTimeSpan offset = g_date_time_get_utc_offset(time);
        if (c->ambiguous) {
            g_assert_true(offset == -4 * G_TIME_SPAN_HOUR ||
                          offset == -5 * G_TIME_SPAN_HOUR);
        } else {
            g_assert_true(offset == c->offset_hours * G_TIME_SPAN_HOUR);
        }
    }
}

static void test_invalid_normalized_and_skipped_times(void)
{
    static const InvalidLocalCase cases[] = {
        /* Out-of-range fields that GLib could otherwise normalize. */
        { "UTC", 2026, 3, 8, 24, 0 },
        { "UTC", 2026, 3, 8, 0, 60 },
        { "UTC", 2026, 0, 8, 12, 0 },
        { "UTC", 2026, 13, 8, 12, 0 },
        { "UTC", 2026, 2, 30, 12, 0 },
        { "UTC", 2026, 1, 32, 12, 0 },
        { "UTC", 2026, 3, 8, -1, 0 },
        { "UTC", 2026, 3, 8, 0, -1 },
        /* A spring-forward gap and Samoa's whole skipped day. */
        { "EST5EDT,M3.2.0/2,M11.1.0/2", 2026, 3, 8, 2, 30 },
        { "Pacific/Apia", 2011, 12, 30, 0, 0 },
        { "Pacific/Apia", 2011, 12, 30, 12, 0 },
        { "Pacific/Apia", 2011, 12, 30, 23, 59 },
    };

    for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
        const InvalidLocalCase *c = &cases[i];
        g_test_message("invalid %s %04d-%02d-%02d %02d:%02d",
                       c->zone, c->year, c->month, c->day, c->hour, c->minute);
        g_autoptr(GTimeZone) zone = g_time_zone_new_identifier(c->zone);
        g_assert_nonnull(zone);
        g_autoptr(GDateTime) time = local_time_exact(zone, c->year, c->month, c->day, c->hour, c->minute);
        g_assert_null(time);
    }
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/local-time/dst-gap", test_dst_gap);
    g_test_add_func("/local-time/valid", test_valid_local_time);
    g_test_add_func("/local-time/fall-back-exact", test_fall_back_and_exact_fields);
    g_test_add_func("/local-time/invalid-normalized-skipped", test_invalid_normalized_and_skipped_times);
    return g_test_run();
}
