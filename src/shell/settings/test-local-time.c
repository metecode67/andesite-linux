#include "local-time.h"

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

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/local-time/dst-gap", test_dst_gap);
    g_test_add_func("/local-time/valid", test_valid_local_time);
    return g_test_run();
}
