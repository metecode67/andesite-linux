#include "procs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void proc_free(Proc *p)
{
  g_free(p->name);
  g_free(p->command);
  g_free(p);
}

static char *slurp(const char *path, gsize *len)
{
  char *text = NULL;
  return g_file_get_contents(path, &text, len, NULL) ? text : NULL;
}

Proc *proc_read(int pid)
{
  char path[64];
  g_snprintf(path, sizeof path, "/proc/%d/stat", pid);
  g_autofree char *stat_text = slurp(path, NULL);
  struct stat st;
  /* The name may contain spaces and ")": the last ")" ends it. */
  char *open = stat_text ? strchr(stat_text, '(') : NULL, *close = stat_text ? strrchr(stat_text, ')') : NULL;
  if (!open || !close || close < open)
    return NULL;
  guint64 utime, stime, start;
  int ppid;
  char state;
  if (sscanf(close + 1, " %c %d %*d %*d %*d %*d %*u %*u %*u %*u %*u %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT
             " %*d %*d %*d %*d %*d %*d %" G_GUINT64_FORMAT, &state, &ppid, &utime, &stime, &start) != 5)
    return NULL;
  g_snprintf(path, sizeof path, "/proc/%d", pid);
  if (stat(path, &st))
    return NULL;
  Proc *p = g_new0(Proc, 1);
  p->pid = pid;
  p->ppid = ppid;
  p->state = state;
  p->uid = st.st_uid;
  p->ticks = utime + stime;
  p->start = start;
  g_autofree char *comm = g_strndup(open + 1, close - open - 1);

  g_snprintf(path, sizeof path, "/proc/%d/statm", pid);
  g_autofree char *statm = slurp(path, NULL);
  guint64 rss = 0, shared = 0;
  if (statm && sscanf(statm, "%*u %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT, &rss, &shared) == 2)
    p->memory = (rss > shared ? rss - shared : 0) * sysconf(_SC_PAGESIZE);

  g_snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
  gsize len = 0;
  g_autofree char *cmd = slurp(path, &len);
  if (cmd && len) {
    /* comm is cut after 15 bytes; the first argument has the rest */
    g_autofree char *base = g_path_get_basename(cmd);
    p->name = strlen(comm) == 15 && g_str_has_prefix(base, comm) ? g_utf8_make_valid(base, -1) : g_utf8_make_valid(comm, -1);
    for (gsize i = 0; i + 1 < len; i++)
      if (!cmd[i] || cmd[i] == '\n')
        cmd[i] = ' ';
    p->command = g_utf8_make_valid(cmd, -1);
    g_strchomp(p->command);
  } else {
    p->name = g_utf8_make_valid(comm, -1);
    p->command = g_strdup_printf("[%s]", p->name);
    p->kernel = pid == 2 || ppid == 2;
  }
  return p;
}

GPtrArray *procs_read(void)
{
  GPtrArray *all = g_ptr_array_new_with_free_func((GDestroyNotify)proc_free);
  GDir *d = g_dir_open("/proc", 0, NULL);
  for (const char *n; d && (n = g_dir_read_name(d));) {
    if (!g_ascii_isdigit(*n))
      continue;
    Proc *p = proc_read(atoi(n));
    if (p)
      g_ptr_array_add(all, p);
  }
  if (d)
    g_dir_close(d);
  return all;
}

void procs_diff(GPtrArray *now, GHashTable *old, guint64 machine_ticks)
{
  for (guint i = 0; i < now->len; i++) {
    Proc *p = now->pdata[i], *before = g_hash_table_lookup(old, GINT_TO_POINTER(p->pid));
    if (before && before->start == p->start && p->ticks > before->ticks && machine_ticks)
      p->cpu = MIN(100.0 * (p->ticks - before->ticks) / machine_ticks, 100.0);
  }
}

const char *proc_state_text(char state)
{
  switch (state) {
  case 'R': return "Running";
  case 'S': case 'I': return "Sleeping";
  case 'D': return "Waiting for a drive";
  case 'T': case 't': return "Stopped";
  case 'Z': return "Ended";
  default: return "";
  }
}

static double read_temperature(void)
{
  static const char *const drivers[] = { "coretemp", "k10temp", "zenpower", "cpu_thermal", "acpitz" };
  double best = 0;
  guint rank = G_N_ELEMENTS(drivers);
  GDir *d = g_dir_open("/sys/class/hwmon", 0, NULL);
  for (const char *n; d && (n = g_dir_read_name(d));) {
    g_autofree char *np = g_build_filename("/sys/class/hwmon", n, "name", NULL), *name = slurp(np, NULL);
    for (guint i = 0; name && i < rank; i++) {
      if (strcmp(g_strchomp(name), drivers[i]))
        continue;
      g_autofree char *tp = g_build_filename("/sys/class/hwmon", n, "temp1_input", NULL), *t = slurp(tp, NULL);
      if (t && atof(t) > 0) {
        best = atof(t) / 1000;
        rank = i;
      }
    }
  }
  if (d)
    g_dir_close(d);
  return best;
}

void machine_read(Machine *m)
{
  memset(m, 0, sizeof *m);
  g_autofree char *stat = slurp("/proc/stat", NULL);
  for (char *line = stat, *next; line && g_str_has_prefix(line, "cpu"); line = next) {
    next = strchr(line, '\n');
    if (next)
      *next++ = 0;
    guint64 v[8] = { 0 };
    char *p = line + 3;
    gboolean all = *p == ' ';
    if (!all)
      g_ascii_strtoull(p, &p, 10);
    for (int i = 0; i < 8; i++)
      v[i] = g_ascii_strtoull(p, &p, 10);
    guint64 total = 0;
    for (int i = 0; i < 8; i++)
      total += v[i];
    guint64 busy = total - v[3] - v[4]; /* idle and waiting for drives */
    if (all) {
      m->all_busy = busy;
      m->all_total = total;
    } else if (m->cpus < G_N_ELEMENTS(m->busy)) {
      m->busy[m->cpus] = busy;
      m->total[m->cpus++] = total;
    }
  }
  g_autofree char *mem = slurp("/proc/meminfo", NULL);
  g_auto(GStrv) lines = g_strsplit(mem ? mem : "", "\n", -1);
  for (int i = 0; lines[i]; i++) {
    char *colon = strchr(lines[i], ':');
    guint64 v = colon ? g_ascii_strtoull(colon + 1, NULL, 10) * 1024 : 0;
    if (g_str_has_prefix(lines[i], "MemTotal:")) m->mem_total = v;
    else if (g_str_has_prefix(lines[i], "MemAvailable:")) m->mem_available = v;
    else if (g_str_has_prefix(lines[i], "SwapTotal:")) m->swap_total = v;
    else if (g_str_has_prefix(lines[i], "SwapFree:")) m->swap_free = v;
  }
  /* Whole drives only, not partitions or layers above them, or bytes would count twice. */
  g_autofree char *disks = slurp("/proc/diskstats", NULL);
  g_auto(GStrv) dl = g_strsplit(disks ? disks : "", "\n", -1);
  for (int i = 0; dl[i]; i++) {
    char name[64];
    guint64 rd, wr;
    if (sscanf(dl[i], "%*u %*u %63s %*u %*u %" G_GUINT64_FORMAT " %*u %*u %*u %" G_GUINT64_FORMAT, name, &rd, &wr) != 3)
      continue;
    g_autofree char *dev = g_strdup_printf("/sys/block/%s/device", name);
    if (access(dev, F_OK))
      continue;
    m->disk_read += rd * 512;
    m->disk_written += wr * 512;
  }
  g_autofree char *net = slurp("/proc/net/dev", NULL);
  g_auto(GStrv) nl = g_strsplit(net ? net : "", "\n", -1);
  for (int i = 0; nl[i]; i++) {
    char *colon = strchr(nl[i], ':');
    guint64 rx, tx;
    if (!colon)
      continue;
    *colon = 0;
    g_autofree char *dev = g_strdup_printf("/sys/class/net/%s/device", g_strstrip(nl[i]));
    if (access(dev, F_OK) || sscanf(colon + 1, "%" G_GUINT64_FORMAT " %*u %*u %*u %*u %*u %*u %*u %" G_GUINT64_FORMAT, &rx, &tx) != 2)
      continue;
    m->net_received += rx;
    m->net_sent += tx;
  }
  g_autofree char *up = slurp("/proc/uptime", NULL), *load = slurp("/proc/loadavg", NULL);
  m->uptime = up ? g_ascii_strtod(up, NULL) : 0;
  m->load = load ? g_ascii_strtod(load, NULL) : 0;
  m->temperature = read_temperature();
  g_autofree char *khz = slurp("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq", NULL);
  m->mhz = khz ? atof(khz) / 1000 : 0;
}
