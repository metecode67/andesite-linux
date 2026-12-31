#include "notify-timeout.h"

int main(void)
{
    /* A timeout of zero is a request to stay until closed, not the default. */
    g_assert_cmpint(notify_timeout_ms(FALSE, 0, 1), ==, 0);
    g_assert_cmpint(notify_timeout_ms(FALSE, 0, 0), ==, 0);
    g_assert_cmpint(notify_timeout_ms(TRUE, 0, 2), ==, 0);
    /* Negative uses the server default; urgent notifications stay. */
    g_assert_cmpint(notify_timeout_ms(TRUE, -1, 2), ==, 0);
    g_assert_cmpint(notify_timeout_ms(FALSE, -1, 0), ==, 4000);
    g_assert_cmpint(notify_timeout_ms(FALSE, -1, 1), ==, 6000);
    g_assert_cmpint(notify_timeout_ms(FALSE, -1, 2), ==, 6000);
    /* Positive values are kept within a readable range. */
    g_assert_cmpint(notify_timeout_ms(FALSE, 1, 1), ==, 1000);
    g_assert_cmpint(notify_timeout_ms(FALSE, 7000, 1), ==, 7000);
    g_assert_cmpint(notify_timeout_ms(FALSE, 60000, 1), ==, 30000);
    return 0;
}
