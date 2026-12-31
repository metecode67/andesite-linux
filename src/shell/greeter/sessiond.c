/* andesite-sessiond: the graphical login service.
 *
 * Runs as root on one virtual terminal. In a loop it starts the greeter (an
 * unprivileged program in its own compositor), checks what it is told against
 * /etc/shadow, and runs the session as the user, with a terminal, groups,
 * environment, run-time directory and cgroup of its own.
 * SPDX-License-Identifier: MIT */
#include <crypt.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <poll.h>
#include <pwd.h>
#include <shadow.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/prctl.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>
#include "sessiond.h"

#define ETC "/etc/andesite"
#define STATE "/var/lib/andesite/last-login"
#define FIRST_START ETC "/first-start"
#define SESSIONS "/usr/share/wayland-sessions"
#define GREETER_USER "greeter"
#define UID_FIRST 1000
#define UID_LAST 59999

static int vt = 1, listener = -1, client = -1, sigfd = -1;
static uid_t greeter_uid;
static volatile bool stopping;
static char status_text[512], last_user[64], last_session[64];
/* What the greeter asked for; carried out when it is gone. */
static struct { bool set; char user[64], session[64]; } next;
static unsigned failures;

/* Wrong passwords queue a short delayed reply so the event loop keeps
 * serving other requests and signals while the backoff runs. */
#define MAX_PENDING_REPLIES 8
typedef struct {
  int fd;
  struct timespec deadline;
  char *data;
  size_t n;
} PendingReply;
static PendingReply pending_replies[MAX_PENDING_REPLIES];
static unsigned npending;

__attribute__((format(printf, 2, 3))) static void note(int level, const char *fmt, ...)
{
	va_list ap, aq;
	va_start(ap, fmt);
	va_copy(aq, ap);
	vsyslog(level, fmt, ap);
	vfprintf(stderr, fmt, aq);
	fputc('\n', stderr);
	va_end(aq);
	va_end(ap);
}

static bool write_file(const char *path, const char *text)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	bool ok = fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	if (fd >= 0)
		close(fd);
	return ok;
}

/* First line of a small file; false if there is none. */
static bool read_line(const char *path, char *buf, size_t size)
{
	FILE *f = fopen(path, "re");
	bool ok = f && fgets(buf, size, f);
	if (f)
		fclose(f);
	if (ok)
		buf[strcspn(buf, "\r\n")] = 0;
	return ok && *buf;
}

/* KEY=value from a shell-like file, quotes removed. */
static bool read_key(const char *path, const char *key, char *buf, size_t size)
{
	FILE *f = fopen(path, "re");
	char line[512];
	size_t n = strlen(key);
	bool found = false;
	while (f && fgets(line, sizeof line, f))
		if (!strncmp(line, key, n) && line[n] == '=') {
			char *v = line + n + 1;
			v[strcspn(v, "\r\n")] = 0;
			if ((*v == '"' || *v == '\'') && v[1] && v[strlen(v) - 1] == *v) {
				v[strlen(v) - 1] = 0;
				v++;
			}
			snprintf(buf, size, "%s", v);
			found = *v;
		}
	if (f)
		fclose(f);
	return found;
}

static bool safe_name(const char *s)
{
	if (!*s || *s == '.' || *s == '-' || strlen(s) > 60)
		return false;
	for (; *s; s++)
		if (!isalnum((unsigned char)*s) && !strchr("._-", *s))
			return false;
	return true;
}

/* --- accounts --------------------------------------------------------------- */

static bool can_log_in(const struct passwd *p)
{
	const char *sh = strrchr(p->pw_shell, '/');
	return p->pw_uid >= UID_FIRST && p->pw_uid <= UID_LAST && safe_name(p->pw_name) &&
	       !(sh && (!strcmp(sh, "/nologin") || !strcmp(sh, "/false")));
}

/* NULL when the password is right, else what to tell the user. */
static const char *check_password(const char *name, const char *password)
{
	const struct passwd *p = getpwnam(name);
	const struct spwd *s = p ? getspnam(name) : NULL;
	/* The same work for a name that does not exist. */
	const char *hash = s ? s->sp_pwdp : "$6$andesite$x";
	if (!p || !can_log_in(p) || !s) {
		crypt(password, hash);
		return "That did not work. Please try again.";
	}
	long today = time(NULL) / 86400;
	if (s->sp_expire > 0 && today >= s->sp_expire)
		return "This account has expired.";
	if (!*hash)
		return *password ? "That did not work. Please try again." : NULL;
	if (*hash == '!' || *hash == '*')
		return "This account is locked.";
	const char *got = crypt(password, hash);
	size_t n = strlen(hash);
	unsigned char diff = !got || strlen(got) != n;
	for (size_t i = 0; !diff && i < n; i++)
		diff |= got[i] ^ hash[i];
	return diff ? "The password is wrong. Please try again." : NULL;
}

/* --- requests ------------------------------------------------------------------ */

typedef struct { char data[SESSIOND_MAX]; size_t n; unsigned delay_ms; } Reply;

static void add(Reply *r, const char *s)
{
	size_t len = strlen(s) + 1;
	if (r->n + len <= sizeof r->data) {
		memcpy(r->data + r->n, s, len);
		r->n += len;
	}
}

static void fail(Reply *r, const char *text)
{
	r->n = 0;
	add(r, "error");
	add(r, text);
}

/* Keep the original brute-force slowdown: 1 s for the first failures, then
 * the failure count, capped at 10 s. Authentication requests have a longer
 * client deadline (see client.c), so throttled errors stay errors rather than
 * turning into timeouts. */
static unsigned wrong_password_delay_ms(unsigned count)
{
	unsigned seconds = count < 3 ? 1 : count < 10 ? count : 10;
	return seconds * 1000;
}

static bool pending_add(int fd, const char *data, size_t n, unsigned delay_ms)
{
	char *copy = malloc(n ? n : 1);
	if (!copy)
		return false;
	memcpy(copy, data, n);
	if (npending == MAX_PENDING_REPLIES) {
		close(pending_replies[0].fd);
		free(pending_replies[0].data);
		memmove(&pending_replies[0], &pending_replies[1], (npending - 1) * sizeof pending_replies[0]);
		npending--;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	PendingReply *p = &pending_replies[npending++];
	p->fd = fd;
	p->data = copy;
	p->n = n;
	p->deadline = now;
	long long ns = p->deadline.tv_nsec + (long long)(delay_ms % 1000) * 1000000;
	p->deadline.tv_sec += (time_t)(delay_ms / 1000 + (unsigned)(ns / 1000000000));
	p->deadline.tv_nsec = (long)(ns % 1000000000);
	return true;
}

static void pending_send_due(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	for (unsigned i = 0; i < npending;) {
		PendingReply *p = &pending_replies[i];
		bool due = p->deadline.tv_sec < now.tv_sec ||
		           (p->deadline.tv_sec == now.tv_sec && p->deadline.tv_nsec <= now.tv_nsec);
		if (!due) {
			i++;
			continue;
		}
		ssize_t sent = send(p->fd, p->data, p->n, MSG_NOSIGNAL);
		if (sent != (ssize_t)p->n)
			close(p->fd);
		else if (client < 0)
			client = p->fd; /* keep the single greeter connection for its next request */
		else
			close(p->fd); /* a newer connection took its place */
		free(p->data);
		if (i + 1 < npending)
			memmove(&pending_replies[i], &pending_replies[i + 1],
			        (npending - i - 1) * sizeof pending_replies[0]);
		npending--;
	}
}

static int pending_timeout_ms(int max_ms)
{
	if (!npending)
		return max_ms;
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	int timeout = max_ms;
	for (unsigned i = 0; i < npending; i++) {
		PendingReply *p = &pending_replies[i];
		long long diff = (long long)(p->deadline.tv_sec - now.tv_sec) * 1000000000LL +
		                 (p->deadline.tv_nsec - now.tv_nsec);
		int ms = 0;
		if (diff > 0) {
			long long wait = (diff + 999999) / 1000000;
			ms = wait > max_ms ? max_ms : (int)wait;
		}
		if (ms < timeout)
			timeout = ms;
	}
	return timeout;
}

static void pending_clear(void)
{
	for (unsigned i = 0; i < npending; i++) {
		close(pending_replies[i].fd);
		free(pending_replies[i].data);
	}
	npending = 0;
}

static void user_list(Reply *r)
{
	struct passwd *p;
	add(r, "ok");
	setpwent();
	while ((p = getpwent())) {
		if (!can_log_in(p))
			continue;
		char uid[16], icon[128], gecos[256];
		struct passwd copy = *p;
		snprintf(gecos, sizeof gecos, "%s", p->pw_gecos);
		gecos[strcspn(gecos, ",")] = 0;
		snprintf(uid, sizeof uid, "%u", (unsigned)p->pw_uid);
		snprintf(icon, sizeof icon, "/var/lib/andesite/icons/%s.png", p->pw_name);
		const struct spwd *s = getspnam(copy.pw_name);
		add(r, copy.pw_name);
		add(r, gecos);
		add(r, uid);
		add(r, access(icon, R_OK) ? "" : icon);
		add(r, s && !*s->sp_pwdp ? "none" : "password");
	}
	endpwent();
}

static bool session_exists(const char *id)
{
	char path[160];
	snprintf(path, sizeof path, SESSIONS "/%s.desktop", id);
	return safe_name(id) && !access(path, R_OK);
}

/* The look chosen in the assistant, and the screen reader (yes or no), as the user's own settings. */
static void write_look(const struct passwd *p, const char *scheme, const char *accent, const char *style, const char *reader)
{
	char text[320];
	if (!safe_name(scheme) || !safe_name(accent) || !safe_name(style))
		return;
	int n = snprintf(text, sizeof text, "[org/andesite/desktop]\ncolor-scheme='%s'\naccent='%s'\ndesktop-style='%s'\nscreen-reader=%s\nsetup-done=true\n",
			 scheme, accent, style, strcmp(reader, "yes") ? "false" : "true");
	if (n >= (int)sizeof text)
		return;
	pid_t pid = fork();
	if (pid == 0) { /* as the user: the home directory is not ours to trust */
		if (initgroups(p->pw_name, p->pw_gid) || setgid(p->pw_gid) || setuid(p->pw_uid) || chdir(p->pw_dir))
			_exit(1);
		umask(077);
		mkdir(".config", 0700);
		mkdir(".config/glib-2.0", 0700);
		mkdir(".config/glib-2.0/settings", 0700);
		int fd = open(".config/glib-2.0/settings/keyfile", O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		_exit(fd < 0 || write(fd, text, n) != n);
	}
	if (pid > 0)
		waitpid(pid, NULL, 0);
}

static void handle(char **arg, int n, Reply *r)
{
	const char *cmd = arg[0];
	if (!strcmp(cmd, "users") && n == 1)
		user_list(r);
	else if (!strcmp(cmd, "status") && n == 1) {
		add(r, "ok");
		add(r, status_text);
		add(r, last_user);
		add(r, last_session);
	} else if ((!strcmp(cmd, "login") && n == 4) || (!strcmp(cmd, "setup-done") && n == 7)) {
		bool setup = *cmd == 's';
		const char *session = setup || !*arg[3] ? "andesite" : arg[3];
		if (setup && access(FIRST_START, F_OK))
			return fail(r, "The first start is over.");
		const char *problem = check_password(arg[1], arg[2]);
		if (problem) {
			failures++;
			note(LOG_NOTICE, "failed login for %.60s on tty%d", arg[1], vt);
			fail(r, problem);
			r->delay_ms = wrong_password_delay_ms(failures);
			return;
		}
		if (!session_exists(session))
			return fail(r, "This session is not installed.");
		failures = 0;
		snprintf(next.user, sizeof next.user, "%s", arg[1]);
		snprintf(next.session, sizeof next.session, "%s", session);
		next.set = true;
		if (setup) {
			write_look(getpwnam(arg[1]), arg[3], arg[4], arg[5], arg[6]);
			unlink(FIRST_START);
		}
		add(r, "ok");
	} else if ((!strcmp(cmd, "poweroff") || !strcmp(cmd, "reboot")) && n == 1) {
		pid_t p = fork();
		if (!p) {
			execl("/usr/bin/shutdown", "shutdown", *cmd == 'p' ? "-p" : "-r", (char *)NULL);
			_exit(127);
		}
		add(r, "ok");
	} else if (!strcmp(cmd, "suspend") && n == 1) {
		if (write_file("/sys/power/state", "mem"))
			add(r, "ok");
		else
			fail(r, "This computer cannot sleep.");
	} else
		fail(r, "Unknown request.");
}

static void serve(void)
{
	static char buf[SESSIOND_MAX + 1];
	static Reply r;
	char *arg[16] = { 0 };
	int n = 0;
	ssize_t len = recv(client, buf, SESSIOND_MAX, 0);
	if (len <= 0) {
		close(client);
		client = -1;
		return;
	}
	buf[len] = 0;
	for (char *p = buf; p < buf + len && n < 16; p += strlen(p) + 1)
		arg[n++] = p;
	r.n = 0;
	r.delay_ms = 0;
	handle(arg, n, &r);
	explicit_bzero(buf, sizeof buf);
	if (r.delay_ms && pending_add(client, r.data, r.n, r.delay_ms))
		client = -1; /* the pending reply owns the connection for now */
	else
		send(client, r.data, r.n, MSG_NOSIGNAL);
}

static void welcome(void)
{
	struct ucred c;
	socklen_t len = sizeof c;
	int fd = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
	if (fd < 0)
		return;
	if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &c, &len) || c.uid != greeter_uid) {
		note(LOG_WARNING, "refused a connection from uid %d", (int)c.uid);
		close(fd);
		return;
	}
	if (client >= 0)
		close(client);
	client = fd;
}

/* --- processes ------------------------------------------------------------------- */

static void runtime_dir(const struct passwd *p, bool create)
{
	char dir[64];
	snprintf(dir, sizeof dir, "/run/user/%u", (unsigned)p->pw_uid);
	if (!create) {
		umount2(dir, MNT_DETACH);
		rmdir(dir);
		return;
	}
	mkdir("/run/user", 01777);
	if (mkdir(dir, 0700) == 0 || errno == EEXIST) {
		struct stat st;
		char opt[96];
		if (lstat(dir, &st) || !S_ISDIR(st.st_mode)) {
			unlink(dir);
			mkdir(dir, 0700);
		} else if (st.st_uid == p->pw_uid && (st.st_mode & 0777) == 0700)
			return; /* a second session of the same user */
		snprintf(opt, sizeof opt, "mode=0700,size=20%%,uid=%u,gid=%u", (unsigned)p->pw_uid, (unsigned)p->pw_gid);
		if (mount("tmpfs", dir, "tmpfs", MS_NOSUID | MS_NODEV, opt)) {
			if (chown(dir, p->pw_uid, p->pw_gid) || chmod(dir, 0700))
				note(LOG_ERR, "cannot prepare %s: %s", dir, strerror(errno));
		}
	}
}

static void cgroup_path(char *buf, size_t size, const char *what)
{
	snprintf(buf, size, "/sys/fs/cgroup/session-tty%d%s", vt, what);
}

static void reset_tty(void)
{
	char path[24];
	snprintf(path, sizeof path, "/dev/tty%d", vt);
	int fd = open(path, O_RDWR | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return;
	struct vt_mode m = { .mode = VT_AUTO };
	ioctl(fd, VT_SETMODE, &m);
	ioctl(fd, KDSETMODE, KD_TEXT);
	ioctl(fd, KDSKBMODE, K_UNICODE);
	ioctl(fd, VT_ACTIVATE, vt);
	if (write(fd, "\033[H\033[2J\033[3J", 11) < 0) {}
	if (fchown(fd, 0, 5) || fchmod(fd, 0600)) {}
	close(fd);
}

/* The boot splash keeps its picture up until the greeter draws. */
static bool take_over_splash(void)
{
	int st = -1;
	pid_t p = fork();
	if (p == 0) {
		execl("/usr/bin/andesite-splash", "andesite-splash", "retain", (char *)NULL);
		_exit(127);
	}
	return p > 0 && waitpid(p, &st, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

static bool cmdline_has(const char *word)
{
	char buf[4096] = " ", want[32];
	FILE *f = fopen("/proc/cmdline", "re");
	size_t n = f ? fread(buf + 1, 1, sizeof buf - 3, f) : 0;
	if (f)
		fclose(f);
	buf[n + 1] = 0;
	buf[strcspn(buf, "\n")] = ' ';
	snprintf(want, sizeof want, " %s ", word);
	return strstr(buf, want) != NULL;
}

static void set_locale_env(const struct passwd *p)
{
	char v[256], path[512];
	const char *vc = "/etc/vconsole.conf";
	snprintf(path, sizeof path, "%s/.config/locale.conf", p->pw_dir);
	if (read_key(path, "LANG", v, sizeof v) || read_key("/etc/locale.conf", "LANG", v, sizeof v))
		setenv("LANG", v, 1);
	else
		setenv("LANG", "C.UTF-8", 1);
	if (read_key(vc, "XKBLAYOUT", v, sizeof v))
		setenv("XKB_DEFAULT_LAYOUT", v, 1);
	if (read_key(vc, "XKBVARIANT", v, sizeof v))
		setenv("XKB_DEFAULT_VARIANT", v, 1);
}

/* In the child: become the user on our terminal and start the command. */
static _Noreturn void become(const struct passwd *p, char *const argv[], const char *desktop, bool greeter, int logfd)
{
	char buf[256];
	sigset_t none;
	sigemptyset(&none);
	sigprocmask(SIG_SETMASK, &none, NULL);
	signal(SIGPIPE, SIG_DFL);
	cgroup_path(buf, sizeof buf, "/cgroup.procs");
	write_file(buf, "0");
	setsid();
	snprintf(buf, sizeof buf, "/dev/tty%d", vt);
	int tty = open(buf, O_RDWR);
	if (tty >= 0) {
		if (fchown(tty, p->pw_uid, 5) || fchmod(tty, 0620)) {}
		ioctl(tty, TIOCSCTTY, 1);
		dup2(tty, 0);
		if (tty > 2)
			close(tty);
	}
	dup2(logfd, 1);
	dup2(logfd, 2);
	if (initgroups(p->pw_name, p->pw_gid) || setgid(p->pw_gid) || setuid(p->pw_uid)) {
		perror("cannot become the user");
		_exit(126);
	}
	clearenv();
	setenv("PATH", "/usr/local/bin:/usr/bin", 1);
	setenv("HOME", p->pw_dir, 1);
	setenv("USER", p->pw_name, 1);
	setenv("LOGNAME", p->pw_name, 1);
	setenv("SHELL", *p->pw_shell ? p->pw_shell : "/bin/sh", 1);
	snprintf(buf, sizeof buf, "/run/user/%u", (unsigned)p->pw_uid);
	setenv("XDG_RUNTIME_DIR", buf, 1);
	setenv("XDG_SEAT", "seat0", 1);
	snprintf(buf, sizeof buf, "%d", vt);
	setenv("XDG_VTNR", buf, 1);
	setenv("XDG_SESSION_TYPE", "wayland", 1);
	setenv("XDG_SESSION_CLASS", greeter ? "greeter" : "user", 1);
	setenv("XDG_CURRENT_DESKTOP", desktop, 1);
	setenv("XDG_SESSION_DESKTOP", desktop, 1);
	set_locale_env(p);
	umask(022);
	if (chdir(p->pw_dir) && chdir("/")) {}
	execv(argv[0], argv);
	fprintf(stderr, "cannot start %s: %s\n", argv[0], strerror(errno));
	_exit(127);
}

static void end_leftovers(void)
{
	char path[128];
	/* Give programs a moment to save their state, then end them all. */
	cgroup_path(path, sizeof path, "/cgroup.procs");
	for (int round = 0; round < 15; round++) {
		FILE *f = fopen(path, "re");
		int pid, n = 0;
		while (f && fscanf(f, "%d", &pid) == 1) {
			n++;
			if (!round)
				kill(pid, SIGTERM);
		}
		if (f)
			fclose(f);
		if (!n)
			break;
		usleep(100000);
	}
	cgroup_path(path, sizeof path, "/cgroup.kill");
	write_file(path, "1");
	usleep(20000);
	cgroup_path(path, sizeof path, "");
	rmdir(path);
}

/* Wait for signals, connections and due replies until pid ends. */
static int service_loop(pid_t pid, bool greeter)
{
	int status = -1;
	while (pid > 0) {
		int st;
		pid_t r;
		bool ended = false;
		/* Orphans of the session come to us as well. */
		while ((r = waitpid(-1, &st, WNOHANG)) > 0)
			if (r == pid) {
				status = st;
				ended = true;
			}
		if (ended || (r < 0 && errno == ECHILD))
			break;
		pending_send_due();
		struct pollfd f[3] = {
			{ sigfd, POLLIN, 0 },
			{ greeter ? listener : -1, POLLIN, 0 },
			{ client, POLLIN, 0 },
		};
		if (poll(f, 3, pending_timeout_ms(1000)) < 0)
			continue;
		if (f[0].revents & POLLIN) {
			struct signalfd_siginfo si;
			if (read(sigfd, &si, sizeof si) == sizeof si && si.ssi_signo != SIGCHLD && !stopping) {
				stopping = true;
				kill(-pid, SIGTERM);
				kill(pid, SIGTERM);
			}
		}
		/* Serve the current request before replacing its connection with a new one. */
		if (f[2].fd >= 0 && f[2].fd == client && f[2].revents)
			serve();
		if (greeter && (f[1].revents & POLLIN) != 0)
			welcome();
	}
	pending_clear();
	return status;
}

/* Start a command as the user and wait. Returns the wait status; `seconds` is how long it ran. */
static int run(const struct passwd *user, char *const argv[], const char *desktop, bool greeter, double *seconds)
{
	struct passwd p = *user;
	struct timespec a, b;
	char path[128];
	int status = -1;
	p.pw_name = strdup(user->pw_name), p.pw_dir = strdup(user->pw_dir), p.pw_shell = strdup(user->pw_shell);

	runtime_dir(&p, true);
	cgroup_path(path, sizeof path, "");
	mkdir(path, 0755);
	mkdir("/var/log/andesite", 0755);
	snprintf(path, sizeof path, "/var/log/andesite/%s.log", greeter ? "greeter" : "session");
	unlink(path);
	int logfd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC | O_NOFOLLOW, 0600);
	if (logfd >= 0 && fchown(logfd, p.pw_uid, p.pw_gid)) {}

	clock_gettime(CLOCK_MONOTONIC, &a);
	pid_t pid = fork();
	if (pid == 0)
		become(&p, argv, desktop, greeter, logfd);
	close(logfd);
	status = service_loop(pid, greeter);
	clock_gettime(CLOCK_MONOTONIC, &b);
	*seconds = b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9;
	end_leftovers();
	runtime_dir(&p, false);
	if (client >= 0)
		close(client);
	client = -1;
	free(p.pw_name), free(p.pw_dir), free(p.pw_shell);
	return status;
}

/* The last lines a failed session wrote. */
static void log_tail(const char *path, char *buf, size_t size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	char t[1024];
	off_t end = fd < 0 ? 0 : lseek(fd, 0, SEEK_END);
	lseek(fd, end > 1000 ? end - 1000 : 0, SEEK_SET);
	ssize_t n = fd < 0 ? 0 : read(fd, t, sizeof t - 1);
	if (fd >= 0)
		close(fd);
	if (n < 0)
		n = 0;
	while (n && isspace((unsigned char)t[n - 1]))
		n--;
	t[n] = 0;
	char *line = strrchr(t, '\n');
	snprintf(buf, size, "%.200s", line ? line + 1 : t);
}

static void session(const char *name, const char *id)
{
	const struct passwd *p = getpwnam(name);
	char path[160], exec[400] = "", cmd[420], desktop[64] = "Andesite", err[256];
	double seconds = 0;
	status_text[0] = 0;
	if (!p || !can_log_in(p) || !session_exists(id)) {
		snprintf(status_text, sizeof status_text, "The session could not be started.");
		return;
	}
	snprintf(path, sizeof path, SESSIONS "/%s.desktop", id);
	read_key(path, "Exec", exec, sizeof exec);
	read_key(path, "DesktopNames", desktop, sizeof desktop);
	desktop[strcspn(desktop, ";")] = 0;
	snprintf(cmd, sizeof cmd, "exec %s", *exec ? exec : "/usr/bin/andesite-session");
	const char *sh = *p->pw_shell ? p->pw_shell : "/bin/sh";
	char *argv[] = { (char *)sh, "-l", "-c", cmd, NULL };

	FILE *f = fopen(STATE, "we");
	if (f) {
		fprintf(f, "%s\n%s\n", name, id);
		fclose(f);
	}
	snprintf(last_user, sizeof last_user, "%s", name);
	snprintf(last_session, sizeof last_session, "%s", id);
	note(LOG_INFO, "session %s of %s starts on tty%d", id, name, vt);
	int st = run(p, argv, desktop, false, &seconds);
	bool ok = WIFEXITED(st) && WEXITSTATUS(st) == 0;
	note(ok ? LOG_INFO : LOG_WARNING, "session of %s ended after %.0f s (status 0x%x)", name, seconds, st);
	if (!ok && !stopping) {
		log_tail("/var/log/andesite/session.log", err, sizeof err);
		snprintf(status_text, sizeof status_text, "The desktop ended unexpectedly.%s%s", *err ? "\n" : "", err);
	} else if (seconds < 3 && !stopping)
		snprintf(status_text, sizeof status_text, "The desktop ended right after it started.");
}

int main(int argc, char **argv)
{
	char autologin[64] = "", name[64];
	bool first = true;
	unsigned bad = 0;
	if (argc > 1 && !strncmp(argv[1], "tty", 3))
		vt = atoi(argv[1] + 3);
	if (geteuid() || vt < 1 || vt > 63) {
		fputs("usage: andesite-sessiond [ttyN]   (as root, from the service \"greeter\")\n", stderr);
		return 2;
	}
	if (cmdline_has("text"))
		return 0; /* getty has the terminal this time */
	openlog("andesite-sessiond", LOG_PID, LOG_AUTHPRIV);
	const struct passwd *g = getpwnam(GREETER_USER);
	if (!g) {
		note(LOG_ERR, "there is no user \"" GREETER_USER "\"");
		return 1;
	}
	greeter_uid = g->pw_uid;
	prctl(PR_SET_CHILD_SUBREAPER, 1);
	signal(SIGPIPE, SIG_IGN);
	sigset_t set;
	sigemptyset(&set);
	sigaddset(&set, SIGTERM);
	sigaddset(&set, SIGINT);
	sigaddset(&set, SIGHUP);
	sigaddset(&set, SIGCHLD);
	sigprocmask(SIG_BLOCK, &set, NULL);
	sigfd = signalfd(-1, &set, SFD_CLOEXEC | SFD_NONBLOCK);

	struct sockaddr_un a = { .sun_family = AF_UNIX, .sun_path = SESSIOND_SOCKET };
	mkdir("/run/andesite", 0755);
	unlink(SESSIOND_SOCKET);
	unlink("/run/andesite/greeter-failed");
	listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
	umask(077);
	if (listener < 0 || bind(listener, (struct sockaddr *)&a, sizeof a) || listen(listener, 4) ||
	    chown(SESSIOND_SOCKET, greeter_uid, 0)) {
		note(LOG_ERR, SESSIOND_SOCKET ": %s", strerror(errno));
		return 1;
	}
	umask(022);

	FILE *f = fopen(STATE, "re");
	if (f) {
		if (fscanf(f, "%63s %63s", last_user, last_session) < 1)
			*last_user = 0;
		fclose(f);
	}
	if (!take_over_splash())
		reset_tty();

	while (!stopping) {
		/* Only once after the start, so that logging out leads to the greeter. */
		*autologin = 0;
		if (first && access(FIRST_START, F_OK) &&
		    (read_line("/run/andesite/autologin", autologin, sizeof autologin) ||
		     read_line(ETC "/autologin", autologin, sizeof autologin))) {
			const char *s = session_exists(last_session) && !strcmp(last_user, autologin) ? last_session : "andesite";
			snprintf(name, sizeof name, "%s", s);
			session(autologin, name);
		}
		first = false;
		if (stopping)
			break;

		char *cmd[] = { "/usr/lib/andesite/greeter-session", access(FIRST_START, F_OK) ? "greeter" : "setup", NULL };
		double seconds = 0;
		next.set = false;
		int st = run(getpwnam(GREETER_USER), cmd, "Andesite", true, &seconds);
		if (next.set && !stopping) {
			bad = 0;
			session(next.user, next.session);
			continue;
		}
		if (stopping)
			break;
		note(LOG_WARNING, "the greeter ended after %.0f s (status 0x%x)", seconds, st);
		if (seconds < 10 && ++bad >= 3) {
			char err[256];
			log_tail("/var/log/andesite/greeter.log", err, sizeof err);
			note(LOG_ERR, "the greeter does not start, giving up: %s", err);
			reset_tty();
			unlink(SESSIOND_SOCKET);
			FILE *why = fopen("/run/andesite/greeter-failed", "we"); /* getty shows it */
			if (why) {
				fputs("The graphical login did not start. The reason is in /var/log/andesite/greeter.log.\n", why);
				fclose(why);
			}
			return 1; /* the service hands the terminal to a text login */
		}
		sleep(1);
	}
	reset_tty();
	unlink(SESSIOND_SOCKET);
	return 0;
}
