/* Shared expression evaluator for Calculator and Start. */
#pragma once
#include <glib.h>

/* Evaluates "2+3×(4−1)", "sqrt(2)", "5!", "200+10%", "0x1f", "1e3". `degrees` is for the
 * trigonometric functions. `ans` is the value of "ans". On failure `*error` is a
 * static sentence for people. */
gboolean calc_eval(const char *text, gboolean degrees, long double ans, long double *result, const char **error);
/* Shortest text that shows the value to 15 digits; `group` separates thousands. */
char    *calc_format(long double value, gboolean group);
/* Start accepts complete expressions only. Returns a copyable result or NULL. */
char    *calc_search(const char *text);
