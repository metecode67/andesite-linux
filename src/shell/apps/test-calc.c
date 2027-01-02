#include "calc.h"
#include <math.h>
#include <errno.h>
#include <fenv.h>
#include <locale.h>
#include <stdlib.h>
#include <string.h>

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
/* Compare against the original locale-aware conversion of a known
 * normalized token, including the floating environment and errno. */
static void number_matches(const char *text, const char *normalized)
{
  g_autofree char *digits = g_strdup(normalized);
  char *end;
  feclearexcept(FE_ALL_EXCEPT);
  errno = EACCES;
  long double expected = strtold(digits, &end);
  if (*end) {
    for (char *c = digits; *c; c++)
      if (*c == '.')
        *c = ',';
    expected = strtold(digits, &end);
  }
  int expected_errno = errno, expected_flags = fetestexcept(FE_ALL_EXCEPT);

  long double actual = 0;
  const char *error = NULL;
  feclearexcept(FE_ALL_EXCEPT);
  errno = EACCES;
  gboolean result = calc_eval(text, TRUE, 0, &actual, &error);
  int actual_errno = errno, actual_flags = fetestexcept(FE_ALL_EXCEPT);
  g_assert_cmpint(result, ==, !!isfinite(expected));
  g_assert_cmpint(actual_errno, ==, expected_errno);
  g_assert_cmpint(actual_flags, ==, expected_flags);
  if (result) {
    g_assert_true(actual == expected);
    g_assert_cmpint(!!signbit(actual), ==, !!signbit(expected));
    g_assert_null(error);
  } else {
    g_assert_cmpstr(error, ==, "The result is too large");
  }
}

static void check_number_tokens(void)
{
  const int modes[] = { FE_TONEAREST, FE_DOWNWARD, FE_UPWARD, FE_TOWARDZERO };
  for (guint i = 0; i < G_N_ELEMENTS(modes); i++) {
    g_assert_cmpint(fesetround(modes[i]), ==, 0);
    number_matches("0", "0");
    number_matches("000000000000001", "000000000000001");
    number_matches("0000000000000001", "0000000000000001");
    number_matches("999999999999999", "999999999999999");
    number_matches("9999999999999999", "9999999999999999");
    number_matches("999_999\u202f999_999\u202f999", "999999999999999");
    number_matches("-123456789012345", "-123456789012345");
    number_matches("9007199254740992", "9007199254740992");
    number_matches("18446744073709551616", "18446744073709551616");
    number_matches("1.234567890123456789", "1.234567890123456789");
    number_matches("1,234567890123456789", "1.234567890123456789");
    number_matches("1_234\u202f567,5E+2", "1234567.5e+2");
    number_matches("1e-99999", "1e-99999");
    number_matches("1e99999", "1e99999");

    /* Exercise both sides of the stack buffer boundary, including
     * overflow during the exponent and after discarding separators. */
    for (guint n = 57; n <= 70; n++) {
      g_autofree char *zeros = g_strnfill(n, '0');
      g_autofree char *integer = g_strdup_printf("%s12345", zeros);
      g_autofree char *fraction = g_strdup_printf("0.%s7e%u", zeros, n + 1);
      g_autofree char *comma = g_strdup_printf("0,%s7e%u", zeros, n + 1);
      g_autofree char *exponent = g_strdup_printf("7e+%s2", zeros);
      g_autofree char *grouped = g_strdup_printf("%s1_234\u202f567", zeros);
      g_autofree char *plain = g_strdup_printf("%s1234567", zeros);
      number_matches(integer, integer);
      number_matches(fraction, fraction);
      number_matches(comma, fraction);
      number_matches(exponent, exponent);
      number_matches(grouped, plain);
    }

    g_autofree char *many = g_strnfill(20000, '0');
    g_autofree char *huge = g_strdup_printf("%s1.25", many);
    g_autofree char *broken = g_strdup_printf("%s1.2.3", many);
    number_matches(huge, huge);
    bad(broken);
  }
}

static void test_number_tokens(void)
{
  g_autofree char *locale = g_strdup(setlocale(LC_NUMERIC, NULL));
  int rounding = fegetround();
  g_assert_nonnull(setlocale(LC_NUMERIC, "C"));
  check_number_tokens();

  /* CI and installed systems need not have a generated comma locale.
   * Exercise it where available, but the comma spelling is tested above
   * even in the C locale. */
  const char *names[] = { "tr_TR.UTF-8", "de_DE.UTF-8" };
  gboolean comma = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
    if (setlocale(LC_NUMERIC, names[i]) && !strcmp(localeconv()->decimal_point, ",")) {
      check_number_tokens();
      comma = TRUE;
      break;
    }
  }
  if (!comma)
    g_test_message("No installed comma-decimal locale");

  /* Other decimal separators (for example ps_AF uses U+066B) must work too:
   * the parser used to try only '.' and ',' and silently truncate. */
  const char *other_names[] = { "ps_AF.UTF-8", "ps_AF" };
  gboolean other = FALSE;
  for (guint i = 0; i < G_N_ELEMENTS(other_names); i++) {
    const char *sep = NULL;
    if (setlocale(LC_NUMERIC, other_names[i]) &&
        strcmp(sep = localeconv()->decimal_point, ".") &&
        strcmp(sep, ",")) {
      long double v = 0;
      const char *error = NULL;
      g_assert_true(calc_eval("1.5+0.25", FALSE, 0, &v, &error));
      g_assert_null(error);
      g_assert_true(fabsl(v - 1.75L) < 1e-18L);
      g_autofree char *formatted = calc_format(v, FALSE);
      g_assert_cmpstr(formatted, ==, "1.75");
      g_autofree char *grouped = calc_format(1234.5L, TRUE);
      g_assert_cmpstr(grouped, ==, "1\u202f234.5");
      g_autofree char *searched = calc_search("3/4");
      g_assert_cmpstr(searched, ==, "0.75");
      g_assert_true(calc_eval("1,5+0.25", FALSE, 0, &v, &error));
      g_assert_true(fabsl(v - 1.75L) < 1e-18L);
      g_assert_true(calc_eval(formatted, FALSE, 0, &v, &error));
      g_assert_true(v == 1.75L);
      g_assert_true(calc_eval("1.", FALSE, 0, &v, &error));
      g_assert_true(v == 1.0L);
      g_assert_true(calc_eval("1.5e-2", FALSE, 0, &v, &error));
      g_assert_true(fabsl(v - 0.015L) < 1e-18L);
      other = TRUE;
      break;
    }
  }
  if (!other)
    g_test_message("No installed locale with another decimal separator");
  g_assert_nonnull(setlocale(LC_NUMERIC, locale));
  g_assert_cmpint(fesetround(rounding), ==, 0);
  feclearexcept(FE_ALL_EXCEPT);

  g_assert_null(calc_search("999_999\u202f999_999\u202f999"));
  g_autofree char *zeros = g_strnfill(70, '0');
  g_autofree char *expression = g_strdup_printf("1e+%s2", zeros);
  g_autofree char *found = calc_search(expression);
  g_assert_cmpstr(found, ==, "100");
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
  g_test_add_func("/calc/number-tokens", test_number_tokens);
  return g_test_run();
}
