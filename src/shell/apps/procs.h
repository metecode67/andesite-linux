/* What System Monitor reads from /proc and /sys. */
#pragma once
#include <glib.h>

typedef struct {
  int     pid, ppid;
  guint   uid;
  char    state;
  char   *name;        /* full program name where it can be read */
  char   *command;     /* command line, or [name] for kernel threads */
  gboolean kernel;
  guint64 ticks;       /* user + system */
  guint64 start;       /* since boot, in ticks: tells recycled pids apart */
  guint64 memory;      /* bytes that belong to this process alone, roughly */
} Proc;

/* Format a single-line process name from the kernel comm and optional argv[0]. */
char      *proc_display_name(const char *comm, const char *arg0, int pid);
void       proc_free(Proc *p);
GPtrArray *procs_read(void);
Proc      *proc_read(int pid);

typedef struct {
  guint   cpus;
  guint64 busy[256], total[256];     /* per CPU */
  guint64 all_busy, all_total;
  guint64 mem_total, mem_available, swap_total, swap_free;
  guint64 disk_read, disk_written;   /* bytes since boot */
  guint64 net_received, net_sent;
  double  uptime, load;
  double  temperature;               /* of the CPU in Celsius, 0 if unknown */
  double  mhz;
} Machine;
void       machine_read(Machine *m);
/* "State" of a process as a word. */
const char *proc_state_text(char state);
