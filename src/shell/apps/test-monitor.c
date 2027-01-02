/* Exercise System Monitor's process list bookkeeping without a display.
 * The /proc reader is replaced with synthetic snapshots so CPU percentages
 * and the interval across hidden tabs are deterministic. */
#define main monitor_main
#include "monitor.c"
#undef main
#include <sys/wait.h>

static GPtrArray *batch;
static gboolean read_called;
static guint freed_samples;

/* Slow sampling controls for the asynchronous main-loop test. */
static GMutex slow_lock;
static GCond slow_cond;
static gint slow_procs, slow_entered, slow_release;
static guint procs_calls;
static GThread *machine_thread, *procs_thread;

/* A single controllable process lookup for send_signal(). */
static gboolean fixture_present;
static int fixture_pid;
static guint64 fixture_start;
static guint proc_read_calls;

GPtrArray *procs_read(void)
{
  read_called = TRUE;
  procs_calls++;
  procs_thread = g_thread_self();
  if (g_atomic_int_get(&slow_procs)) {
    g_mutex_lock(&slow_lock);
    g_atomic_int_set(&slow_entered, TRUE);
    g_cond_broadcast(&slow_cond);
    gint64 deadline = g_get_monotonic_time() + 2 * G_USEC_PER_SEC;
    while (!g_atomic_int_get(&slow_release) && g_get_monotonic_time() < deadline)
      g_cond_wait_until(&slow_cond, &slow_lock, deadline);
    g_mutex_unlock(&slow_lock);
  }
  GPtrArray *a = batch ? batch : g_ptr_array_new_with_free_func((GDestroyNotify)proc_free);
  batch = NULL;
  return a;
}

void proc_free(Proc *p)
{
  if (!p)
    return;
  freed_samples++;
  g_free(p->name);
  g_free(p->command);
  g_free(p);
}

Proc *proc_read(int pid)
{
  proc_read_calls++;
  if (!fixture_present || pid != fixture_pid)
    return NULL;
  Proc *p = g_new0(Proc, 1);
  p->pid = pid;
  p->start = fixture_start;
  return p;
}
void machine_read(Machine *m)
{
  machine_thread = g_thread_self();
  memset(m, 0, sizeof *m);
}

static void queue_proc(int pid, guint64 start, const char *name, const char *command,
                       guint uid, guint64 ticks, guint64 memory, char state)
{
  if (!batch)
    batch = g_ptr_array_new_with_free_func((GDestroyNotify)proc_free);
  Proc *p = g_new0(Proc, 1);
  p->pid = pid;
  p->ppid = 1;
  p->start = start;
  p->name = g_strdup(name);
  p->command = g_strdup(command);
  p->uid = uid;
  p->ticks = ticks;
  p->memory = memory;
  p->state = state;
  g_ptr_array_add(batch, p);
}

/* The user running these tests may be the first account on the machine. */
static guint alice_uid(void)
{
  return getuid() == 1000 ? 1001 : 1000;
}

static Monitor *monitor_new_for_test(void)
{
  Monitor *m = g_new0(Monitor, 1);
  m->items = g_hash_table_new(NULL, NULL);
  m->apps = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_object_unref);
  m->users = g_hash_table_new_full(NULL, NULL, NULL, g_free);
  g_hash_table_insert(m->users, GUINT_TO_POINTER(alice_uid()), g_strdup("alice"));
  g_hash_table_insert(m->users, GUINT_TO_POINTER(getuid()), g_strdup("me"));
  m->store = g_list_store_new(TYPE_ITEM);
  return m;
}

static void monitor_free_for_test(Monitor *m)
{
  g_hash_table_unref(m->items);
  g_hash_table_unref(m->apps);
  g_hash_table_unref(m->users);
  g_object_unref(m->store);
  g_free(m->search_text);
  g_free(m->search_folded);
  g_free(m);
}

static void refresh_for_test(Monitor *m, gboolean visible, const Machine *now)
{
  if (!visible && m->gen)
    return;
  g_autoptr(GPtrArray) procs = procs_read();
  refresh_processes(m, visible, now, procs);
}

static Item *one_item(Monitor *m)
{
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->store)), ==, 1);
  return g_list_model_get_item(G_LIST_MODEL(m->store), 0);
}

static void test_hidden_interval(void)
{
  Monitor *m = monitor_new_for_test();
  Machine now = { .all_total = 1000 };

  queue_proc(42, 1, "work", "work --first", alice_uid(), 100, 4096, 'R');
  read_called = FALSE;
  refresh_for_test(m, FALSE, &now); /* first reading populates the list even if hidden */
  g_assert_true(read_called);
  g_assert_cmpuint(m->old_total, ==, 1000);
  g_autoptr(Item) it = one_item(m);
  g_assert_cmpint(it->pid, ==, 42);
  g_assert_cmpuint(it->start, ==, 1);
  g_assert_cmpstr(it->name, ==, "work");
  g_assert_cmpstr(it->command, ==, "work --first");
  g_assert_cmpstr(it->user, ==, "alice");
  g_assert_false(it->kernel);
  g_assert_false(it->own);
  g_assert_cmpfloat(it->cpu, ==, 0);
  g_assert_cmpuint(it->memory, ==, 4096);
  g_assert_cmpint(it->state, ==, 'R');
  g_clear_object(&it);

  /* Hidden tabs do not read /proc and leave the baseline alone. */
  m->last_time = 12345;
  read_called = FALSE;
  queue_proc(42, 1, "work", "work --hidden", alice_uid(), 150, 8192, 'S');
  Machine hidden = { .all_total = 2000 };
  refresh_for_test(m, FALSE, &hidden);
  g_assert_false(read_called);
  g_assert_nonnull(batch);
  g_assert_cmpuint(m->old_total, ==, 1000);
  Item *old = g_hash_table_lookup(m->items, GINT_TO_POINTER(42));
  g_assert_nonnull(old);
  g_assert_cmpuint(old->ticks, ==, 100);

  /* Showing the list again measures the CPU time since that snapshot, over
   * the whole hidden period (3000 - 1000 = 2000 machine ticks), not one second. */
  read_called = FALSE;
  Machine shown = { .all_total = 3000 };
  refresh_for_test(m, TRUE, &shown);
  g_assert_true(read_called);
  g_assert_null(batch);
  g_assert_cmpuint(m->old_total, ==, 3000);
  it = one_item(m);
  g_assert_cmpfloat_with_epsilon(it->cpu, 2.5, 1e-9);
  g_assert_cmpuint(it->memory, ==, 8192);
  g_assert_cmpint(it->state, ==, 'S');
  g_assert_cmpstr(it->command, ==, "work --hidden");
  g_clear_object(&it);
  old = g_hash_table_lookup(m->items, GINT_TO_POINTER(42));
  g_assert_nonnull(old);
  g_assert_cmpuint(old->ticks, ==, 150);

  /* Consecutive visible refreshes measure only the new interval. */
  queue_proc(42, 1, "work", "work --hidden", alice_uid(), 150, 8192, 'S');
  Machine next = { .all_total = 3500 };
  refresh_for_test(m, TRUE, &next);
  it = one_item(m);
  g_assert_cmpfloat(it->cpu, ==, 0);
  g_clear_object(&it);

  monitor_free_for_test(m);
}

static void test_recycled_process_and_exit(void)
{
  Monitor *m = monitor_new_for_test();
  Machine now = { .all_total = 5000 };
  queue_proc(7, 10, "old", "old --one", alice_uid(), 100, 1024, 'R');
  refresh_for_test(m, TRUE, &now);
  g_autoptr(Item) it = one_item(m);
  g_assert_cmpstr(it->name, ==, "old");
  g_assert_false(it->own);
  g_clear_object(&it);

  /* Same PID, new start time: a new process, not a CPU delta. */
  queue_proc(7, 11, "new", "new --two", getuid(), 900, 2048, 'S');
  Machine second = { .all_total = 5100 };
  refresh_for_test(m, TRUE, &second);
  it = one_item(m);
  g_assert_cmpstr(it->name, ==, "new");
  g_assert_true(it->own);
  g_assert_cmpstr(it->user, ==, "me");
  g_assert_cmpuint(it->start, ==, 11);
  g_assert_cmpfloat(it->cpu, ==, 0);
  g_assert_cmpuint(it->memory, ==, 2048);
  g_clear_object(&it);

  Machine empty = { .all_total = 5200 };
  refresh_for_test(m, TRUE, &empty);
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->store)), ==, 0);
  g_assert_cmpuint(g_hash_table_size(m->items), ==, 0);
  g_assert_true(read_called);
  monitor_free_for_test(m);
}

/* Keep only the CPU counter between refreshes, never the full /proc samples.
 * A changed name for the same process (exec) still uses its previous counter. */
static void test_cpu_baseline(void)
{
  Monitor *m = monitor_new_for_test();
  Machine now = { .all_total = 1000 };
  guint before = freed_samples;
  queue_proc(12, 31, "first", "first -q", getuid(), 10, 4096, 'S');
  refresh_for_test(m, TRUE, &now);
  g_assert_cmpuint(freed_samples - before, ==, 1);
  g_autoptr(Item) it = one_item(m);
  g_assert_cmpstr(it->command, ==, "first -q");
  g_assert_cmpfloat(it->cpu, ==, 0);
  g_clear_object(&it);

  now.all_total += 100;
  queue_proc(12, 31, "next", "next -v", getuid(), 35, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  it = one_item(m);
  g_assert_cmpstr(it->name, ==, "next");
  g_assert_cmpfloat(it->cpu, ==, 25);
  g_assert_cmpuint(freed_samples - before, ==, 2);

  now.all_total += 10;
  queue_proc(12, 31, "next", "next -v", getuid(), 55, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_assert_cmpfloat(it->cpu, ==, 100); /* clamp inconsistent samples */

  queue_proc(12, 31, "next", "next -v", getuid(), 58, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_assert_cmpfloat(it->cpu, ==, 0); /* machine counter did not advance */

  now.all_total += 10;
  queue_proc(12, 31, "next", "next -v", getuid(), 1, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_assert_cmpfloat(it->cpu, ==, 0); /* process counter went backwards */
  g_assert_cmpuint(freed_samples - before, ==, 5);
  monitor_free_for_test(m);
}

static void count_signal(Item *it, gpointer data)
{
  (void)it;
  (*(int *)data)++;
}

static void test_only_changed_values_notify(void)
{
  Monitor *m = monitor_new_for_test();
  Machine now = { .all_total = 1000 };
  queue_proc(42, 1, "work", "work --one", 1000, 100, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_autoptr(Item) it = one_item(m);
  int changed = 0, info = 0;
  gulong h1 = g_signal_connect(it, "changed", G_CALLBACK(count_signal), &changed);
  gulong h2 = g_signal_connect(it, "info-changed", G_CALLBACK(count_signal), &info);

  /* Identical values must not notify every visible column again. */
  queue_proc(42, 1, "work", "work --one", 1000, 100, 4096, 'R');
  Machine same = { .all_total = 1000 };
  refresh_for_test(m, TRUE, &same);
  g_assert_cmpint(changed, ==, 0);
  g_assert_cmpint(info, ==, 0);

  /* A changed command only redraws the name/tooltip row. */
  queue_proc(42, 1, "work", "work --two", 1000, 100, 4096, 'R');
  refresh_for_test(m, TRUE, &same);
  g_assert_cmpint(changed, ==, 0);
  g_assert_cmpint(info, ==, 1);
  g_assert_cmpstr(it->command, ==, "work --two");

  /* Changed CPU or memory updates the numeric columns. */
  queue_proc(42, 1, "work", "work --two", 1000, 200, 4096, 'R');
  Machine later = { .all_total = 3000 };
  refresh_for_test(m, TRUE, &later);
  g_assert_cmpint(changed, ==, 1);
  g_assert_cmpint(info, ==, 1);
  g_assert_cmpfloat_with_epsilon(it->cpu, 5.0, 1e-9);

  g_signal_handler_disconnect(it, h1);
  g_signal_handler_disconnect(it, h2);
  g_clear_object(&it);
  monitor_free_for_test(m);
}

/* Deterministic source lifecycle, including suspension before the first idle.
 * The display test separately drives actual GTK map and unmap signals. */
static void test_sampling_sources(void)
{
  Monitor m = { 0 };
  set_sampling(&m, TRUE);
  guint start = m.initial;
  g_assert_cmpuint(start, !=, 0);
  set_sampling(&m, TRUE);
  g_assert_cmpuint(m.initial, ==, start);
  set_sampling(&m, FALSE);
  g_assert_null(g_main_context_find_source_by_id(NULL, start));
  g_assert_cmpuint(m.initial, ==, 0);
  g_assert_cmpuint(m.timer, ==, 0);

  /* Suspend an established periodic read, then resume only once. */
  m.timer = g_timeout_add_seconds(1, refresh, &m);
  guint timer = m.timer;
  m.old_total = 1000;
  m.last_time = 2000;
  set_sampling(&m, FALSE);
  g_assert_null(g_main_context_find_source_by_id(NULL, timer));
  g_assert_cmpuint(m.old_total, ==, 0);
  g_assert_cmpint(m.last_time, ==, 0);
  set_sampling(&m, TRUE);
  g_assert_cmpuint(m.initial, !=, 0);
  set_sampling(&m, FALSE);
}

/* Window pauses reset rates, not the user's place in a populated list. */
static void test_list_top_after_pause(void)
{
  Monitor *m = monitor_new_for_test();
  g_autoptr(GtkAdjustment) a = g_object_ref_sink(gtk_adjustment_new(42, 0, 100, 1, 10, 10));
  Machine now = { .all_total = 1000 };

  /* First population, and then a user looking farther down the list. */
  g_assert_true(list_should_follow_top(m, a, !m->gen));
  queue_proc(42, 1, "work", "work", alice_uid(), 100, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_assert_cmpuint(m->gen, !=, 0);
  m->last_time = 12345;
  g_assert_false(list_should_follow_top(m, a, !m->gen));

  pause_sampling(m);
  g_assert_cmpint(m->last_time, ==, 0);
  g_assert_cmpuint(m->old_total, ==, 0);
  g_assert_false(list_should_follow_top(m, a, !m->gen));

  /* Resuming on a hidden Process tab leaves the populated list untouched.
   * The first visible sample establishes a new CPU baseline. */
  read_called = FALSE;
  now.all_total = 2000;
  refresh_for_test(m, FALSE, &now);
  g_assert_false(read_called);
  queue_proc(42, 1, "work", "work", alice_uid(), 800, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_autoptr(Item) it = one_item(m);
  g_assert_cmpfloat(it->cpu, ==, 0);
  g_assert_false(list_should_follow_top(m, a, !m->gen));

  now.all_total += 100;
  queue_proc(42, 1, "work", "work", alice_uid(), 825, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_assert_cmpfloat(it->cpu, ==, 25);

  /* The row-generation counter skips zero on wrap, so an established list
   * never looks like its first population again. */
  m->gen = G_MAXUINT;
  g_assert_false(list_should_follow_top(m, a, !m->gen));
  now.all_total += 100;
  queue_proc(42, 1, "work", "work", alice_uid(), 850, 4096, 'R');
  refresh_for_test(m, TRUE, &now);
  g_assert_cmpuint(m->gen, ==, 1);
  g_assert_false(list_should_follow_top(m, a, !m->gen));

  /* Keep the deliberate follow-top cases, even after resuming. */
  m->at_top = TRUE;
  g_assert_true(list_should_follow_top(m, a, !m->gen));
  m->at_top = FALSE;
  gtk_adjustment_set_value(a, 0);
  g_assert_true(list_should_follow_top(m, a, !m->gen));
  g_assert_true(list_should_follow_top(m, NULL, !m->gen));
  monitor_free_for_test(m);
}

static gboolean count_tick(gpointer data)
{
  (*(int *)data)++;
  return G_SOURCE_REMOVE;
}

static gboolean sample_applied(Monitor *m) { return m->last_time > 0 && !m->sample_task; }
static gboolean sample_finished(Monitor *m) { return !m->sample_task; }
static gboolean timer_started(Monitor *m) { return m->timer != 0 && !m->initial; }
static gboolean slow_sample_entered(Monitor *m) { (void)m; return g_atomic_int_get(&slow_entered); }

static gboolean pump_main_until(Monitor *m, gboolean (*ready)(Monitor *), guint timeout_ms)
{
  gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
  for (;;) {
    while (g_main_context_iteration(NULL, FALSE))
      ;
    if (ready(m))
      return TRUE;
    if (g_get_monotonic_time() >= end)
      return FALSE;
    g_usleep(1000);
  }
}

static void release_slow_sample(void)
{
  g_mutex_lock(&slow_lock);
  g_atomic_int_set(&slow_release, TRUE);
  g_cond_broadcast(&slow_cond);
  g_mutex_unlock(&slow_lock);
}

/* /proc scanning happens on a worker thread, one sample at a time. While a
 * sample is stuck, the main loop still runs; hiding cancels and discards it. */
static void test_sampling_off_main_loop(void)
{
  g_mutex_init(&slow_lock);
  g_cond_init(&slow_cond);
  g_atomic_int_set(&slow_procs, TRUE);
  g_atomic_int_set(&slow_entered, FALSE);
  g_atomic_int_set(&slow_release, FALSE);
  procs_calls = 0;
  machine_thread = procs_thread = NULL;

  GObject *owner = g_object_new(G_TYPE_OBJECT, NULL);
  Monitor *m = monitor_new_for_test();
  m->window = (GtkWidget *)owner;
  g_object_set_data(owner, "monitor", m);
  m->active = TRUE;
  GThread *main_thread = g_thread_self();
  gint64 started = g_get_monotonic_time();

  queue_proc(77, 1, "worker", "worker --slow", alice_uid(), 100, 4096, 'R');
  int ticked = 0;
  g_timeout_add(10, count_tick, &ticked);
  start_sample(m);
  g_assert_nonnull(m->sample_task);
  g_assert_true(pump_main_until(m, slow_sample_entered, 2000));
  g_assert_true(g_atomic_int_get(&slow_entered));
  g_assert_true(machine_thread != main_thread);
  g_assert_true(procs_thread != main_thread);
  g_assert_true(procs_thread == machine_thread);
  g_assert_cmpuint(procs_calls, ==, 1);

  /* Machine counters were read before this blocked process scan. */
  gint64 counters_already_read = g_get_monotonic_time();

  /* The worker is still blocked in procs_read, yet a main-loop timeout ran. */
  gint64 deadline = g_get_monotonic_time() + G_USEC_PER_SEC;
  while (!ticked && g_get_monotonic_time() < deadline) {
    while (g_main_context_iteration(NULL, FALSE))
      ;
    g_usleep(1000);
  }
  g_assert_cmpint(ticked, ==, 1);
  g_assert_true(g_atomic_int_get(&slow_entered));
  g_assert_cmpuint(procs_calls, ==, 1);
  g_assert_true(g_get_monotonic_time() - started < G_USEC_PER_SEC);

  /* Another timer tick while the sample is in flight must not start a second. */
  GTask *first_task = m->sample_task;
  g_assert_cmpint(refresh(m), ==, G_SOURCE_CONTINUE);
  g_assert_true(m->sample_task == first_task);
  g_assert_cmpuint(procs_calls, ==, 1);

  release_slow_sample();
  g_assert_true(pump_main_until(m, sample_applied, 2000));
  g_assert_cmpint(m->last_time, >=, started);
  g_assert_cmpint(m->last_time, <=, counters_already_read);
  g_assert_cmpuint(procs_calls, ==, 1);
  g_autoptr(Item) it = one_item(m);
  g_assert_cmpint(it->pid, ==, 77);
  g_assert_cmpstr(it->name, ==, "worker");
  g_clear_object(&it);

  /* Hiding cancels a sample in flight; its finished snapshot is not applied. */
  g_atomic_int_set(&slow_entered, FALSE);
  g_atomic_int_set(&slow_release, FALSE);
  m->gen = 0; /* no mapped process list in this unit test; sample it again */
  queue_proc(88, 2, "late", "late --cancelled", alice_uid(), 100, 4096, 'R');
  start_sample(m);
  g_assert_true(pump_main_until(m, slow_sample_entered, 2000));
  g_assert_nonnull(m->sample_cancel);
  g_assert_false(g_cancellable_is_cancelled(m->sample_cancel));
  pause_sampling(m);
  g_assert_false(m->active);
  g_assert_true(g_cancellable_is_cancelled(m->sample_cancel));
  release_slow_sample();
  g_assert_true(pump_main_until(m, sample_finished, 2000));
  g_assert_null(m->sample_task);
  g_assert_null(m->sample_cancel);
  g_assert_cmpint(m->last_time, ==, 0);
  it = one_item(m);
  g_assert_cmpint(it->pid, ==, 77);
  g_assert_cmpstr(it->name, ==, "worker");
  g_clear_object(&it);

  g_atomic_int_set(&slow_procs, FALSE);
  m->window = NULL;
  g_object_unref(owner);
  monitor_free_for_test(m);
  g_cond_clear(&slow_cond);
  g_mutex_clear(&slow_lock);
}

/* Showing the window again while an obsolete sample still holds the single
 * worker slot must not wait for the next one-second timer tick after it ends. */
static void test_resume_during_obsolete_sample(void)
{
  g_mutex_init(&slow_lock);
  g_cond_init(&slow_cond);
  g_atomic_int_set(&slow_procs, TRUE);
  g_atomic_int_set(&slow_entered, FALSE);
  g_atomic_int_set(&slow_release, FALSE);
  procs_calls = 0;

  GObject *owner = g_object_new(G_TYPE_OBJECT, NULL);
  Monitor *m = monitor_new_for_test();
  m->window = (GtkWidget *)owner;
  g_object_set_data(owner, "monitor", m);
  m->active = TRUE;
  start_sample(m);
  g_assert_true(pump_main_until(m, slow_sample_entered, 2000));
  g_assert_cmpuint(procs_calls, ==, 1);

  /* Hide cancels the sample; showing immediately queues the first fresh
   * sample while the cancelled worker still occupies the slot. */
  pause_sampling(m);
  set_sampling(m, TRUE);
  g_assert_true(pump_main_until(m, timer_started, 2000));
  g_assert_cmpuint(m->timer, !=, 0);
  g_assert_cmpuint(procs_calls, ==, 1);
  /* Remove the one-second tick so this checks completion, not the timer. */
  g_clear_handle_id(&m->timer, g_source_remove);

  g_atomic_int_set(&slow_procs, FALSE);
  release_slow_sample();
  g_assert_true(pump_main_until(m, sample_applied, 1000));
  g_assert_cmpuint(procs_calls, ==, 2);
  g_assert_cmpint(m->last_time, >, 0);
  g_assert_cmpuint(m->gen, !=, 0);
  g_assert_null(m->sample_task);
  g_assert_null(m->sample_cancel);

  m->window = NULL;
  g_object_unref(owner);
  monitor_free_for_test(m);
  g_cond_clear(&slow_cond);
  g_mutex_clear(&slow_lock);
}

static void test_process_search(void)
{
  Monitor *m = monitor_new_for_test();
  g_autoptr(Item) item = g_object_new(TYPE_ITEM, NULL);
  item->pid = 42;
  item->name = g_strdup("Straße");
  item->command = g_strdup("worker --Σίγμα");
  item->own = TRUE;
  g_assert_true(item_matches(m, item, ""));
  g_assert_null(m->search_folded);
  g_assert_true(item_matches(m, item, "STRASSE"));
  g_assert_cmpstr(m->search_folded, ==, "strasse");
  g_assert_true(item_matches(m, item, "STRASSE"));
  g_assert_true(item_matches(m, item, "ΣΊΓΜΑ"));
  g_assert_false(item_matches(m, item, "unknown"));
  g_assert_true(item_matches(m, item, "42"));
  g_assert_false(item_matches(m, item, "042"));
  g_assert_false(item_matches(m, item, "2"));
  g_assert_false(item_matches(m, item, "+42"));
  g_assert_false(item_matches(m, item, "42 "));
  /* Decimal text that is not the PID can still occur in a command/title. */
  g_free(item->command);
  item->command = g_strdup("worker --042 +42 42");
  g_assert_true(item_matches(m, item, "042"));
  g_assert_true(item_matches(m, item, "+42"));
  g_assert_true(item_matches(m, item, "2"));
  g_assert_true(item_matches(m, item, "STRASSE"));
  item->title = g_strdup("New title");
  g_assert_false(item_matches(m, item, "STRASSE"));
  g_assert_true(item_matches(m, item, "new TITLE"));
  g_assert_false(item_matches(m, item, "new argument"));
  g_free(item->command);
  item->command = g_strdup("worker --new argument");
  g_assert_true(item_matches(m, item, "new argument"));
  item->own = FALSE;
  g_assert_false(item_matches(m, item, "42"));
  item->kernel = TRUE;
  g_assert_false(item_matches(m, item, ""));
  g_assert_null(m->search_folded);
  m->all_users = TRUE;
  g_assert_true(item_matches(m, item, "42"));
  item->pid = G_MAXINT;
  g_assert_true(item_matches(m, item, "2147483647"));
  g_assert_false(item_matches(m, item, "2147483648"));
  item->pid = G_MININT;
  g_assert_true(item_matches(m, item, "-2147483648"));
  g_assert_false(item_matches(m, item, "-2147483649"));
  g_assert_true(item_matches(m, item, ""));
  g_assert_null(m->search_text);
  g_assert_null(m->search_folded);
  monitor_free_for_test(m);
}

static volatile sig_atomic_t caught_signal;
static void count_process_signal(int sig) { caught_signal = sig; }

static Item *signal_item(int pid, guint64 start)
{
  Item *it = g_object_new(TYPE_ITEM, NULL);
  it->pid = pid;
  it->start = start;
  it->name = g_strdup("fixture");
  return it;
}

/* End asks the process to terminate only while its start time still matches. */
static void test_signal_guard(void)
{
  struct sigaction sa = { 0 }, old;
  sa.sa_handler = count_process_signal;
  sigemptyset(&sa.sa_mask);
  g_assert_cmpint(sigaction(SIGTERM, &sa, &old), ==, 0);
  Monitor m = { 0 };
  fixture_present = TRUE;
  fixture_pid = getpid();
  fixture_start = 100;
  proc_read_calls = 0;
  caught_signal = 0;
  g_autoptr(Item) it = signal_item(fixture_pid, 100);

  /* A matching start time sends the requested signal. */
  send_signal(&m, it, SIGTERM);
  g_usleep(1000);
  g_assert_cmpuint(proc_read_calls, ==, 1);
  g_assert_cmpint(caught_signal, ==, SIGTERM);

  /* Same PID, changed start: the number was recycled; do not signal it. */
  caught_signal = 0;
  it->start = 101;
  send_signal(&m, it, SIGTERM);
  g_usleep(1000);
  g_assert_cmpuint(proc_read_calls, ==, 2);
  g_assert_cmpint(caught_signal, ==, 0);

  /* A process that has gone away is rejected without signalling its old PID. */
  caught_signal = 0;
  fixture_present = FALSE;
  it->start = 100;
  send_signal(&m, it, SIGTERM);
  g_usleep(1000);
  g_assert_cmpuint(proc_read_calls, ==, 3);
  g_assert_cmpint(caught_signal, ==, 0);

  fixture_present = FALSE;
  g_assert_cmpint(sigaction(SIGTERM, &old, NULL), ==, 0);
}

static pid_t sleeper_child(void)
{
  pid_t pid = fork();
  g_assert_cmpint(pid, >=, 0);
  if (pid == 0) {
    for (;;)
      pause();
  }
  return pid;
}

static gboolean wait_child(pid_t pid, int *status, guint timeout_ms)
{
  gint64 end = g_get_monotonic_time() + (gint64)timeout_ms * 1000;
  for (;;) {
    pid_t r = waitpid(pid, status, WNOHANG);
    if (r == pid)
      return TRUE;
    g_assert_cmpint(r, ==, 0);
    if (g_get_monotonic_time() >= end)
      return FALSE;
    g_usleep(1000);
  }
}

/* Force uses the same guard before SIGKILL. */
static void test_force_signal_guard(void)
{
  Monitor m = { 0 };
  fixture_present = TRUE;
  fixture_start = 200;
  proc_read_calls = 0;
  pid_t child = sleeper_child();
  fixture_pid = child;
  g_autoptr(Item) it = signal_item(child, 200);

  send_signal(&m, it, SIGKILL);
  int status = 0;
  g_assert_cmpuint(proc_read_calls, ==, 1);
  g_assert_true(wait_child(child, &status, 1000));
  g_assert_true(WIFSIGNALED(status));
  g_assert_cmpint(WTERMSIG(status), ==, SIGKILL);

  /* A mismatched start leaves the new owner of the PID alive. */
  child = sleeper_child();
  fixture_pid = child;
  fixture_start = 201;
  proc_read_calls = 0;
  it->pid = child;
  it->start = 200;
  send_signal(&m, it, SIGKILL);
  g_assert_cmpuint(proc_read_calls, ==, 1);
  g_usleep(20000);
  status = 0;
  g_assert_cmpint(waitpid(child, &status, WNOHANG), ==, 0);
  g_assert_cmpint(kill(child, SIGKILL), ==, 0);
  g_assert_true(wait_child(child, &status, 1000));
  fixture_present = FALSE;
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/monitor/cpu-baseline", test_cpu_baseline);
  g_test_add_func("/monitor/sampling-sources", test_sampling_sources);
  g_test_add_func("/monitor/list-top-after-pause", test_list_top_after_pause);
  g_test_add_func("/monitor/hidden-interval", test_hidden_interval);
  g_test_add_func("/monitor/recycled-process", test_recycled_process_and_exit);
  g_test_add_func("/monitor/only-changed-notify", test_only_changed_values_notify);
  g_test_add_func("/monitor/sampling-off-main-loop", test_sampling_off_main_loop);
  g_test_add_func("/monitor/resume-during-obsolete-sample", test_resume_during_obsolete_sample);
  g_test_add_func("/monitor/process-search", test_process_search);
  g_test_add_func("/monitor/signal-guard", test_signal_guard);
  g_test_add_func("/monitor/force-signal-guard", test_force_signal_guard);
  return g_test_run();
}
