/* Wait until the sway compositor's IPC connection closes.
 * Handles an IPC socket that appears after this starts, and falls back to
 * watching the compositor process when the IPC socket never appears. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif

static int connect_socket(const char *path)
{
	struct sockaddr_un addr;

	if (strlen(path) >= sizeof addr.sun_path)
		return -1;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	memset(&addr, 0, sizeof addr);
	addr.sun_family = AF_UNIX;
	memcpy(addr.sun_path, path, strlen(path) + 1);
	if (connect(fd, (struct sockaddr *)&addr, sizeof addr) < 0) {
		int e = errno;
		close(fd);
		errno = e;
		return -1;
	}
	return fd;
}

/* A socket file can briefly exist before listen() is called; retry a refused
 * connection for a short time only after an inotify event, never while idle. */
static int connect_ready(const char *path)
{
	for (int i = 0; i < 50; i++) {
		int fd = connect_socket(path);
		if (fd >= 0)
			return fd;
		if (errno == ENOENT || errno != ECONNREFUSED)
			return -1;
		struct timespec ts = { .tv_sec = 0, .tv_nsec = 10 * 1000 * 1000 };
		nanosleep(&ts, NULL);
	}
	return -1;
}

static int try_runtime_socket(const char *runtime)
{
	char prefix[64], path[PATH_MAX];
	DIR *dir = opendir(runtime);
	if (!dir)
		return -1;
	snprintf(prefix, sizeof prefix, "sway-ipc.%u.", (unsigned)getuid());
	struct dirent *entry;
	int fd = -1;
	while ((entry = readdir(dir))) {
		size_t n = strlen(entry->d_name);
		if (strncmp(entry->d_name, prefix, strlen(prefix)) ||
		    n < strlen(prefix) + 5 || strcmp(entry->d_name + n - 5, ".sock"))
			continue;
		snprintf(path, sizeof path, "%s/%s", runtime, entry->d_name);
		fd = connect_ready(path);
		if (fd >= 0)
			break;
	}
	closedir(dir);
	return fd;
}

static int send_subscribe(int fd)
{
	static const unsigned char magic[6] = { 'i', '3', '-', 'i', 'p', 'c' };
	static const char payload[] = "[\"shutdown\"]";
	unsigned char message[14 + sizeof payload - 1];
	uint32_t length = (uint32_t)(sizeof payload - 1), type = 2; /* IPC_SUBSCRIBE */

	memcpy(message, magic, 6);
	memcpy(message + 6, &length, sizeof length);
	memcpy(message + 10, &type, sizeof type);
	memcpy(message + 14, payload, length);
	size_t done = 0;
	while (done < sizeof message) {
		ssize_t n = write(fd, message + done, sizeof message - done);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		if (n == 0)
			return -1;
		done += (size_t)n;
	}
	return 0;
}

static int watch_connected(int fd, int pidfd)
{
	/* The subscription reply and events are not needed: the connection
	 * closing (or the compositor process exiting) ends the session. */
	send_subscribe(fd);
	for (;;) {
		struct pollfd fds[2] = {
			{ .fd = fd, .events = POLLIN },
			{ .fd = pidfd, .events = POLLIN },
		};
		int r = poll(fds, pidfd >= 0 ? 2 : 1, -1);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return 0;
		}
		if (pidfd >= 0 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)))
			return 0;
		if (fds[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) {
			char buf[4096];
			ssize_t n = read(fd, buf, sizeof buf);
			if (n > 0 || (n < 0 && errno == EINTR))
				continue;
			return 0;
		}
	}
}

/* Wait for an inotify event or compositor exit. Returns 1 on compositor exit. */
static int wait_event(int ifd, int pidfd)
{
	for (;;) {
		struct pollfd fds[2] = {
			{ .fd = ifd, .events = POLLIN },
			{ .fd = pidfd, .events = POLLIN },
		};
		int r = poll(fds, pidfd >= 0 ? 2 : 1, -1);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}
		if (pidfd >= 0 && (fds[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)))
			return 1;
		if (ifd >= 0 && (fds[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
			char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
			while (read(ifd, buf, sizeof buf) > 0)
				;
			return 0;
		}
	}
}

int main(int argc, char **argv)
{
	signal(SIGPIPE, SIG_IGN);

	const char *path = argc > 1 && *argv[1] ? argv[1] : NULL;
	if (!path) {
		path = getenv("SWAYSOCK");
		if (path && !*path)
			path = NULL;
	}
	if (!path) {
		path = getenv("I3SOCK");
		if (path && !*path)
			path = NULL;
	}
	pid_t compositor = 0;
	if (argc > 2 && *argv[2])
		compositor = (pid_t)strtol(argv[2], NULL, 10);
	int pidfd = compositor > 1 ? (int)syscall(SYS_pidfd_open, compositor, 0) : -1;
	if (pidfd < 0 && compositor > 1 && kill(compositor, 0) < 0 && errno == ESRCH)
		return 0; /* the compositor exited before this watcher started */

	char dir[PATH_MAX], runtime[PATH_MAX];
	if (path) {
		const char *slash = strrchr(path, '/');
		if (!slash) {
			snprintf(dir, sizeof dir, ".");
		} else if (slash == path) {
			snprintf(dir, sizeof dir, "/");
		} else {
			size_t n = (size_t)(slash - path);
			if (n >= sizeof dir)
				n = sizeof dir - 1;
			memcpy(dir, path, n);
			dir[n] = 0;
		}
	} else {
		const char *rt = getenv("XDG_RUNTIME_DIR");
		if (!rt || !*rt)
			rt = "/tmp";
		snprintf(runtime, sizeof runtime, "%s", rt);
		snprintf(dir, sizeof dir, "%s", runtime);
	}

	int ifd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
	if (ifd >= 0) {
		if (inotify_add_watch(ifd, dir, IN_CREATE | IN_MOVED_TO | IN_ATTRIB |
				IN_DELETE | IN_MOVED_FROM | IN_DELETE_SELF | IN_MOVE_SELF) < 0) {
			close(ifd);
			ifd = -1;
		}
	}

	int fd = path ? connect_ready(path) : try_runtime_socket(runtime);
	while (fd < 0) {
		if (ifd < 0) {
			if (pidfd < 0)
				for (;;) pause();
			struct pollfd p = { .fd = pidfd, .events = POLLIN };
			for (;;) {
				int r = poll(&p, 1, -1);
				if (r < 0 && errno == EINTR)
					continue;
				close(pidfd);
				return 0;
			}
		}
		if (wait_event(ifd, pidfd)) {
			close(ifd);
			if (pidfd >= 0)
				close(pidfd);
			return 0;
		}
		fd = path ? connect_ready(path) : try_runtime_socket(runtime);
	}
	if (ifd >= 0)
		close(ifd);
	int status = watch_connected(fd, pidfd);
	close(fd);
	if (pidfd >= 0)
		close(pidfd);
	return status;
}
