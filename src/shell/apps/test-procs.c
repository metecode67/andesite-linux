/* Check the /proc reading helpers with both synthetic and real processes. */
#include "procs.h"
#include <signal.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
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

static pid_t helper_with_comm(const char *name)
{
  int sync[2];
  g_assert_cmpint(pipe(sync), ==, 0);
  pid_t pid = fork();
  g_assert_cmpint(pid, >=, 0);
  if (pid == 0) {
    close(sync[0]);
    prctl(PR_SET_NAME, name, 0, 0, 0);
    char ready = 'x';
    if (write(sync[1], &ready, 1) != 1)
      _exit(1);
    close(sync[1]);
    for (;;)
      pause();
  }
  close(sync[1]);
  char ready;
  g_assert_cmpint(read(sync[0], &ready, 1), ==, 1);
  close(sync[0]);
  return pid;
}

static void helper_stop(pid_t pid)
{
  kill(pid, SIGKILL);
  g_assert_cmpint(waitpid(pid, NULL, 0), ==, pid);
}

static void test_comm_names(void)
{
  Proc *self = proc_read((int)getpid());
  g_assert_nonnull(self);
  g_autofree char *expected = g_strdup(self->name);
  proc_free(self);

  /* An empty comm gets the first argument's name instead of a blank row. */
  pid_t pid = helper_with_comm("");
  g_autofree char *comm_path = g_strdup_printf("/proc/%d/comm", (int)pid), *comm = NULL;
  g_assert_true(g_file_get_contents(comm_path, &comm, NULL, NULL));
  g_assert_cmpstr(g_strchomp(comm), ==, "");
  Proc *p = proc_read((int)pid);
  g_assert_nonnull(p);
  g_assert_nonnull(p->name);
  g_assert_true(*p->name);
  g_assert_cmpstr(p->name, ==, expected);
  proc_free(p);
  helper_stop(pid);

  /* Control characters in comm are printable in the list. */
  pid = helper_with_comm("bad\nname");
  p = proc_read((int)pid);
  g_assert_nonnull(p);
  g_assert_cmpstr(p->name, ==, "bad name");
  proc_free(p);
  helper_stop(pid);
}

static void test_display_names(void)
{
  static const struct { const char *comm, *arg0, *want; } cases[] = {
    { "هم\u200cکار", "/opt/هم\u200cکار", "هم\u200cکار" },           /* Persian ZWNJ */
    { "👩\u200d💻", NULL, "👩\u200d💻" },                            /* emoji ZWJ */
    { "", "/opt/👩\u200d💻", "👩\u200d💻" },
    { "Photo\u2028raw", NULL, "Photo raw" },                       /* line separator */
    { "Photo\u2029raw", NULL, "Photo raw" },                       /* paragraph separator */
    { "\u3000", "/opt/绘图", "绘图" },                               /* blank comm */
    { "\u3000", "/opt/\u00a0", "7000" },                          /* blank basename */
    { "\u200d", NULL, "7000" },
    { "\u3000Desk\u00a0Note\u3000", NULL, "Desk\u00a0Note" },  /* keep internal NBSP */
    { "worker\n1", NULL, "worker 1" },
    { "123456789012345", "/opt/123456789012345é", "123456789012345é" },
    { "123456789012345", "/opt/different-name", "123456789012345" },
    { "worker", "/opt/other", "worker" },
  };
  for (guint i = 0; i < G_N_ELEMENTS(cases); i++) {
    g_autofree char *name = proc_display_name(cases[i].comm, cases[i].arg0, 7000);
    g_assert_cmpstr(name, ==, cases[i].want);
  }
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
  g_test_add_func("/procs/comm-names", test_comm_names);
  g_test_add_func("/procs/display-names", test_display_names);
  g_test_add_func("/procs/machine", test_machine);
  return g_test_run();
}
