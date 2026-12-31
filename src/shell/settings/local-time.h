#pragma once
#include <glib.h>

/* GLib rounds a skipped local time forward to the first valid time. A clock
 * set by hand should use exactly the calendar date and time the user chose. */
static inline GDateTime *local_time_exact(GTimeZone *zone, int year, int month, int day, int hour, int minute)
{
    GDateTime *time = g_date_time_new(zone, year, month, day, hour, minute, 0);
    if (time && (g_date_time_get_year(time) != year || g_date_time_get_month(time) != month ||
                 g_date_time_get_day_of_month(time) != day || g_date_time_get_hour(time) != hour ||
                 g_date_time_get_minute(time) != minute))
        g_clear_pointer(&time, g_date_time_unref);
    return time;
}
