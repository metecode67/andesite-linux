#include "calc.h"
#include <float.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* GNU extensions that musl does not have. */
#ifndef M_PIl
# define M_PIl 3.141592653589793238462643383279502884L
#endif
#ifndef M_El
# define M_El 2.718281828459045235360287471352662498L
#endif

typedef struct {
  const char *p;
  gboolean degrees;
  long double ans;
  const char *error;
  int depth;
  gboolean search, expression;
} Parser;

static long double sum(Parser *s);

/* In current GLib, g_str_has_prefix() calls strlen() on the remaining input
 * for constant prefixes, which made parsing quadratic on long expressions. */
static const char *after_token(const char *p, const char *token)
{
  while (*token) {
    if (*p != *token)
      return NULL;
    p++;
    token++;
  }
  return p;
}

static gboolean starts_with(const char *p, const char *token)
{
  return after_token(p, token) != NULL;
}

static void skip(Parser *s)
{
  for (;;) {
    if (g_ascii_isspace(*s->p) || *s->p == '_')
      s->p++;
    else if (starts_with(s->p, "\u00a0") || starts_with(s->p, "\u2009") || starts_with(s->p, "\u202f"))
      s->p = g_utf8_next_char(s->p);
    else
      return;
  }
}

static gboolean take(Parser *s, const char *token)
{
  skip(s);
  const char *p = after_token(s->p, token);
  if (!p)
    return FALSE;
  s->p = p;
  return TRUE;
}

static long double fail(Parser *s, const char *why)
{
  if (!s->error)
    s->error = why;
  return 0;
}

static long double factorial(Parser *s, long double v)
{
  if (v < 0 || v != floorl(v))
    return fail(s, "Factorials need a whole number");
  if (v > 1700)
    return fail(s, "The result is too large");
  long double r = 1;
  for (int i = 2; i <= (int)v; i++)
    r *= i;
  return r;
}

/* sin(180°) is 0, not 1e-19 */
static long double clean(long double v) { return fabsl(v) < 1e-17L ? 0 : v; }

static long double call(Parser *s, const char *name, long double v)
{
  const long double pi = acosl(-1.0L);
  long double in = s->degrees ? v * pi / 180 : v, out = s->degrees ? 180 / pi : 1;
  s->expression = TRUE;
  if (!strcmp(name, "sin")) return clean(sinl(in));
  if (!strcmp(name, "cos")) return clean(cosl(in));
  if (!strcmp(name, "tan")) return clean(cosl(in)) == 0 ? fail(s, "The tangent has no value here") : clean(tanl(in));
  if (!strcmp(name, "asin")) return fabsl(v) > 1 ? fail(s, "The value must be between -1 and 1") : asinl(v) * out;
  if (!strcmp(name, "acos")) return fabsl(v) > 1 ? fail(s, "The value must be between -1 and 1") : acosl(v) * out;
  if (!strcmp(name, "atan")) return atanl(v) * out;
  if (!strcmp(name, "sinh")) return sinhl(v);
  if (!strcmp(name, "cosh")) return coshl(v);
  if (!strcmp(name, "tanh")) return tanhl(v);
  if (!strcmp(name, "sqrt")) return v < 0 ? fail(s, "Negative numbers have no real root") : sqrtl(v);
  if (!strcmp(name, "cbrt")) return cbrtl(v);
  if (!strcmp(name, "ln")) return v <= 0 ? fail(s, "Logarithms need a positive number") : logl(v);
  if (!strcmp(name, "log")) return v <= 0 ? fail(s, "Logarithms need a positive number") : log10l(v);
  if (!strcmp(name, "log2")) return v <= 0 ? fail(s, "Logarithms need a positive number") : log2l(v);
  if (!strcmp(name, "exp")) return expl(v);
  if (!strcmp(name, "abs")) return fabsl(v);
  if (!strcmp(name, "round")) return roundl(v);
  if (!strcmp(name, "floor")) return floorl(v);
  if (!strcmp(name, "ceil")) return ceill(v);
  return fail(s, "Unknown function");
}

/* Most operands fit in this buffer, even after normalizing separators and
 * exponent spelling. Only an exceptionally long token needs a heap string. */
enum { NUMBER_LOCAL_SIZE = 64 };
G_ALWAYS_INLINE
static inline void number_append(char local[NUMBER_LOCAL_SIZE], guint *len, GString **overflow, char c)
{
  if (G_LIKELY(*len < NUMBER_LOCAL_SIZE - 1)) {
    local[(*len)++] = c;
  } else {
    if (!*overflow)
      *overflow = g_string_new_len(local, *len);
    g_string_append_c(*overflow, c);
  }
}

static long double number(Parser *s)
{
  long double v = 0;
  if (s->p[0] == '0' && (s->p[1] == 'x' || s->p[1] == 'X' || s->p[1] == 'b' || s->p[1] == 'B') && g_ascii_isxdigit(s->p[2])) {
    s->expression = TRUE;
    int base = s->p[1] == 'x' || s->p[1] == 'X' ? 16 : 2;
    for (s->p += 2; g_ascii_isxdigit(*s->p); s->p++) {
      if (g_ascii_xdigit_value(*s->p) >= base)
        return fail(s, "This is not a number");
      v = v * base + g_ascii_xdigit_value(*s->p);
    }
    return v;
  }
  /* Digits are collected and converted at once, for correct rounding. */
  char local[NUMBER_LOCAL_SIZE];
  guint len = 0;
  g_autoptr(GString) overflow = NULL;
  gboolean point = FALSE, any = FALSE, exponent = FALSE;
  for (;; s->p++) {
    if (g_ascii_isdigit(*s->p)) {
      any = TRUE;
      number_append(local, &len, &overflow, *s->p);
    } else if ((*s->p == '.' || *s->p == ',') && !point) {
      point = TRUE;
      number_append(local, &len, &overflow, '.');
    } else if (*s->p == '_' && any) {
      continue;
    } else if (any && starts_with(s->p, "\u202f") && g_ascii_isdigit(s->p[3])) {
      s->p += 2; /* the separator calc_format uses */
    } else {
      break;
    }
  }
  if (!any)
    return fail(s, "This is not a number");
  if ((*s->p == 'e' || *s->p == 'E') &&
      (g_ascii_isdigit(s->p[1]) || ((s->p[1] == '-' || s->p[1] == '+') && g_ascii_isdigit(s->p[2])))) {
    s->expression = TRUE;
    exponent = TRUE;
    number_append(local, &len, &overflow, 'e');
    for (s->p++; g_ascii_isdigit(*s->p) || *s->p == '-' || *s->p == '+'; s->p++) {
      number_append(local, &len, &overflow, *s->p);
      if (!g_ascii_isdigit(s->p[1]))
        { s->p++; break; }
    }
  }
  /* Up to 15 decimal digits are exactly representable (10^15 < 2^50).
   * No locale conversion is needed for a normalized plain integer. */
  if (FLT_RADIX == 2 && LDBL_MANT_DIG >= 50 && !point && !exponent && !overflow && len <= 15) {
    guint64 integer = 0;
    for (guint i = 0; i < len; i++)
      integer = integer * 10 + (local[i] - '0');
    return (long double)integer;
  }
  /* strtold() follows LC_NUMERIC. Our normalized form always uses '.', so
   * replace it with the locale's decimal separator before converting, and
   * require the whole token to be consumed. */
  local[len] = '\0';
  char *digits = overflow ? overflow->str : local;
  const char *sep = localeconv()->decimal_point;
  if (!sep || !*sep)
    sep = ".";
  const char *text = digits;
  g_autofree char *localized = NULL;
  if (strcmp(sep, ".") != 0) {
    char *dot = strchr(digits, '.');
    if (dot) {
      if (!sep[1]) {
        *dot = sep[0];
      } else {
        size_t prefix = (size_t)(dot - digits);
        size_t suffix = strlen(dot + 1);
        size_t plen = strlen(sep);
        localized = g_malloc(prefix + plen + suffix + 1);
        memcpy(localized, digits, prefix);
        memcpy(localized + prefix, sep, plen);
        memcpy(localized + prefix + plen, dot + 1, suffix + 1);
        text = localized;
      }
    }
  }
  char *end;
  v = strtold(text, &end);
  if (end == text || *end)
    return fail(s, "This is not a number");
  return v;
}

static long double power(Parser *s);
static long double atom(Parser *s);

static long double parse_atom(Parser *s)
{
  skip(s);
  if (take(s, "(")) {
    long double v = sum(s);
    skip(s);
    if ((*s->p || s->search) && !take(s, ")")) /* only Calculator auto-closes a final parenthesis */
      return fail(s, "A “)” is missing");
    return v;
  }
  if (take(s, "√"))
    return call(s, "sqrt", power(s));
  if (take(s, "π"))
    return acosl(-1.0L);
  if (g_ascii_isdigit(*s->p) || *s->p == '.' || *s->p == ',')
    return number(s);
  if (g_ascii_isalpha(*s->p)) {
    char name[8] = "";
    guint n = 0;
    const char *start = s->p;
    for (; g_ascii_isalpha(*s->p) || (n && g_ascii_isdigit(*s->p)); s->p++)
      if (n < sizeof name - 1)
        name[n++] = g_ascii_tolower(*s->p);
    if (s->p - start >= (ptrdiff_t)sizeof name)
      return fail(s, "Unknown name");
    if (!strcmp(name, "pi")) return acosl(-1.0L);
    if (!strcmp(name, "e")) return expl(1.0L);
    if (!strcmp(name, "ans") && !s->search) return s->ans;
    skip(s);
    if (*s->p != '(' && !g_ascii_isdigit(*s->p) && !starts_with(s->p, "π"))
      return fail(s, "Unknown name");
    return call(s, name, atom(s));
  }
  return fail(s, *s->p ? "This cannot be calculated" : "Something is missing at the end");
}

/* Signs and exponents recurse through unary(), square roots through atom(). */
static gboolean enter(Parser *s)
{
  if (s->depth < 200) {
    s->depth++;
    return TRUE;
  }
  s->p += strlen(s->p);
  fail(s, "This is too deeply nested");
  return FALSE;
}

static long double atom(Parser *s)
{
  if (!enter(s))
    return 0;
  long double v = parse_atom(s);
  s->depth--;
  return v;
}

static long double postfix(Parser *s)
{
  long double v = atom(s);
  for (;;) {
    if (take(s, "!")) v = factorial(s, v);
    else if (take(s, "²")) v = v * v;
    else if (take(s, "³")) v = v * v * v;
    else return v;
    s->expression = TRUE;
  }
}

static gboolean is_minus(Parser *s) { return take(s, "-") || take(s, "−"); }

static long double unary(Parser *s)
{
  if (!enter(s))
    return 0;
  long double v;
  if (is_minus(s)) v = -unary(s);
  else if (take(s, "+")) v = unary(s);
  else v = power(s);
  s->depth--;
  return v;
}

/* 2^3^2 is 2^9, -2^2 is -4, 2^-1 is a half */
static long double power(Parser *s)
{
  long double base = postfix(s);
  if (!take(s, "^") && !take(s, "**"))
    return base;
  s->expression = TRUE;
  long double e = unary(s);
  if (base == 0 && e < 0)
    return fail(s, "Dividing by zero is not possible");
  long double v = powl(base, e);
  if (isnan(v))
    return fail(s, "This has no real value");
  return v;
}

/* `percent` tells the caller that the product was a bare "10%" */
static long double product(Parser *s, gboolean *percent)
{
  long double v = unary(s);
  *percent = FALSE;
  for (;;) {
    skip(s);
    if (s->p[0] == '%') {
      /* "7 % 3" is the remainder, "10%" is a tenth */
      const char *after = s->p + 1;
      while (*after == ' ')
        after++;
      if (g_ascii_isdigit(*after) || *after == '(' || g_ascii_isalpha(*after)) {
        s->p++;
        long double d = unary(s);
        if (d == 0)
          return fail(s, "Dividing by zero is not possible");
        v = fmodl(v, d);
        *percent = FALSE;
      } else {
        s->p++;
        v /= 100;
        *percent = TRUE;
      }
    } else if (!starts_with(s->p, "**") && (take(s, "*") || take(s, "×") || take(s, "·"))) {
      v *= unary(s);
      *percent = FALSE;
    } else if (take(s, "/") || take(s, "÷") || take(s, ":")) {
      long double d = unary(s);
      if (d == 0)
        return fail(s, s->error ? s->error : "Dividing by zero is not possible");
      v /= d;
      *percent = FALSE;
    } else if (*s->p == '(' || starts_with(s->p, "π") || starts_with(s->p, "√") || g_ascii_isalpha(*s->p)) {
      v *= power(s); /* 2(3+4), 2π */
      *percent = FALSE;
    } else {
      return v;
    }
    s->expression = TRUE;
    if (s->error)
      return 0;
  }
}

static long double sum(Parser *s)
{
  gboolean percent;
  long double v = product(s, &percent);
  while (!s->error) {
    int sign = take(s, "+") ? 1 : is_minus(s) ? -1 : 0;
    if (!sign)
      break;
    s->expression = TRUE;
    long double d = product(s, &percent);
    v += sign * (percent ? v * d : d); /* 200 + 10% is 220 */
  }
  return v;
}

static gboolean evaluate(const char *text, gboolean degrees, long double ans, gboolean search,
                         long double *result, const char **error)
{
  Parser s = { .p = text, .degrees = degrees, .ans = ans, .search = search };
  s.expression = take(&s, "=");
  long double v = sum(&s);
  skip(&s);
  if (!s.error && *s.p)
    fail(&s, *s.p == ')' ? "There is a “)” too many" : "This cannot be calculated");
  if (!s.error && !isfinite(v))
    fail(&s, "The result is too large");
  if (error)
    *error = s.error;
  if (s.error || (search && !s.expression))
    return FALSE;
  *result = v;
  return TRUE;
}

gboolean calc_eval(const char *text, gboolean degrees, long double ans, long double *result, const char **error)
{
  return evaluate(text, degrees, ans, FALSE, result, error);
}

char *calc_search(const char *text)
{
  long double v;
  return evaluate(text, TRUE, 0, TRUE, &v, NULL) ? calc_format(v, FALSE) : NULL;
}

char *calc_format(long double v, gboolean group)
{
  char buf[64];
  if (v == 0)
    return g_strdup("0"); /* never "-0" */
  long double a = fabsl(v);
  g_snprintf(buf, sizeof buf, "%.*Lg", 15, v);
  if (a >= 1e15L && a < 1e18L && v == floorl(v))
    g_snprintf(buf, sizeof buf, "%.0Lf", v); /* long double holds these exactly */
  /* Always present a decimal point as '.', as the parser expects, even when
   * LC_NUMERIC uses another separator. */
  const char *sep = localeconv()->decimal_point;
  if (sep && *sep && strcmp(sep, ".") != 0) {
    char *dot = strstr(buf, sep);
    if (dot) {
      size_t plen = strlen(sep);
      *dot = '.';
      if (plen > 1)
        memmove(dot + 1, dot + plen, strlen(dot + plen) + 1);
    }
  }
  if (!group || strchr(buf, 'e'))
    return g_strdup(buf);
  GString *out = g_string_new(*buf == '-' ? "-" : NULL);
  const char *digits = buf + (*buf == '-');
  size_t n = strcspn(digits, ".");
  for (size_t i = 0; i < n; i++) {
    if (i && (n - i) % 3 == 0)
      g_string_append(out, "\u202f");
    g_string_append_c(out, digits[i]);
  }
  g_string_append(out, digits + n);
  return g_string_free(out, FALSE);
}
