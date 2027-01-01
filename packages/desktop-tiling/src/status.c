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

#ifndef VOLUME_TIMEOUT_MS
#define VOLUME_TIMEOUT_MS 2000
#endif
#ifndef REDRAW_MAX_SECONDS
#define REDRAW_MAX_SECONDS 3
#endif

static volatile sig_atomic_t refresh;
static volatile sig_atomic_t child_changed;
static volatile sig_atomic_t volume_wanted;
static void on_usr1(int s) { (void)s; refresh = 1; volume_wanted = 1; }
static void on_child(int s) { (void)s; child_changed = 1; }

static int first;

/* The volume query runs as a child whose pipe is part of the event loop. */
static int volume_pct = -1, volume_muted;
static pid_t volume_pid = -1;
static int volume_fd = -1;
static char volume_buf[256];
static size_t volume_len;
static struct timespec volume_deadline;

static long remaining_ms(const struct timespec *when, const struct timespec *now)
{
	long long ms = (when->tv_sec - now->tv_sec) * 1000LL + (when->tv_nsec - now->tv_nsec) / 1000000LL;
	return ms <= 0 ? 0 : ms > 3600000 ? 3600000 : (long)ms;
}

static void reap_children(void)
{
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
}

static void start_volume(void)
{
	if (volume_pid >= 0 || volume_fd >= 0)
		return; /* a request made during this query starts when it ends */
	volume_wanted = 0;
	int p[2];
	if (pipe(p))
		return;
	fcntl(p[0], F_SETFD, FD_CLOEXEC);
	fcntl(p[0], F_SETFL, O_NONBLOCK);
	pid_t pid = fork();
	if (pid < 0) {
		close(p[0]), close(p[1]);
		return;
	}
	if (pid == 0) {
		signal(SIGUSR1, SIG_DFL);
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) {
			dup2(devnull, STDERR_FILENO);
			if (devnull > STDERR_FILENO)
				close(devnull);
		}
		if (p[1] != STDOUT_FILENO) {
			dup2(p[1], STDOUT_FILENO);
			close(p[1]);
		}
		if (p[0] != STDIN_FILENO)
			close(p[0]);
		execlp("wpctl", "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", (char *)NULL);
		_exit(127);
	}
	close(p[1]);
	volume_pid = pid;
	volume_fd = p[0];
	volume_len = 0;
	clock_gettime(CLOCK_MONOTONIC, &volume_deadline);
	volume_deadline.tv_sec += VOLUME_TIMEOUT_MS / 1000;
	volume_deadline.tv_nsec += (long)(VOLUME_TIMEOUT_MS % 1000) * 1000000L;
	if (volume_deadline.tv_nsec >= 1000000000L) {
		volume_deadline.tv_sec++;
		volume_deadline.tv_nsec -= 1000000000L;
	}
}

static void finish_volume(void)
{
	pid_t pid = volume_pid;
	if (volume_fd >= 0)
		close(volume_fd);
	volume_fd = -1;
	volume_pid = -1;
	volume_buf[volume_len < sizeof volume_buf ? volume_len : sizeof volume_buf - 1] = 0;
	double value;
	if (volume_len && sscanf(volume_buf, "Volume: %lf", &value) == 1) {
		volume_pct = (int)(value * 100 + 0.5);
		volume_muted = strstr(volume_buf, "MUTED") != NULL;
	}
	if (pid > 0) {
		int status;
		if (waitpid(pid, &status, WNOHANG) == 0)
			kill(pid, SIGTERM);
	}
	refresh = 1;
}

static int drain_volume(void)
{
	char discard[64];
	for (;;) {
		size_t room = sizeof volume_buf - 1 - volume_len;
		ssize_t n = room ? read(volume_fd, volume_buf + volume_len, room)
				 : read(volume_fd, discard, sizeof discard);
		if (n > 0) {
			if (room)
				volume_len += (size_t)n;
			continue;
		}
		if (n == 0)
			return 1;
		if (errno == EINTR)
			continue;
		return errno != EAGAIN && errno != EWOULDBLOCK;
	}
}

static void timeout_volume(void)
{
	if (volume_pid > 0) {
		/* A child of wpctl may still hold the pipe after wpctl was reaped. */
		int status;
		if (waitpid(volume_pid, &status, WNOHANG) == 0) {
			kill(volume_pid, SIGKILL);
			waitpid(volume_pid, &status, WNOHANG);
		}
	}
	volume_pid = -1;
	if (volume_fd >= 0)
		close(volume_fd);
	volume_fd = -1;
	volume_len = 0;
	refresh = 1;
}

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
	if (volume_pct < 0)
		return;
	if (volume_muted)
		block("volume", "\U000F0581", EMBER, MUTED, "muted");
	else
		block("volume", volume_pct > 60 ? "\U000F057E" : volume_pct > 25 ? "\U000F0580" : "\U000F057F",
		      MUTED, TEXT, "%d%%", volume_pct);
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
	struct sigaction sa = {.sa_handler = on_usr1}, child = {.sa_handler = on_child};
	sigaction(SIGUSR1, &sa, NULL);
	sigaction(SIGCHLD, &child, NULL);
	signal(SIGPIPE, SIG_DFL);
	volume_wanted = 1;
	fputs("{\"version\":1,\"click_events\":true}\n[\n", stdout);
	int input_fd = 0;
	char in[1024];
	size_t have = 0;
	struct timespec next, now;
	clock_gettime(CLOCK_MONOTONIC, &next);
	for (;;) {
		clock_gettime(CLOCK_MONOTONIC, &now);
		if (child_changed) {
			child_changed = 0;
			reap_children();
		}
		long left = remaining_ms(&next, &now);
		if (refresh || left == 0) {
			refresh = 0;
			if (volume_wanted)
				start_volume();
			draw();
			/* Every few seconds, but exactly when the minute changes. */
			struct timespec wall;
			clock_gettime(CLOCK_REALTIME, &wall);
			long wait = 60 - wall.tv_sec % 60;
			next = now;
			next.tv_sec += wait < REDRAW_MAX_SECONDS ? wait : REDRAW_MAX_SECONDS;
			next.tv_nsec = wait < REDRAW_MAX_SECONDS ? 0 : now.tv_nsec;
			reap_children();
			continue;
		}
		if (volume_pid > 0 && remaining_ms(&volume_deadline, &now) == 0) {
			timeout_volume();
			continue;
		}
		long timeout = left;
		if (volume_pid > 0) {
			long volume_left = remaining_ms(&volume_deadline, &now);
			if (volume_left < timeout)
				timeout = volume_left;
		}
		struct pollfd f[2] = { {.fd = input_fd, .events = POLLIN},
			{.fd = volume_fd, .events = POLLIN} };
		int n = poll(f, 2, (int)timeout);
		if (n <= 0)
			continue;
		if (f[1].fd >= 0 && f[1].revents && drain_volume())
			finish_volume();
		if (f[0].fd >= 0 && f[0].revents) {
			ssize_t r = read(input_fd, in + have, sizeof in - 1 - have);
			if (r <= 0) {
				input_fd = -1; /* no more clicks, keep drawing */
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
}
