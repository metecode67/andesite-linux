#include "procs.h"
#include <errno.h>
#include <fcntl.h>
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

/* Keep a one-line label. Joining controls are not printable by themselves,
 * but are part of ordinary names in many scripts and emoji sequences. */
static char *clean_name(const char *text)
{
  if (g_str_is_ascii(text)) {
    char *s = g_strdup(text);
    for (char *p = s; *p; p++)
      if (g_ascii_iscntrl(*p))
        *p = ' ';
    return g_strstrip(s);
  }
  g_autofree char *repaired = g_utf8_validate(text, -1, NULL) ? NULL : g_utf8_make_valid(text, -1);
  const char *s = repaired ? repaired : text;
  GString *out = g_string_sized_new(strlen(s));
  gsize end = 0;
  gboolean visible = FALSE;
  for (const char *p = s; *p; p = g_utf8_next_char(p)) {
    gunichar c = g_utf8_get_char(p);
    gboolean joiner = c == 0x200c || c == 0x200d;
    if ((!joiner && !g_unichar_isprint(c)) || c == 0x2028 || c == 0x2029)
      c = ' ';
    gboolean space = g_unichar_isspace(c);
    if (!out->len && space)
      continue;
    g_string_append_unichar(out, c);
    if (!space) {
      end = out->len;
      visible |= !joiner;
    }
  }
  g_string_truncate(out, visible ? end : 0);
  return g_string_free(out, FALSE);
}

char *proc_display_name(const char *comm, const char *arg0, int pid)
{
  g_autofree char *name = clean_name(comm);
  /* A truncated comm is only extended if argv[0] agrees. An empty name
   * can use any nonempty basename. Do not scan argv[0] on the common path. */
  if (arg0 && (!*name || strlen(comm) == 15)) {
    const char *slash = strrchr(arg0, '/');
    const char *base = slash ? slash + 1 : arg0;
    if (*base && (!*name || g_str_has_prefix(base, comm))) {
      g_autofree char *full = clean_name(base);
      if (*full)
        return g_steal_pointer(&full);
    }
  }
  return *name ? g_steal_pointer(&name) : g_strdup_printf("%d", pid);
}

/* Read a small /proc file into a stack buffer without allocating. */
static ssize_t read_small(const char *path, char *buf, size_t cap)
{
  int fd = open(path, O_RDONLY | O_CLOEXEC);
  if (fd < 0)
    return -1;
  size_t got = 0;
  while (got < cap - 1) {
    ssize_t n = read(fd, buf + got, cap - 1 - got);
    if (n < 0 && errno == EINTR)
      continue;
    if (n < 0) {
      close(fd);
      return -1;
    }
    if (n == 0)
      break;
    got += (size_t)n;
  }
  close(fd);
  buf[got] = 0;
  return (ssize_t)got;
}

Proc *proc_read(int pid)
{
  char path[64], stat_text[2048], comm[64];
  g_snprintf(path, sizeof path, "/proc/%d/stat", pid);
  if (read_small(path, stat_text, sizeof stat_text) < 0)
    return NULL;
  struct stat st;
  /* The name may contain spaces and ")": the last ")" ends it. */
  char *open = strchr(stat_text, '('), *close = strrchr(stat_text, ')');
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
  size_t clen = MIN((size_t)(close - open - 1), sizeof comm - 1);
  memcpy(comm, open + 1, clen);
  comm[clen] = 0;

  g_snprintf(path, sizeof path, "/proc/%d/statm", pid);
  char statm[256];
  guint64 rss = 0, shared = 0;
  if (read_small(path, statm, sizeof statm) >= 0 &&
      sscanf(statm, "%*u %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT, &rss, &shared) == 2)
    p->memory = (rss > shared ? rss - shared : 0) * sysconf(_SC_PAGESIZE);

  g_snprintf(path, sizeof path, "/proc/%d/cmdline", pid);
  char cmd[4096];
  ssize_t len = read_small(path, cmd, sizeof cmd);
  p->name = proc_display_name(comm, len > 0 ? cmd : NULL, pid);
  if (len > 0) {
    for (ssize_t i = 0; i + 1 < len; i++)
      if (!cmd[i] || cmd[i] == '\n')
        cmd[i] = ' ';
    p->command = g_utf8_validate(cmd, -1, NULL) ? g_strdup(cmd) : g_utf8_make_valid(cmd, -1);
    g_strchomp(p->command);
  } else {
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
