#include "../apps/calc.h"

int main(void)
{
    static const char *const good[][2] = {
        { "1+2", "3" }, { "2+3*4", "14" }, { "(2+3)*4", "20" }, { "2^3^2", "512" }, { "-2^2", "-4" }, { "2*-3", "-6" },
        { "10/4", "2.5" }, { "7 % 4", "3" }, { "200*7%", "14" }, { "1,5+1", "2.5" }, { "sqrt(16)+1", "5" }, { "sin(0)", "0" },
        { "0xff", "255" }, { "8 ÷ 2 × 3", "12" }, { "√9+1", "4" }, { "10 - 4 - 3", "3" }, { "2*pi", "6.28318530717959" },
        { "200+10%", "220" }, { "sin(90)", "1" }, { "0b101", "5" }, { "5!", "120" }, { "3²", "9" }, { "2(3+4)", "14" },
        { "1.5e-3", "0.0015" }, { "1/3", "0.333333333333333" }, { "=42", "42" }, { "999999999999999998+1", "999999999999999999" }
    };
    static const char *const bad[] = {
        "", "12", "foo", "1+", "(1+2", "1/0", "sqrt(-1)", "2 3", "pi", "firefox", "3 apples", "1..2+1",
        "ans+1", "sqrt(16", "1.2.3", "-42", "2026", "0b12", "1+)", "10^10000"
    };
    for (gsize i = 0; i < G_N_ELEMENTS(good); i++) {
        g_autofree char *answer = calc_search(good[i][0]);
        g_assert_cmpstr(answer, ==, good[i][1]);
    }
    for (gsize i = 0; i < G_N_ELEMENTS(bad); i++)
        g_assert_null(calc_search(bad[i]));
    g_autofree char *deep = g_strnfill(100000, '(');
    g_assert_null(calc_search(deep));
    return 0;
}
