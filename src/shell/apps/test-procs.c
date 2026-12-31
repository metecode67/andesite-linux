/* Check the /proc reading helpers with both synthetic and real processes. */
#include "procs.h"
#include <string.h>
#include <unistd.h>

static Proc *proc(int pid, guint64 start, guint64 ticks)
{
  Proc *p = g_new0(Proc, 1);
  p->pid = pid;
  p->start = start;
  p->ticks = ticks;
  return p;
}

static void test_diff(void)
{
  GPtrArray *now = g_ptr_array_new_with_free_func((GDestroyNotify)proc_free);
  GHashTable *old = g_hash_table_new_full(NULL, NULL, NULL, (GDestroyNotify)proc_free);
  Proc *a = proc(1, 10, 150), *b = proc(2, 20, 1000), *c = proc(3, 30, 200), *d = proc(4, 40, 50);
  g_ptr_array_add(now, a);
  g_ptr_array_add(now, b);
  g_ptr_array_add(now, c);
  g_ptr_array_add(now, d);
  Proc *before1 = proc(1, 10, 100), *before2 = proc(2, 20, 100), *before3 = proc(3, 29, 100);
  /* pid 4 is new */
  g_hash_table_insert(old, GINT_TO_POINTER(1), before1);
  g_hash_table_insert(old, GINT_TO_POINTER(2), before2);
  g_hash_table_insert(old, GINT_TO_POINTER(3), before3);

  procs_diff(now, old, 200);
  g_assert_cmpfloat_with_epsilon(a->cpu, 25.0, 1e-9); /* 50 / 200 */
  g_assert_cmpfloat(b->cpu, ==, 100.0);              /* clamped */
  g_assert_cmpfloat(c->cpu, ==, 0.0);                /* recycled PID */
  g_assert_cmpfloat(d->cpu, ==, 0.0);                /* no previous sample */

  /* No machine ticks must not divide by zero or invent usage. */
  Proc *e = proc(5, 50, 300), *before5 = proc(5, 50, 100);
  g_ptr_array_add(now, e);
  g_hash_table_insert(old, GINT_TO_POINTER(5), before5);
  procs_diff(now, old, 0);
  g_assert_cmpfloat(e->cpu, ==, 0.0);

  g_hash_table_unref(old);
  g_ptr_array_unref(now);
}

static void test_live(void)
{
  Proc *self = proc_read((int)getpid());
  g_assert_nonnull(self);
  g_assert_cmpint(self->pid, ==, (int)getpid());
  g_assert_cmpint(self->ppid, ==, (int)getppid());
  g_assert_cmpuint(self->uid, ==, getuid());
  g_assert_nonnull(self->name);
  g_assert_nonnull(self->command);
  g_assert_true(*self->name);
  g_assert_true(*self->command);
  g_assert_nonnull(strstr(self->command, "test-procs"));
  g_assert_false(self->kernel);
  g_assert_cmpuint(self->start, >, 0);
  proc_free(self);

  g_assert_null(proc_read(-1));
  g_assert_null(proc_read(0));

  g_autoptr(GPtrArray) all = procs_read();
  g_assert_cmpuint(all->len, >, 0);
  gboolean found = FALSE;
  for (guint i = 0; i < all->len; i++) {
    Proc *p = all->pdata[i];
    g_assert_cmpint(p->pid, >, 0);
    g_assert_nonnull(p->name);
    g_assert_nonnull(p->command);
    if (p->pid == (int)getpid())
      found = TRUE;
  }
  g_assert_true(found);
}

static void test_machine(void)
{
  Machine m;
  machine_read(&m);
  g_assert_cmpuint(m.cpus, >, 0);
  g_assert_cmpuint(m.cpus, <=, 256);
  g_assert_cmpuint(m.all_total, >, 0);
  g_assert_cmpuint(m.all_busy, <=, m.all_total);
  g_assert_cmpuint(m.mem_total, >, 0);
  g_assert_true(m.uptime > 0);
  g_assert_cmpstr(proc_state_text('R'), ==, "Running");
  g_assert_cmpstr(proc_state_text('S'), ==, "Sleeping");
  g_assert_cmpstr(proc_state_text('I'), ==, "Sleeping");
  g_assert_cmpstr(proc_state_text('D'), ==, "Waiting for a drive");
  g_assert_cmpstr(proc_state_text('T'), ==, "Stopped");
  g_assert_cmpstr(proc_state_text('Z'), ==, "Ended");
  g_assert_cmpstr(proc_state_text('?'), ==, "");
}

int main(int argc, char **argv)
{
  g_test_init(&argc, &argv, NULL);
  g_test_add_func("/procs/diff", test_diff);
  g_test_add_func("/procs/live", test_live);
  g_test_add_func("/procs/machine", test_machine);
  return g_test_run();
}
