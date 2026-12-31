/*
 * desktop-status: status line for swaybar (i3bar protocol).
 *
 * Reads everything from /proc and /sys, redraws once every few seconds and at
 * once on SIGUSR1 (sent by desktop-volume and friends). Clicks run commands.
 */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define TEXT   "#d5dbe5"
#define MUTED  "#8893a6"
#define EMBER  "#f0883e"
#define RED    "#e5646e"
#define GREEN  "#8fbf7f"

static volatile sig_atomic_t refresh;
static void on_usr1(int s) { (void)s; refresh = 1; }

static int first;

static int slurp(const char *path, char *buf, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	ssize_t n = read(fd, buf, len - 1);
	close(fd);
	if (n < 0)
		return -1;
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' '))
		n--;
	buf[n] = 0;
	return (int)n;
}

static long number(const char *path)
{
	char b[64];
	return slurp(path, b, sizeof b) > 0 ? atol(b) : -1;
}

/* Text goes through Pango markup and JSON; both need escaping. */
static void escaped(const char *s)
{
	for (; *s; s++) {
		unsigned char c = *s;
		if (c == '&') fputs("&amp;", stdout);
		else if (c == '<') fputs("&lt;", stdout);
		else if (c == '>') fputs("&gt;", stdout);
		else if (c == '"') fputs("&quot;", stdout);
		else if (c == '\\') fputs("\\\\", stdout);
		else if (c < 0x20) fputc(' ', stdout);
		else fputc(c, stdout);
	}
}

static void block(const char *name, const char *icon, const char *icolor, const char *color, const char *fmt, ...)
{
	char text[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(text, sizeof text, fmt, ap);
	va_end(ap);
	printf("%s{\"name\":\"%s\",\"markup\":\"pango\",\"separator\":false,\"separator_block_width\":22,\"full_text\":\"",
	       first ? "" : ",", name);
	first = 0;
	if (icon)
		printf("<span color='%s'>%s</span>", icolor, icon);
	if (icon && *text)
		fputs("  ", stdout);
	if (*text) {
		printf("<span color='%s'>", color);
		escaped(text);
		fputs("</span>", stdout);
	}
	fputs("\"}", stdout);
}

static void cpu(void)
{
	static unsigned long long pt, pi;
	char b[512];
	unsigned long long v[8] = {0};
	if (slurp("/proc/stat", b, sizeof b) < 0 ||
	    sscanf(b, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7) < 5)
		return;
	unsigned long long total = 0, idle = v[3] + v[4];
	for (int i = 0; i < 8; i++)
		total += v[i];
	int pct = total > pt && pt ? (int)(100 - 100 * (idle - pi) / (total - pt)) : 0;
	pt = total, pi = idle;
	pct = pct < 0 ? 0 : pct;
	block("cpu", "\U000F0EE0", MUTED, pct > 90 ? EMBER : TEXT, "%d%%", pct);
}

static void memory(void)
{
	char b[1024], *p;
	unsigned long long total = 0, avail = 0;
	if (slurp("/proc/meminfo", b, sizeof b) < 0)
		return;
	if ((p = strstr(b, "MemTotal:"))) total = strtoull(p + 9, NULL, 10);
	if ((p = strstr(b, "MemAvailable:"))) avail = strtoull(p + 13, NULL, 10);
	if (!total)
		return;
	double used = (total - avail) / 1048576.0;
	block("memory", "\U000F035B", MUTED, avail * 10 < total ? EMBER : TEXT, "%.1f GiB", used);
}

static void network(void)
{
	struct ifaddrs *list, *i;
	char dev[IF_NAMESIZE] = "", addr[INET6_ADDRSTRLEN] = "", path[320];
	if (getifaddrs(&list))
		return;
	for (i = list; i; i = i->ifa_next) {
		if (!i->ifa_addr || (i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_RUNNING))
			continue;
		int family = i->ifa_addr->sa_family;
		const void *ip;
		if (family == AF_INET) {
			ip = &((struct sockaddr_in *)i->ifa_addr)->sin_addr;
		} else if (family == AF_INET6 && !*dev) {
			const struct in6_addr *v6 = &((struct sockaddr_in6 *)i->ifa_addr)->sin6_addr;
			if (IN6_IS_ADDR_LINKLOCAL(v6) || IN6_IS_ADDR_LOOPBACK(v6) ||
			    IN6_IS_ADDR_MULTICAST(v6) || IN6_IS_ADDR_UNSPECIFIED(v6))
				continue;
			ip = v6;
		} else {
			continue;
		}
		if (!inet_ntop(family, ip, addr, sizeof addr))
			continue;
		snprintf(dev, sizeof dev, "%s", i->ifa_name);
		/* Keep the first usable IPv6 address unless a later link has IPv4. */
		if (family == AF_INET)
			break;
	}
	freeifaddrs(list);
	if (!*dev) {
		block("network", "\U000F0319", RED, MUTED, "offline");
		return;
	}
	snprintf(path, sizeof path, "/sys/class/net/%s/wireless", dev);
	if (access(path, F_OK)) {
		block("network", "\U000F0200", MUTED, TEXT, "%s", addr);
		return;
	}
	char b[2048], *p;
	int quality = -1;
	if (slurp("/proc/net/wireless", b, sizeof b) > 0 && (p = strstr(b, dev)) && (p = strchr(p, ':'))) {
		double q = 0;
		if (sscanf(p + 1, " %*x %lf", &q) == 1)
			quality = (int)(q * 100 / 70);
	}
	const char *icon = quality < 0 || quality > 75 ? "\U000F0928" : quality > 50 ? "\U000F0925"
			 : quality > 25 ? "\U000F0922" : "\U000F091F";
	block("network", icon, MUTED, TEXT, "%s", addr);
}

/* One battery icon per ten percent, as in the Material Design set. */
static void battery(void)
{
	DIR *d = opendir("/sys/class/power_supply");
	struct dirent *e;
	if (!d)
		return;
	while ((e = readdir(d))) {
		char path[320], status[32];
		if (strncmp(e->d_name, "BAT", 3))
			continue;
		snprintf(path, sizeof path, "/sys/class/power_supply/%s/capacity", e->d_name);
		long pct = number(path);
		if (pct < 0)
			continue;
		snprintf(path, sizeof path, "/sys/class/power_supply/%s/status", e->d_name);
		if (slurp(path, status, sizeof status) < 0)
			*status = 0;
		static const char *const level[] = {
			"\U000F008E", "\U000F007A", "\U000F007B", "\U000F007C", "\U000F007D", "\U000F007E",
			"\U000F007F", "\U000F0080", "\U000F0081", "\U000F0082", "\U000F0079"};
		int charging = !strcmp(status, "Charging"), i = pct > 100 ? 10 : (int)(pct / 10);
		int low = !charging && strcmp(status, "Full") && pct <= 15;
		block("battery", charging ? "\U000F0084" : level[i], low ? RED : charging ? GREEN : MUTED,
		      low ? RED : TEXT, "%ld%%", pct);
	}
	closedir(d);
}

static void volume(void)
{
	int pct = -1, muted = 0;
	char line[128];
	FILE *f = popen("exec wpctl get-volume @DEFAULT_AUDIO_SINK@ 2>/dev/null", "r");
	if (!f)
		return;
	if (fgets(line, sizeof line, f)) {
		double v;
		if (sscanf(line, "Volume: %lf", &v) == 1)
			pct = (int)(v * 100 + 0.5);
		muted = strstr(line, "MUTED") != NULL;
	}
	pclose(f);
	if (pct < 0)
		return;
	if (muted)
		block("volume", "\U000F0581", EMBER, MUTED, "muted");
	else
		block("volume", pct > 60 ? "\U000F057E" : pct > 25 ? "\U000F0580" : "\U000F057F", MUTED, TEXT, "%d%%", pct);
}

static void draw(void)
{
	char when[64];
	time_t now = time(NULL);
	struct tm tm;
	fputs("[", stdout);
	first = 1;
	cpu();
	memory();
	network();
	volume();
	battery();
	localtime_r(&now, &tm);
	strftime(when, sizeof when, "%a %e %b", &tm);
	block("date", "\U000F00ED", MUTED, TEXT, "%s", when);
	strftime(when, sizeof when, "%H:%M", &tm);
	block("clock", NULL, NULL, "#ffffff", "%s", when);
	block("power", "\U000F0425", EMBER, TEXT, "%s", "");
	fputs("],\n", stdout);
	if (fflush(stdout) == EOF)
		exit(0);
}

static void run(const char *cmd)
{
	if (fork() == 0) {
		setsid();
		int fd = open("/dev/null", O_RDWR);
		dup2(fd, 0), dup2(fd, 1), dup2(fd, 2);
		execl("/bin/sh", "sh", "-c", cmd, (char *)NULL);
		_exit(127);
	}
}

static int field(const char *line, const char *key, char *out, size_t len)
{
	const char *p = strstr(line, key);
	if (!p)
		return -1;
	p += strlen(key);
	while (*p == ' ' || *p == ':' || *p == '"')
		p++;
	size_t n = strcspn(p, "\",} ");
	if (n >= len)
		return -1;
	memcpy(out, p, n);
	out[n] = 0;
	return 0;
}

static void click(const char *line)
{
	char name[32], button[8];
	if (field(line, "\"name\"", name, sizeof name) || field(line, "\"button\"", button, sizeof button))
		return;
	int b = atoi(button);
	if (!strcmp(name, "volume")) {
		if (b == 1 || b == 3) run("desktop-volume mute");
		else if (b == 4) run("desktop-volume up");
		else if (b == 5) run("desktop-volume down");
	} else if (b != 1) {
		return;
	} else if (!strcmp(name, "power")) {
		run("desktop-power");
	} else if (!strcmp(name, "cpu") || !strcmp(name, "memory")) {
		run("foot --app-id=floating --title='System monitor' sh -c 'exec htop || exec top'");
	} else if (!strcmp(name, "date") || !strcmp(name, "clock")) {
		run("notify-send -a desktop-osd -r 9102 \"$(date '+%A, %e %B %Y')\" \"<tt>$(cal)</tt>\"");
	} else if (!strcmp(name, "network")) {
		run("notify-send -a desktop-osd -r 9103 Network \"<tt>$(ip -brief address | awk '$1 != \"lo\" {print $1 \"  \" $3}')</tt>\"");
	}
}

int main(void)
{
	struct sigaction sa = {.sa_handler = on_usr1};
	sigaction(SIGUSR1, &sa, NULL);
	signal(SIGPIPE, SIG_DFL);
	fputs("{\"version\":1,\"click_events\":true}\n[\n", stdout);
	struct pollfd p = {.fd = 0, .events = POLLIN};
	char in[1024];
	size_t have = 0;
	struct timespec next, now;
	clock_gettime(CLOCK_MONOTONIC, &next);
	for (;;) {
		clock_gettime(CLOCK_MONOTONIC, &now);
		long left = (next.tv_sec - now.tv_sec) * 1000 + (next.tv_nsec - now.tv_nsec) / 1000000;
		if (refresh || left <= 0) {
			refresh = 0;
			draw();
			/* Every three seconds, but exactly when the minute changes. */
			struct timespec wall;
			clock_gettime(CLOCK_REALTIME, &wall);
			long wait = 60 - wall.tv_sec % 60;
			next = now;
			next.tv_sec += wait < 3 ? wait : 3;
			next.tv_nsec = wait < 3 ? 0 : now.tv_nsec;
			while (waitpid(-1, NULL, WNOHANG) > 0)
				;
			continue;
		}
		int n = poll(&p, 1, (int)left);
		if (n <= 0)
			continue;
		ssize_t r = read(0, in + have, sizeof in - 1 - have);
		if (r <= 0) {
			p.fd = -1; /* no more clicks, keep drawing */
			continue;
		}
		have += r;
		in[have] = 0;
		char *nl, *s = in;
		while ((nl = strchr(s, '\n'))) {
			*nl = 0;
			click(s);
			s = nl + 1;
		}
		have = strlen(s);
		memmove(in, s, have + 1);
		if (have == sizeof in - 1)
			have = 0;
	}
}
