#include "andesite.h"

guint andesite_scheme_wait_seconds(gint hour, gint minute, gint second);

static void waits(gconstpointer data)
{
    const gint *t = data;
    g_assert_cmpuint(andesite_scheme_wait_seconds(t[0], t[1], t[2]), ==, (guint)t[3]);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    static const gint cases[][4] = {
        { 0, 0, 0, 3600 },     /* long before 07:00: at most an hour at a time */
        { 6, 30, 0, 1800 },    /* exact time to 07:00 */
        { 6, 59, 59, 1 },
        { 7, 0, 0, 3600 },     /* just changed; next is 19:00 */
        { 18, 0, 0, 3600 },
        { 18, 59, 59, 1 },
        { 19, 0, 0, 3600 },    /* just changed; next is 07:00 tomorrow */
        { 23, 59, 59, 3600 },
    };
    static const char *const names[] = {
        "/style/wait-before-morning", "/style/wait-morning", "/style/wait-morning-last-second",
        "/style/wait-morning-change", "/style/wait-afternoon", "/style/wait-evening-last-second",
        "/style/wait-evening-change", "/style/wait-night",
    };
    for (guint i = 0; i < G_N_ELEMENTS(cases); i++)
        g_test_add_data_func(names[i], cases[i], waits);
    return g_test_run();
}
