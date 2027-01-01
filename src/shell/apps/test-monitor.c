/* Exercise System Monitor's process list bookkeeping without a display.
 * The /proc reader is replaced with synthetic snapshots so CPU percentages
 * and the interval across hidden tabs are deterministic. */
#define main monitor_main
#include "monitor.c"
#undef main

static GPtrArray *batch;
static gboolean read_called;
static guint64 seen_ticks;

GPtrArray *procs_read(void)
{
  read_called = TRUE;
  GPtrArray *a = batch ? batch : g_ptr_array_new();
  batch = NULL;
  return a;
}

void procs_diff(GPtrArray *now, GHashTable *old, guint64 machine_ticks)
{
  seen_ticks = machine_ticks;
  for (guint i = 0; i < now->len; i++) {
    Proc *p = now->pdata[i], *before = g_hash_table_lookup(old, GINT_TO_POINTER(p->pid));
    if (before && before->start == p->start && p->ticks > before->ticks && machine_ticks)
      p->cpu = MIN(100.0 * (p->ticks - before->ticks) / machine_ticks, 100.0);
  }
}

void proc_free(Proc *p)
{
  if (!p)
    return;
  g_free(p->name);
  g_free(p->command);
  g_free(p);
}

Proc *proc_read(int pid) { (void)pid; return NULL; }
void machine_read(Machine *m) { memset(m, 0, sizeof *m); }

static void queue_proc(int pid, guint64 start, const char *name, const char *command,
                       guint uid, guint64 ticks, guint64 memory, char state)
{
  if (!batch)
    batch = g_ptr_array_new();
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
  m->old = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)proc_free);
  m->store = g_list_store_new(TYPE_ITEM);
  return m;
}

static void monitor_free_for_test(Monitor *m)
{
  g_hash_table_unref(m->items);
  g_hash_table_unref(m->apps);
  g_hash_table_unref(m->users);
  g_hash_table_unref(m->old);
  g_object_unref(m->store);
  g_free(m);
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
  refresh_processes(m, FALSE, &now); /* first reading populates the list even if hidden */
  g_assert_true(read_called);
  g_assert_cmpuint(seen_ticks, ==, 0);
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
  seen_ticks = G_MAXUINT64;
  queue_proc(42, 1, "work", "work --hidden", alice_uid(), 150, 8192, 'S');
  Machine hidden = { .all_total = 2000 };
  refresh_processes(m, FALSE, &hidden);
  g_assert_false(read_called);
  g_assert_nonnull(batch);
  g_assert_cmpuint(m->old_total, ==, 1000);
  Proc *old = g_hash_table_lookup(m->old, GINT_TO_POINTER(42));
  g_assert_nonnull(old);
  g_assert_cmpuint(old->ticks, ==, 100);

  /* Showing the list again measures the CPU time since that snapshot, over
   * the whole hidden period (3000 - 1000 = 2000 machine ticks), not one second. */
  read_called = FALSE;
  seen_ticks = G_MAXUINT64;
  Machine shown = { .all_total = 3000 };
  refresh_processes(m, TRUE, &shown);
  g_assert_true(read_called);
  g_assert_null(batch);
  g_assert_cmpuint(seen_ticks, ==, 2000);
  g_assert_cmpuint(m->old_total, ==, 3000);
  it = one_item(m);
  g_assert_cmpfloat_with_epsilon(it->cpu, 2.5, 1e-9);
  g_assert_cmpuint(it->memory, ==, 8192);
  g_assert_cmpint(it->state, ==, 'S');
  g_assert_cmpstr(it->command, ==, "work --hidden");
  g_clear_object(&it);
  old = g_hash_table_lookup(m->old, GINT_TO_POINTER(42));
  g_assert_nonnull(old);
  g_assert_cmpuint(old->ticks, ==, 150);

  /* Consecutive visible refreshes measure only the new interval. */
  queue_proc(42, 1, "work", "work --hidden", alice_uid(), 150, 8192, 'S');
  Machine next = { .all_total = 3500 };
  refresh_processes(m, TRUE, &next);
  g_assert_cmpuint(seen_ticks, ==, 500);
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
  refresh_processes(m, TRUE, &now);
  g_autoptr(Item) it = one_item(m);
  g_assert_cmpstr(it->name, ==, "old");
  g_assert_false(it->own);
  g_clear_object(&it);

  /* Same PID, new start time: a new process, not a CPU delta. */
  queue_proc(7, 11, "new", "new --two", getuid(), 900, 2048, 'S');
  Machine second = { .all_total = 5100 };
  refresh_processes(m, TRUE, &second);
  it = one_item(m);
  g_assert_cmpstr(it->name, ==, "new");
  g_assert_true(it->own);
  g_assert_cmpstr(it->user, ==, "me");
  g_assert_cmpuint(it->start, ==, 11);
  g_assert_cmpfloat(it->cpu, ==, 0);
  g_assert_cmpuint(it->memory, ==, 2048);
  g_clear_object(&it);

  Machine empty = { .all_total = 5200 };
  refresh_processes(m, TRUE, &empty);
  g_assert_cmpuint(g_list_model_get_n_items(G_LIST_MODEL(m->store)), ==, 0);
  g_assert_cmpuint(g_hash_table_size(m->old), ==, 0);
  g_assert_cmpuint(g_hash_table_size(m->items), ==, 0);
  g_assert_true(read_called);
  g_assert_cmpuint(seen_ticks, ==, 100);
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
  refresh_processes(m, TRUE, &now);
  g_autoptr(Item) it = one_item(m);
  int changed = 0, info = 0;
  gulong h1 = g_signal_connect(it, "changed", G_CALLBACK(count_signal), &changed);
  gulong h2 = g_signal_connect(it, "info-changed", G_CALLBACK(count_signal), &info);

  /* Identical values must not notify every visible column again. */
  queue_proc(42, 1, "work", "work --one", 1000, 100, 4096, 'R');
  Machine same = { .all_total = 1000 };
  refresh_processes(m, TRUE, &same);
  g_assert_cmpint(changed, ==, 0);
  g_assert_cmpint(info, ==, 0);

  /* A changed command only redraws the name/tooltip row. */
  queue_proc(42, 1, "work", "work --two", 1000, 100, 4096, 'R');
  refresh_processes(m, TRUE, &same);
  g_assert_cmpint(changed, ==, 0);
  g_assert_cmpint(info, ==, 1);
  g_assert_cmpstr(it->command, ==, "work --two");

  /* Changed CPU or memory updates the numeric columns. */
  queue_proc(42, 1, "work", "work --two", 1000, 200, 4096, 'R');
  Machine later = { .all_total = 3000 };
  refresh_processes(m, TRUE, &later);
  g_assert_cmpint(changed, ==, 1);
  g_assert_cmpint(info, ==, 1);
  g_assert_cmpfloat_with_epsilon(it->cpu, 5.0, 1e-9);

  g_signal_handler_disconnect(it, h1);
  g_signal_handler_disconnect(it, h2);
  g_clear_object(&it);
  monitor_free_for_test(m);
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/monitor/hidden-interval", test_hidden_interval);
  g_test_add_func("/monitor/recycled-process", test_recycled_process_and_exit);
  g_test_add_func("/monitor/only-changed-notify", test_only_changed_values_notify);
  return g_test_run();
}
