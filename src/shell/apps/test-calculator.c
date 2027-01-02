/* Exercise Calculator's editing behaviour after a result is shown. */
#define main calculator_main
#include "calculator.c"
#undef main

typedef struct { AdwApplication *app; Calc *calc; } Fixture;

static Fixture open_calculator(const char *id)
{
  Fixture f = { 0 };
  f.app = adw_application_new(id, G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(f.app), NULL, NULL));
  on_activate(G_APPLICATION(f.app), NULL);
  while (g_main_context_iteration(NULL, FALSE))
    ;
  GtkWindow *window = gtk_application_get_active_window(GTK_APPLICATION(f.app));
  if (!window) {
    GList *windows = gtk_application_get_windows(GTK_APPLICATION(f.app));
    window = windows ? windows->data : NULL;
  }
  g_assert_nonnull(window);
  f.calc = g_object_get_data(G_OBJECT(window), "calc");
  g_assert_nonnull(f.calc);
  return f;
}

static void close_calculator(Fixture *f)
{
  gtk_window_close(GTK_WINDOW(f->calc->window));
  while (g_main_context_iteration(NULL, FALSE))
    ;
  g_clear_object(&f->app);
}

static void press(Calc *c, guint key) { on_key(NULL, key, 0, 0, c); }
static const char *entry_text(Calc *c) { return gtk_editable_get_text(GTK_EDITABLE(c->entry)); }

/* GtkText caps an entry at 65534 characters; repeated 1700! terms make the
 * parse long enough (tens of ms) to observe it still running off-thread. */
static char *slow_expression(guint terms)
{
  char *text = g_malloc((gsize)terms * 6 + 1), *p = text;
  for (guint i = 0; i < terms; i++) {
    if (i)
      *p++ = '+';
    memcpy(p, "1700!", 5);
    p += 5;
  }
  *p = '\0';
  return text;
}

static char *slow_result(guint terms)
{
  long double term = 1;
  for (int i = 2; i <= 1700; i++)
    term *= i;
  long double sum = 0;
  for (guint i = 0; i < terms; i++)
    sum += term;
  return calc_format(sum, TRUE);
}

static gboolean mark_iterated(gpointer data)
{
  *(gboolean *)data = TRUE;
  return G_SOURCE_REMOVE;
}

static void settle_preview(Calc *c, const char *expected)
{
  gint64 deadline = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
  while ((c->preview_task || c->preview_has_next) && g_get_monotonic_time() < deadline) {
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
  }
  g_assert_null(c->preview_task);
  g_assert_false(c->preview_has_next);
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, expected);
}

static void settle_preview_without(Calc *c, const char *expected, const char *stale)
{
  gint64 deadline = g_get_monotonic_time() + 15 * G_USEC_PER_SEC;
  while ((c->preview_task || c->preview_has_next) && g_get_monotonic_time() < deadline) {
    if (!g_main_context_iteration(NULL, FALSE))
      g_usleep(1000);
    g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), !=, stale);
  }
  g_assert_null(c->preview_task);
  g_assert_false(c->preview_has_next);
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, expected);
}

static void test_preview_does_not_block_main_loop(void)
{
  Fixture f = open_calculator("org.andesite.TestCalculatorPreview");
  Calc *c = f.calc;
  const guint terms = 10000;
  g_autofree char *long_text = slow_expression(terms);
  g_autofree char *long_shown = slow_result(terms);

  /* Normal preview and an invalid expression still update the label. */
  set_text(c, "2+3");
  update(c);
  settle_preview(c, "5");
  /* The previous valid result must not be copied during a newer edit. */
  set_text(c, "4+6");
  update(c);
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, "");
  g_assert_false(gtk_editable_get_selection_bounds(GTK_EDITABLE(c->entry), NULL, NULL));
  g_assert_false(on_key(NULL, GDK_KEY_c, 0, GDK_CONTROL_MASK, c));
  settle_preview(c, "10");
  g_assert_true(on_key(NULL, GDK_KEY_c, 0, GDK_CONTROL_MASK, c));
  set_text(c, "2+");
  update(c);
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, "");
  g_assert_false(on_key(NULL, GDK_KEY_c, 0, GDK_CONTROL_MASK, c));
  settle_preview(c, "");
  g_assert_false(on_key(NULL, GDK_KEY_c, 0, GDK_CONTROL_MASK, c));

  /* A long preview is parsed off the main thread; update returns with the
   * preview pending and other main-context work runs meanwhile. */
  set_text(c, long_text);
  update(c);
  g_assert_nonnull(c->preview_task);
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, "");
  gboolean iterated = FALSE;
  g_idle_add_full(G_PRIORITY_HIGH, mark_iterated, &iterated, NULL);
  g_main_context_iteration(NULL, FALSE);
  g_assert_true(iterated);
  g_assert_nonnull(c->preview_task);
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, "");
  settle_preview(c, long_shown);

  /* A stale long result must not overwrite a newer edit. */
  set_text(c, "");
  update(c);
  set_text(c, long_text);
  update(c);
  g_assert_nonnull(c->preview_task);
  set_text(c, "2+3");
  update(c);
  g_assert_true(c->preview_has_next);
  settle_preview_without(c, "5", long_shown);
  g_assert_cmpstr(entry_text(c), ==, "2+3");

  /* "=" cancels a pending preview; its late result cannot replace the answer. */
  set_text(c, "");
  update(c);
  set_text(c, long_text);
  update(c);
  g_assert_nonnull(c->preview_task);
  set_text(c, "4+6");
  equals(c);
  g_assert_cmpstr(entry_text(c), ==, "10");
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, "10");
  g_assert_true(c->fresh);
  /* The answer from "=" is current even if a cancelled worker is unwinding. */
  g_assert_true(on_key(NULL, GDK_KEY_c, 0, GDK_CONTROL_MASK, c));
  settle_preview_without(c, "10", long_shown);
  g_assert_true(c->fresh);

  close_calculator(&f);
}

static void test_edit_after_result(void)
{
  Fixture f = open_calculator("org.andesite.TestCalculator");
  Calc *c = f.calc;

  /* A digit after = starts a new calculation. */
  set_text(c, "12");
  equals(c);
  g_assert_true(c->fresh);
  g_assert_cmpstr(entry_text(c), ==, "12");
  press(c, GDK_KEY_7);
  g_assert_cmpstr(entry_text(c), ==, "7");

  /* An operator continues with the result. */
  set_text(c, "2+3");
  equals(c);
  g_assert_cmpstr(entry_text(c), ==, "5");
  press(c, GDK_KEY_plus);
  press(c, GDK_KEY_1);
  g_assert_cmpstr(entry_text(c), ==, "5+1");
  equals(c);
  g_assert_cmpstr(entry_text(c), ==, "6");

  /* The keypad equals key evaluates instead of inserting a literal '='. */
  set_text(c, "2+2");
  press(c, GDK_KEY_KP_Equal);
  g_assert_cmpstr(entry_text(c), ==, "4");
  g_assert_true(c->fresh);
  g_assert_cmpstr(gtk_label_get_label(GTK_LABEL(c->result)), ==, "4");
  press(c, GDK_KEY_Return);
  g_assert_cmpstr(entry_text(c), ==, "4");

  /* Moving into the result and typing edits it in place. */
  set_text(c, "123");
  equals(c);
  g_assert_true(c->fresh);
  gtk_editable_set_position(GTK_EDITABLE(c->entry), 0);
  g_assert_false(c->fresh);
  press(c, GDK_KEY_4);
  g_assert_cmpstr(entry_text(c), ==, "4123");

  /* Changing degrees/radians does not make the next digit append to the result. */
  set_text(c, "5");
  equals(c);
  g_assert_true(c->fresh);
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c->deg), FALSE);
  g_assert_true(c->fresh);
  press(c, GDK_KEY_7);
  g_assert_cmpstr(entry_text(c), ==, "7");
  gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(c->deg), TRUE);

  /* Selecting part of a result and typing replaces just that part. */
  set_text(c, "123");
  equals(c);
  g_assert_true(c->fresh);
  gtk_editable_select_region(GTK_EDITABLE(c->entry), 0, 1);
  g_assert_false(c->fresh);
  press(c, GDK_KEY_4);
  g_assert_cmpstr(entry_text(c), ==, "423");

  close_calculator(&f);
}

static void test_history_recall_is_fresh(void)
{
  Fixture f = open_calculator("org.andesite.TestCalculatorHistory");
  Calc *c = f.calc;

  set_text(c, "2+3");
  equals(c);
  g_assert_cmpstr(entry_text(c), ==, "5");
  GtkListBoxRow *row = gtk_list_box_get_row_at_index(GTK_LIST_BOX(c->history), 0);
  g_assert_nonnull(row);
  g_signal_emit_by_name(c->history, "row-activated", row);
  g_assert_true(c->fresh);
  g_assert_cmpstr(entry_text(c), ==, "5");

  /* Recalling a history value behaves like a shown result: a digit starts over. */
  press(c, GDK_KEY_7);
  g_assert_cmpstr(entry_text(c), ==, "7");

  close_calculator(&f);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  adw_init();
  g_test_add_func("/calculator/edit-after-result", test_edit_after_result);
  g_test_add_func("/calculator/history-recall-is-fresh", test_history_recall_is_fresh);
  g_test_add_func("/calculator/preview-does-not-block", test_preview_does_not_block_main_loop);
  return g_test_run();
}
