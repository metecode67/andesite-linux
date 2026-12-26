#include <glib.h>
#include <math.h>
gboolean calc_evaluate(const char *text, double *result);

int main(void)
{
    static const struct { const char *text; double value; } good[] = {
        { "1+2", 3 }, { "2+3*4", 14 }, { "(2+3)*4", 20 }, { "2^3^2", 512 }, { "-2^2", -4 }, { "2*-3", -6 },
        { "10/4", 2.5 }, { "7 % 4", 3 }, { "200*7%", 14 }, { "1,5+1", 2.5 }, { "sqrt(16)+1", 5 }, { "sin(0)", 0 },
        { "0xff", 255 }, { "8 ÷ 2 × 3", 12 }, { "√9+1", 4 }, { "10 - 4 - 3", 3 }, { "2*pi", 2 * G_PI } };
    static const char *const bad[] = { "", "12", "foo", "1+", "(1+2", "1/0", "sqrt(-1)", "2 3", "pi", "firefox", "3 apples", "1..2+1" };
    double v;
    for (gsize i = 0; i < G_N_ELEMENTS(good); i++)
        if (!calc_evaluate(good[i].text, &v) || fabs(v - good[i].value) > 1e-9)
            g_error("%s: wrong", good[i].text);
    for (gsize i = 0; i < G_N_ELEMENTS(bad); i++)
        if (calc_evaluate(bad[i], &v))
            g_error("%s: accepted as %g", bad[i], v);
    g_autoptr(GString) deep = g_string_new("1+");
    for (int i = 0; i < 100000; i++)
        g_string_append_c(deep, '(');
    g_assert_false(calc_evaluate(deep->str, &v));
    return 0;
}
