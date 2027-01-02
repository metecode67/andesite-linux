#include "andesite.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

guint andesite_scheme_wait_seconds(gint hour, gint minute, gint second);

static void waits(gconstpointer data)
{
    const gint *t = data;
    g_assert_cmpuint(andesite_scheme_wait_seconds(t[0], t[1], t[2]), ==, (guint)t[3]);
}

static double linear_channel(double c)
{
    if (c <= 0.03928)
        return c / 12.92;
    /* ((c + 0.055) / 1.055)^2.4 = t^2 * fifth_root(t^2), without libm */
    double t = (c + 0.055) / 1.055, a = t * t, y = 1;
    for (int i = 0; i < 20; i++)
        y = (4 * y + a / (y * y * y * y)) / 5;
    return a * y;
}

static double luminance(const char *hex)
{
    unsigned rgb = (unsigned)strtoul(hex + 1, NULL, 16);
    return 0.2126 * linear_channel((rgb >> 16 & 0xff) / 255.0) +
           0.7152 * linear_channel((rgb >> 8 & 0xff) / 255.0) +
           0.0722 * linear_channel((rgb & 0xff) / 255.0);
}

static double contrast(const char *bg, const char *fg)
{
    double lb = luminance(bg), lf = luminance(fg);
    return (MAX(lb, lf) + 0.05) / (MIN(lb, lf) + 0.05);
}

static void accent_contrast(void)
{
    g_autofree char *dir = g_path_get_dirname(__FILE__);
    g_autofree char *path = g_build_filename(dir, "style.c", NULL);
    g_autofree char *text = NULL;
    g_assert_true(g_file_get_contents(path, &text, NULL, NULL));
    guint count = 0;
    for (char *line = text; line && *line;) {
        char *end = strchr(line, '\n');
        if (end)
            *end = 0;
        if (strstr(line, "static GtkCssProvider"))
            break;
        char nick[32], bg[16], on_dark[16], on_light[16], fg[16] = "#ffffff";
        int n = sscanf(line, " { \"%31[^\"]\", \"%15[^\"]\", \"%15[^\"]\", \"%15[^\"]\", \"%15[^\"]\" },",
                       nick, bg, on_dark, on_light, fg);
        if (n >= 4) {
            double ratio = contrast(bg, fg);
            if (ratio < 4.5)
                g_test_message("accent %s: %s on %s is %.2f:1", nick, fg, bg, ratio);
            g_assert_cmpfloat(ratio, >=, 4.5);
            count++;
        }
        line = end ? end + 1 : NULL;
    }
    g_assert_cmpuint(count, ==, 9);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/style/accent-contrast", accent_contrast);
    static const gint cases[][4] = {
        { 0, 0, 0, 60 },     /* long before 07:00: recheck within a minute */
        { 6, 59, 30, 30 },     /* exact time to 07:00 */
        { 6, 59, 59, 1 },
        { 7, 0, 0, 60 },     /* just changed; next is 19:00 */
        { 18, 0, 0, 60 },
        { 18, 59, 59, 1 },
        { 19, 0, 0, 60 },    /* just changed; next is 07:00 tomorrow */
        { 23, 59, 59, 60 },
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
