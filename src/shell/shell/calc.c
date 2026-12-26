/* A calculator for the search field: + - * / % ^, brackets, functions, constants. */
#include <glib.h>
#include <math.h>
#include <string.h>

typedef struct { const char *p; gboolean ok; int ops, depth; } Parser;
static double sum(Parser *s);

static void skip(Parser *s) { while (g_ascii_isspace(*s->p)) s->p++; }

static gboolean take(Parser *s, const char *token)
{
    skip(s);
    if (!g_str_has_prefix(s->p, token))
        return FALSE;
    s->p += strlen(token);
    return TRUE;
}

static double fail(Parser *s) { s->ok = FALSE; return 0; }

static double word(Parser *s)
{
    static const struct { const char *name; double (*fn)(double); } functions[] = {
        { "sqrt", sqrt }, { "sin", sin }, { "cos", cos }, { "tan", tan }, { "asin", asin }, { "acos", acos },
        { "atan", atan }, { "ln", log }, { "log", log10 }, { "log2", log2 }, { "exp", exp }, { "abs", fabs },
        { "round", round }, { "floor", floor }, { "ceil", ceil } };
    char name[8];
    gsize n = 0;
    while (g_ascii_isalnum(s->p[n]) && n < sizeof name - 1) {
        name[n] = g_ascii_tolower(s->p[n]);
        n++;
    }
    name[n] = 0;
    s->p += n;
    if (g_str_equal(name, "pi")) return G_PI;
    if (g_str_equal(name, "e")) return G_E;
    for (gsize i = 0; i < G_N_ELEMENTS(functions); i++)
        if (g_str_equal(name, functions[i].name)) {
            if (!take(s, "("))
                return fail(s);
            s->ops++;
            double v = functions[i].fn(sum(s));
            return take(s, ")") ? v : fail(s);
        }
    return fail(s);
}

static double value(Parser *s)
{
    skip(s);
    if (++s->depth > 100)
        return fail(s);
    double v;
    if (take(s, "(")) {
        v = sum(s);
        if (!take(s, ")")) v = fail(s);
    } else if (take(s, "√")) {
        s->ops++;
        v = sqrt(value(s));
    } else if (take(s, "π")) {
        v = G_PI;
    } else if (g_ascii_isdigit(*s->p) || *s->p == '.' || *s->p == ',') {
        /* A comma is a decimal point too; "0x1f" is accepted. */
        char number[64];
        gsize n = 0;
        gboolean hex = s->p[0] == '0' && (s->p[1] == 'x' || s->p[1] == 'X');
        while (n < sizeof number - 1 && (g_ascii_isdigit(s->p[n]) || s->p[n] == '.' || s->p[n] == ',' ||
               (hex && (g_ascii_isxdigit(s->p[n]) || n == 1)))) {
            number[n] = s->p[n] == ',' ? '.' : s->p[n];
            n++;
        }
        number[n] = 0;
        char *end;
        v = hex ? (double)g_ascii_strtoull(number, &end, 16) : g_ascii_strtod(number, &end);
        if (*end || end == number) v = fail(s);
        if (hex) s->ops++;
        s->p += n;
    } else if (g_ascii_isalpha(*s->p)) {
        v = word(s);
    } else {
        v = fail(s);
    }
    s->depth--;
    skip(s);
    /* "7%" is 0.07, but "7 % 3" is the remainder. */
    if (*s->p == '%') {
        const char *q = s->p + 1;
        while (g_ascii_isspace(*q)) q++;
        if (!*q || strchr("+-*/)^", *q)) {
            s->p++;
            s->ops++;
            v /= 100;
        }
    }
    return v;
}

static double sign(Parser *s);

static double power(Parser *s)
{
    double base = value(s);
    if (take(s, "**") || take(s, "^")) {
        s->ops++;
        return pow(base, sign(s));
    }
    return base;
}

static double sign(Parser *s)
{
    if (++s->depth > 100)
        return fail(s);
    double v = take(s, "-") ? -sign(s) : take(s, "+") ? sign(s) : power(s);
    s->depth--;
    return v;
}

static double product(Parser *s)
{
    double v = sign(s);
    while (s->ok) {
        if (take(s, "*") || take(s, "×") || take(s, "·")) v *= sign(s);
        else if (take(s, "/") || take(s, "÷")) v /= sign(s);
        else if (take(s, "%")) v = fmod(v, sign(s));
        else break;
        s->ops++;
    }
    return v;
}

static double sum(Parser *s)
{
    double v = product(s);
    while (s->ok) {
        if (take(s, "+")) v += product(s);
        else if (take(s, "-") || take(s, "−")) v -= product(s);
        else break;
        s->ops++;
    }
    return v;
}

gboolean calc_evaluate(const char *text, double *result)
{
    Parser s = { .p = text, .ok = TRUE };
    double v = sum(&s);
    skip(&s);
    /* A lone number or name is not a question. */
    if (!s.ok || *s.p || !s.ops || !isfinite(v))
        return FALSE;
    *result = v;
    return TRUE;
}
