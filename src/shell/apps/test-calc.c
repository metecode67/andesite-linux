#include "calc.h"
#include <math.h>

static void ok(const char *text, const char *want)
{
  long double v = 0;
  const char *e = NULL;
  gboolean r = calc_eval(text, TRUE, 7, &v, &e);
  g_autofree char *got = r ? calc_format(v, FALSE) : g_strdup(e);
  if (g_strcmp0(got, want))
    g_error("%s: got %s, want %s", text, got, want);
}
static void bad(const char *text)
{
  long double v = 0;
  const char *e = NULL;
  g_assert_false(calc_eval(text, TRUE, 0, &v, &e));
  g_assert_nonnull(e);
}
static void test_values(void)
{
  ok("1+2*3", "7"); ok("(1+2)*3", "9"); ok("2×3−4÷8", "5.5"); ok("0.1+0.2", "0.3"); ok("1,5*2", "3");
  ok("2^3^2", "512"); ok("-2^2", "-4"); ok("2^-1", "0.5"); ok("(-2)^2", "4"); ok("--3", "3"); ok("5!", "120"); ok("3!!", "720");
  ok("10%", "0.1"); ok("200+10%", "220"); ok("200-10%", "180"); ok("50*10%", "5"); ok("7 % 3", "1"); ok("100+50%*2", "101");
  ok("sin(90)", "1"); ok("sin 30", "0.5"); ok("sin(180)", "0"); ok("cos(90)", "0"); ok("atan(1)", "45"); ok("sqrt(16)+√9", "7");
  ok("log(1000)", "3"); ok("ln(e)", "1"); ok("2π", "6.28318530717959"); ok("2(3+4)", "14"); ok("ans*2", "14"); ok("0x1F", "31");
  ok("0b101", "5"); ok("1e3", "1000"); ok("1.5e-3", "0.0015"); ok("2e", "5.43656365691809"); ok("(1+2", "3"); ok("=1+1", "2");
  ok("1/3", "0.333333333333333"); ok("999999999999999999", "999999999999999999"); ok("1_000+1", "1001"); ok("3²", "9"); ok("0-0", "0");
  ok("2**3", "8"); ok("√16*2", "8"); ok("√(9)²", "9");
}
static void test_errors(void)
{
  bad(""); bad("1/0"); bad("1/(2-2)"); bad("sqrt(-1)"); bad("2+"); bad("foo(1)"); bad("1)"); bad("10^10000"); bad("1700.5!"); bad("5000!");
  bad("tan(90)"); bad("0^-1"); bad("hello world"); bad("$5"); bad("averyveryverylongname(1)"); bad(")("); bad("asin(2)"); bad("0b12");
  g_autofree char *deep = g_strnfill(100000, '('), *minus = g_strnfill(100000, '-');
  bad(deep); bad(minus);
  g_autoptr(GString) roots = g_string_new(NULL);
  for (int i = 0; i < 10000; i++)
    g_string_append(roots, "√");
  g_string_append_c(roots, '1');
  bad(roots->str);
}
static void test_long_input(void)
{
  g_autoptr(GString) sum = g_string_new("1");
  for (int i = 0; i < 200000; i++)
    g_string_append(sum, "+1");
  long double v = 0;
  const char *error = NULL;
  gint64 start = g_get_monotonic_time();
  g_assert_true(calc_eval(sum->str, TRUE, 0, &v, &error));
  g_assert_cmpint(g_get_monotonic_time() - start, <, 1000000); /* linear, not quadratic */
  g_assert_true(fabsl(v - 200001) < 0.5);
  g_autofree char *text = calc_format(v, FALSE);
  g_assert_cmpstr(text, ==, "200001");
}
static void test_format(void)
{
  g_autofree char *a = calc_format(-1234567.5L, TRUE), *b = calc_format(-0.0L, TRUE), *c = calc_format(1e30L, TRUE), *d = calc_format(123, TRUE);
  g_assert_cmpstr(a, ==, "-1\u202f234\u202f567.5");
  g_assert_cmpstr(b, ==, "0");
  g_assert_cmpstr(c, ==, "1e+30");
  g_assert_cmpstr(d, ==, "123");
  long double v;
  g_assert_true(calc_eval(a, FALSE, 0, &v, NULL)); /* what we print we can read */
  g_assert_true(v == -1234567.5L);
}
int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/calc/values", test_values);
  g_test_add_func("/calc/errors", test_errors);
  g_test_add_func("/calc/format", test_format);
  g_test_add_func("/calc/long-input", test_long_input);
  return g_test_run();
}
