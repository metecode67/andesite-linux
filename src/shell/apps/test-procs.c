/* Check the /proc reading helpers with both synthetic and real processes. */
#include "procs.h"
#include <string.h>
#include <unistd.h>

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
  g_test_add_func("/procs/live", test_live);
  g_test_add_func("/procs/machine", test_machine);
  return g_test_run();
}
