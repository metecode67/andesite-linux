/* The real window's sampling sources must follow its visibility. */
#include "andesite.h"
#include "procs.h"
#include <gio/gdesktopappinfo.h>
#include <pwd.h>

static GList *test_get_apps(void);
static GPtrArray *test_get_procs(void);
static void test_get_machine(Machine *m);
static struct passwd *test_getpwuid(uid_t uid);
#define g_app_info_get_all test_get_apps
#define procs_read test_get_procs
#define machine_read test_get_machine
#define getpwuid test_getpwuid
#define main monitor_main
#include "monitor.c"
#undef main
#undef getpwuid
#undef machine_read
#undef procs_read
#undef g_app_info_get_all

static void drain(void)
{
  while (g_main_context_iteration(NULL, FALSE))
    ;
}

static gboolean sample_ready(Monitor *m)
{
  return m->timer && m->last_time > 0 && !m->sample_task;
}

static gboolean startup_ready(Monitor *m) { return sample_ready(m) && m->apps; }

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
  g_assert_true(wait_until(m, startup_ready, 5000));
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

/* The fixture can hold a catalogue read across mapping, hiding or closing
 * the window. The GUI thread must never wait on it, including on failure. */
static GMutex gate;
static GCond released;
static gint calls, finished, allowed;
static gint catalogue_fixture;
static GThread *gui_thread;

/* Blocking user-name lookup fixture. getpwuid() in monitor.c is redirected
 * here; only the synthetic uids of this fixture block, and every call is
 * remembered so the test can tell whether it ran on the GUI thread. */
static gint user_fixture, user_lookup_block, user_lookup_calls, user_lookup_completed;
static GMutex user_lock;
static GCond user_cond;
static GThread *user_lookup_thread;
static gboolean user_lookup_waiting, user_lookup_released;

static guint other_uid(void) { return getuid() == 0 ? 1000 : getuid() + 1; }

static struct passwd *test_getpwuid(uid_t uid)
{
  static struct passwd pw;
  static char name[64];
  if (g_atomic_int_get(&user_fixture)) {
    g_mutex_lock(&user_lock);
    g_atomic_int_inc(&user_lookup_calls);
    if (g_atomic_int_get(&user_lookup_block) && !user_lookup_released) {
      user_lookup_waiting = TRUE;
      user_lookup_thread = g_thread_self();
      g_cond_broadcast(&user_cond);
      gint64 end = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
      while (!user_lookup_released && g_get_monotonic_time() < end)
        g_cond_wait_until(&user_cond, &user_lock, end);
      user_lookup_waiting = FALSE;
    }
    g_mutex_unlock(&user_lock);
  }
  memset(&pw, 0, sizeof pw);
  g_snprintf(name, sizeof name, "user-%u", (unsigned)uid);
  pw.pw_name = name;
  pw.pw_uid = uid;
  if (g_atomic_int_get(&user_fixture))
    g_atomic_int_inc(&user_lookup_completed);
  return &pw;
}

static void begin_user_fixture(void)
{
  g_mutex_lock(&user_lock);
  user_lookup_thread = NULL;
  user_lookup_waiting = FALSE;
  user_lookup_released = FALSE;
  g_mutex_unlock(&user_lock);
  g_atomic_int_set(&user_lookup_calls, 0);
  g_atomic_int_set(&user_lookup_completed, 0);
  g_atomic_int_set(&user_lookup_block, 1);
  g_atomic_int_set(&user_fixture, 1);
}

static void release_user_lookup(void)
{
  g_mutex_lock(&user_lock);
  user_lookup_released = TRUE;
  g_cond_broadcast(&user_cond);
  g_mutex_unlock(&user_lock);
}

static void end_user_fixture(void)
{
  g_atomic_int_set(&user_fixture, 0);
  g_atomic_int_set(&user_lookup_block, 0);
}

static gboolean user_lookup_pending(Monitor *m)
{
  (void)m;
  g_mutex_lock(&user_lock);
  gboolean waiting = user_lookup_waiting;
  g_mutex_unlock(&user_lock);
  return waiting;
}

static GThread *pending_lookup_thread(void)
{
  g_mutex_lock(&user_lock);
  GThread *thread = user_lookup_thread;
  g_mutex_unlock(&user_lock);
  return thread;
}

static gboolean user_names_resolved(Monitor *m)
{
  if (!m || m->last_time <= 0 || m->sample_task)
    return FALSE;
  Item *mine = g_hash_table_lookup(m->items, GINT_TO_POINTER(4300));
  Item *theirs = g_hash_table_lookup(m->items, GINT_TO_POINTER(4301));
  if (!mine || !theirs)
    return FALSE;
  g_autofree char *a = g_strdup_printf("user-%u", (unsigned)getuid());
  g_autofree char *b = g_strdup_printf("user-%u", other_uid());
  return !g_strcmp0(mine->user, a) && !g_strcmp0(theirs->user, b);
}

static gboolean user_lookups_completed(Monitor *m)
{
  (void)m;
  return g_atomic_int_get(&user_lookup_completed) >= 1;
}

static gboolean count_tick(gpointer data)
{
  (*(int *)data)++;
  return G_SOURCE_REMOVE;
}

static GDesktopAppInfo *desktop_entry(const char *exe, const char *title, gboolean hidden)
{
  g_autoptr(GKeyFile) key = g_key_file_new();
  g_key_file_set_string(key, "Desktop Entry", "Type", "Application");
  g_key_file_set_string(key, "Desktop Entry", "Name", title);
  g_key_file_set_string(key, "Desktop Entry", "Exec", exe);
  g_key_file_set_string(key, "Desktop Entry", "Icon", "utilities-terminal");
  g_key_file_set_boolean(key, "Desktop Entry", "NoDisplay", hidden);
  return g_desktop_app_info_new_from_keyfile(key);
}

static GList *test_get_apps(void)
{
  if (g_atomic_int_get(&user_fixture))
    return NULL;
  if (!g_atomic_int_get(&catalogue_fixture))
    return g_app_info_get_all();
  g_assert_true(g_thread_self() != gui_thread);
  g_mutex_lock(&gate);
  int n = ++calls;
  gint64 end = g_get_monotonic_time() + 5 * G_USEC_PER_SEC;
  while (allowed < n)
    g_assert_true(g_cond_wait_until(&released, &gate, end));
  g_mutex_unlock(&gate);
  GList *out = NULL;
  out = g_list_prepend(out, desktop_entry("/bin/true", "Alpha", FALSE));
  out = g_list_prepend(out, desktop_entry("/bin/false", "Zulu", FALSE));
  out = g_list_prepend(out, desktop_entry("/bin/sh", "An unrelated shell app", FALSE));
  out = g_list_prepend(out, desktop_entry("/bin/cat", "Hidden entry", TRUE));
  g_atomic_int_inc(&finished);
  return out;
}

static int fixture_command_pid;
static const char *fixture_command;

static GPtrArray *test_get_procs(void)
{
  if (g_atomic_int_get(&user_fixture)) {
    const char *names[] = { "mine", "theirs" };
    guint uids[] = { getuid(), other_uid() };
    GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)proc_free);
    for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
      Proc *p = g_new0(Proc, 1);
      p->pid = 4300 + i;
      p->uid = uids[i];
      p->start = 1;
      p->name = g_strdup(names[i]);
      p->command = g_strdup(names[i]);
      p->memory = 4096;
      p->state = 'S';
      g_ptr_array_add(out, p);
    }
    return out;
  }
  if (!g_atomic_int_get(&catalogue_fixture))
    return procs_read();
  const char *names[] = { "true", "false", "sh", "cat" };
  GPtrArray *out = g_ptr_array_new_with_free_func((GDestroyNotify)proc_free);
  for (guint i = 0; i < G_N_ELEMENTS(names); i++) {
    Proc *p = g_new0(Proc, 1);
    p->pid = 4200 + i;
    p->uid = getuid();
    p->start = 1;
    p->name = g_strdup(names[i]);
    p->command = g_strdup(p->pid == fixture_command_pid && fixture_command
                          ? fixture_command : names[i]);
    g_ptr_array_add(out, p);
  }
  return out;
}

static void test_get_machine(Machine *m)
{
  if (g_atomic_int_get(&user_fixture) || g_atomic_int_get(&catalogue_fixture))
    *m = (Machine){ .cpus = 2, .all_total = 1000 };
  else
    machine_read(m);
}

static void begin_catalogue_fixture(void)
{
  fixture_command_pid = 0;
  fixture_command = NULL;
  g_mutex_lock(&gate);
  calls = allowed = 0;
  g_atomic_int_set(&finished, 0);
  g_atomic_int_set(&catalogue_fixture, TRUE);
  g_mutex_unlock(&gate);
}

static void release_read(int n)
{
  g_mutex_lock(&gate);
  allowed = n;
  g_cond_broadcast(&released);
  g_mutex_unlock(&gate);
}

static int reads_started(void)
{
  g_mutex_lock(&gate);
  int n = calls;
  g_mutex_unlock(&gate);
  return n;
}

static gboolean has_raw_rows(Monitor *m) { return m->gen && reads_started() == 1; }
static gboolean has_title(Monitor *m)
{
  Item *it = g_hash_table_lookup(m->items, GINT_TO_POINTER(4200));
  return it && it->title;
}
static gboolean second_read(Monitor *m) { return reads_started() == 2; }
static gboolean both_finished(Monitor *m) { return g_atomic_int_get(&finished) == 2; }

static gboolean has_alpha_label(GtkWidget *w)
{
  if (GTK_IS_LABEL(w) && !strcmp(gtk_label_get_label(GTK_LABEL(w)), "Alpha"))
    return TRUE;
  for (GtkWidget *child = gtk_widget_get_first_child(w); child; child = gtk_widget_get_next_sibling(child))
    if (has_alpha_label(child))
      return TRUE;
  return FALSE;
}

static gboolean alpha_is_visible(Monitor *m) { return has_alpha_label(m->list); }

static void test_catalogue_after_sample(gconstpointer search)
{
  begin_catalogue_fixture();
  /* Each fixture exports its own GTK application object on a real session bus. */
  const char *id = search ? "org.andesite.TestMonitorSearch" : "org.andesite.TestMonitorSort";
  g_autoptr(AdwApplication) app = adw_application_new(id, G_APPLICATION_NON_UNIQUE);
  g_autoptr(GError) error = NULL;
  gboolean registered = g_application_register(G_APPLICATION(app), NULL, &error);
  g_assert_no_error(error);
  g_assert_true(registered);
  on_activate(G_APPLICATION(app), NULL);
  GtkWindow *w = gtk_application_get_windows(GTK_APPLICATION(app))->data;
  Monitor *m = g_object_get_data(G_OBJECT(w), "monitor");
  g_assert_true(wait_until(m, has_raw_rows, 3000));
  g_clear_handle_id(&m->timer, g_source_remove); /* no later sample can finish the test */
  Item *it = g_hash_table_lookup(m->items, GINT_TO_POINTER(4200));
  g_assert_cmpstr(item_title(it), ==, "true");
  gtk_column_view_sort_by_column(GTK_COLUMN_VIEW(m->list), m->columns[0], GTK_SORT_ASCENDING);
  if (search) {
    gtk_editable_set_text(GTK_EDITABLE(m->search), "Alpha");
    filter_changed(m);
    g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 0);
  }
  release_read(1);
  g_assert_true(wait_until(m, has_title, 3000));
  g_assert_true(it == g_hash_table_lookup(m->items, GINT_TO_POINTER(4200)));
  g_assert_cmpstr(it->title, ==, "Alpha");
  g_assert_true(G_IS_ICON(it->icon));
  g_assert_true(wait_until(m, alpha_is_visible, 3000));
  if (search) {
    g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 1);
    /* A row may be tested before the delayed search-changed signal. */
    gtk_editable_set_text(GTK_EDITABLE(m->search), "not Alpha");
    g_assert_false(show_item(it, m));
    gtk_editable_set_text(GTK_EDITABLE(m->search), "Alpha");
    g_assert_true(show_item(it, m));
    gtk_editable_set_text(GTK_EDITABLE(m->search), "");
    filter_changed(m);
  }
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 4);
  g_assert_true(order_is_sorted(m));
  g_assert_null(((Item *)g_hash_table_lookup(m->items, GINT_TO_POINTER(4202)))->title);
  g_assert_null(((Item *)g_hash_table_lookup(m->items, GINT_TO_POINTER(4203)))->title);
  gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
  gtk_window_present(w);
  g_assert_true(wait_until(m, sample_ready, 3000));
  g_assert_cmpint(reads_started(), ==, 1);
  gtk_window_destroy(w);
  drain();
  g_atomic_int_set(&catalogue_fixture, FALSE);
}

static void test_closed_during_catalogue(void)
{
  begin_catalogue_fixture();
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestMonitorClose", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  on_activate(G_APPLICATION(app), NULL);
  GtkWindow *w = gtk_application_get_windows(GTK_APPLICATION(app))->data;
  Monitor *m = g_object_get_data(G_OBJECT(w), "monitor");
  g_assert_true(wait_until(m, has_raw_rows, 3000));
  gtk_widget_set_visible(GTK_WIDGET(w), FALSE);
  gtk_window_present(w);
  drain();
  g_assert_cmpint(reads_started(), ==, 1);
  release_read(1);
  g_assert_true(wait_until(m, second_read, 3000)); /* the cancelled result was not cached */
  GWeakRef owner;
  g_weak_ref_init(&owner, w);
  gtk_window_destroy(w);
  drain();
  g_assert_null(g_weak_ref_get(&owner));
  g_weak_ref_clear(&owner);
  release_read(2);
  g_assert_true(wait_until(NULL, both_finished, 3000));
  g_assert_cmpint(reads_started(), ==, 2);
  g_atomic_int_set(&catalogue_fixture, FALSE);
}

static void test_command_change_refilters(void)
{
  begin_catalogue_fixture();
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestMonitorCommand", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  on_activate(G_APPLICATION(app), NULL);
  GtkWindow *w = gtk_application_get_windows(GTK_APPLICATION(app))->data;
  Monitor *m = g_object_get_data(G_OBJECT(w), "monitor");
  g_assert_true(wait_until(m, has_raw_rows, 3000));
  release_read(1);
  g_assert_true(wait_until(m, startup_ready, 3000));
  g_clear_handle_id(&m->timer, g_source_remove);

  gtk_editable_set_text(GTK_EDITABLE(m->search), "foo --new");
  filter_changed(m);
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 0);

  Machine now;
  test_get_machine(&now);
  fixture_command_pid = 4202;
  fixture_command = "foo --new";
  g_autoptr(GPtrArray) procs = test_get_procs();
  refresh_processes(m, TRUE, &now, procs);
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 1);

  fixture_command = "sh";
  g_clear_pointer(&procs, g_ptr_array_unref);
  procs = test_get_procs();
  refresh_processes(m, TRUE, &now, procs);
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 0);

  fixture_command_pid = 0;
  fixture_command = NULL;
  gtk_window_destroy(w);
  drain();
  g_atomic_int_set(&catalogue_fixture, FALSE);
}

static void test_user_lookup_off_main_loop(void)
{
  begin_user_fixture();
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestMonitorUsers", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  on_activate(G_APPLICATION(app), NULL);
  GtkWindow *w = gtk_application_get_windows(GTK_APPLICATION(app))->data;
  Monitor *m = g_object_get_data(G_OBJECT(w), "monitor");
  GThread *main_thread = g_thread_self();

  g_assert_true(wait_until(m, user_lookup_pending, 3000));
  g_assert_true(pending_lookup_thread() != main_thread);

  /* The blocked passwd lookup must not stop other main-loop work. */
  int ticks = 0;
  g_timeout_add(10, count_tick, &ticks);
  gint64 deadline = g_get_monotonic_time() + G_USEC_PER_SEC;
  while (!ticks && g_get_monotonic_time() < deadline) {
    drain();
    g_usleep(1000);
  }
  g_assert_cmpint(ticks, ==, 1);
  g_assert_true(user_lookup_pending(NULL));

  release_user_lookup();
  g_assert_true(wait_until(m, user_names_resolved, 3000));
  Item *mine = g_hash_table_lookup(m->items, GINT_TO_POINTER(4300));
  Item *theirs = g_hash_table_lookup(m->items, GINT_TO_POINTER(4301));
  g_assert_true(mine->own);
  g_assert_false(theirs->own);
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 1);

  /* All users still reveals the other account, with its resolved name. */
  g_action_group_change_action_state(G_ACTION_GROUP(m->window), "all-users", g_variant_new_boolean(TRUE));
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->selection)), ==, 2);
  g_autofree char *expected = g_strdup_printf("user-%u", other_uid());
  g_assert_cmpstr(g_hash_table_lookup(m->users, GUINT_TO_POINTER(other_uid())), ==, expected);

  gtk_window_destroy(w);
  drain();
  end_user_fixture();
}

static void test_closed_during_user_lookup(void)
{
  begin_user_fixture();
  g_autoptr(AdwApplication) app = adw_application_new("org.andesite.TestMonitorUserClose", G_APPLICATION_NON_UNIQUE);
  g_assert_true(g_application_register(G_APPLICATION(app), NULL, NULL));
  on_activate(G_APPLICATION(app), NULL);
  GtkWindow *w = gtk_application_get_windows(GTK_APPLICATION(app))->data;
  Monitor *m = g_object_get_data(G_OBJECT(w), "monitor");
  g_assert_true(wait_until(m, user_lookup_pending, 3000));

  GWeakRef owner;
  g_weak_ref_init(&owner, w);
  gtk_window_destroy(w);
  drain();
  g_assert_null(g_weak_ref_get(&owner));
  g_weak_ref_clear(&owner);

  /* The worker finishes after the window and its user cache are gone. */
  release_user_lookup();
  g_assert_true(wait_until(NULL, user_lookups_completed, 3000));
  for (int i = 0; i < 50; i++) {
    drain();
    g_usleep(1000);
  }
  g_assert_false(user_lookup_pending(NULL));
  end_user_fixture();
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  adw_init();
  gui_thread = g_thread_self();
  g_mutex_init(&user_lock);
  g_cond_init(&user_cond);
  g_test_add_func("/monitor/window-sampling", test_window_sampling);
  g_test_add_data_func("/monitor/catalogue-refilters", GINT_TO_POINTER(1), test_catalogue_after_sample);
  g_test_add_data_func("/monitor/catalogue-resorts", NULL, test_catalogue_after_sample);
  g_test_add_func("/monitor/closed-during-catalogue", test_closed_during_catalogue);
  g_test_add_func("/monitor/command-change-refilters", test_command_change_refilters);
  g_test_add_func("/monitor/user-lookup-off-main-loop", test_user_lookup_off_main_loop);
  g_test_add_func("/monitor/closed-during-user-lookup", test_closed_during_user_lookup);
  return g_test_run();
}
