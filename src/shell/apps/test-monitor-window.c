/* The real window's sampling sources must follow its visibility. */
#define main monitor_main
#include "monitor.c"
#undef main

static void drain(void)
{
  while (g_main_context_iteration(NULL, FALSE))
    ;
}

static gboolean sample_ready(Monitor *m)
{
  return m->timer && m->last_time > 0 && !m->sample_task;
}

static gboolean wait_until(Monitor *m, gboolean (*ready)(Monitor *), guint timeout_ms)
{
  gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
  for (;;) {
    drain();
    if (ready(m))
      return TRUE;
    if (g_get_monotonic_time() >= end)
      return FALSE;
    g_usleep(1000);
  }
}

static void test_window_sampling(void)
{
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestMonitor", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  on_activate(G_APPLICATION(app), NULL);
  GtkWindow *w = gtk_application_get_windows(GTK_APPLICATION(app))->data;
  Monitor *m = g_object_get_data(G_OBJECT(w), "monitor");
  g_assert_true(wait_until(m, sample_ready, 2000));
  g_assert_cmpint(m->last_time, >, 0);
  g_assert_cmpuint(m->timer, !=, 0);
  guint old_timer = m->timer;
  GtkWidget *graphs[] = { m->cpu.area, m->memory.area, m->disk.area, m->net.area };
  for (guint i = 0; i < G_N_ELEMENTS(graphs); i++)
    g_assert_cmpstr(gtk_widget_get_tooltip_text(graphs[i]), ==, history_note);

  gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
  drain();
  g_assert_null(g_main_context_find_source_by_id(NULL, old_timer));
  g_assert_cmpuint(m->initial, ==, 0);
  g_assert_cmpuint(m->timer, ==, 0);
  g_assert_cmpint(m->last_time, ==, 0);
  g_assert_cmpuint(m->old_total, ==, 0);
  g_assert_null(m->sample_task);

  /* Hide again before a newly mapped window runs its idle sample. */
  gtk_window_present(w);
  g_assert_cmpuint(m->initial, !=, 0);
  guint initial = m->initial;
  gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
  drain();
  g_assert_null(g_main_context_find_source_by_id(NULL, initial));
  g_assert_cmpint(m->last_time, ==, 0);

  /* The first sample after the pause sets a baseline, not a graph rate. */
  m->cpu.a[HISTORY - 1] = 31.0;
  gtk_window_present(w);
  g_assert_true(wait_until(m, sample_ready, 2000));
  g_assert_cmpuint(m->initial, ==, 0);
  g_assert_cmpint(m->last_time, >, 0);
  g_assert_cmpfloat(m->cpu.a[HISTORY - 1], ==, 31.0);
  guint timer = m->timer;
  g_assert_cmpuint(timer, !=, 0);
  /* Redundant visibility notifications must not install another timer. */
  g_object_notify(G_OBJECT(w), "suspended");
  g_assert_cmpuint(m->timer, ==, timer);
  g_assert_cmpuint(m->initial, ==, 0);
  gtk_window_destroy(w);
  drain();
  g_assert_null(g_main_context_find_source_by_id(NULL, timer));
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  adw_init();
  g_test_add_func("/monitor/window-sampling", test_window_sampling);
  return g_test_run();
}
