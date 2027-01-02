/* File access confined to the target root: openat2(RESOLVE_IN_ROOT) makes the
 * kernel resolve every symlink and ".." as if the root were "/". */
#include "quarry.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

int root_fd = -1;
const char *root_path = "/";

void fs_open_root(const char *path)
{
	char *r = realpath(path, NULL);
	if (!r)
		die("--root %s: %s", path, strerror(errno));
	root_path = r;
	root_fd = open(r, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (root_fd < 0)
		die("%s: %s", r, strerror(errno));
}

bool path_ok(const char *p)
{
	if (!*p || *p == '/' || strlen(p) >= 4096)
		return false;
	while (*p) {
		size_t n = strcspn(p, "/");
		if (n == 0 || n > 255 || (n == 1 && p[0] == '.') || (n == 2 && p[0] == '.' && p[1] == '.'))
			return false;
		for (size_t i = 0; i < n; i++)
			if ((unsigned char)p[i] < 0x20 || p[i] == 0x7f)
				return false;
		p += n;
		if (*p == '/' && !*++p)
			return false; /* trailing slash */
	}
	return true;
}

int fs_open(const char *path, int flags, mode_t mode)
{
	struct open_how how = { .flags = (uint64_t)(flags | O_CLOEXEC), .resolve = RESOLVE_IN_ROOT | RESOLVE_NO_MAGICLINKS };
	if (flags & O_CREAT)
		how.mode = mode;
	for (int tries = 0;; tries++) {
		long fd = syscall(SYS_openat2, root_fd, *path ? path : ".", &how, sizeof how);
		if (fd >= 0)
			return (int)fd;
		if (errno == ENOSYS)
			die("this kernel is too old for quarry (needs openat2, Linux 5.6)");
		/* EAGAIN: a concurrent rename raced with the lookup. */
		if ((errno != EAGAIN || tries > 100) && errno != EINTR)
			return -1;
	}
}

int fs_dir(const char *path, bool create)
{
	int fd = fs_open(path, O_RDONLY | O_DIRECTORY, 0);
	if (fd >= 0 || !create || errno != ENOENT)
		return fd;
	char *p = xstrdup(path), *slash = strrchr(p, '/');
	int up = -1;
	if (slash) {
		*slash = 0;
		up = fs_dir(p, true);
	} else
		up = fs_dir("", false);
	if (up < 0)
		return -1;
	int r = mkdirat(up, slash ? slash + 1 : p, 0755), e = errno;
	close(up);
	free(p);
	if (r < 0 && e != EEXIST) {
		errno = e;
		return -1;
	}
	return fs_open(path, O_RDONLY | O_DIRECTORY, 0);
}

static int cached_fd = -1;
static char *cached_dir;

void fs_forget(void)
{
	if (cached_fd >= 0)
		close(cached_fd);
	cached_fd = -1;
	free(cached_dir);
	cached_dir = NULL;
}

/* /usr, /var or /boot can be file systems of their own. */
static struct { dev_t dev; int fd; } *disks;
static size_t ndisks;

void fs_will_sync(int fd)
{
	struct stat st;
	if (fstat(fd, &st))
		return;
	for (size_t i = 0; i < ndisks; i++)
		if (disks[i].dev == st.st_dev)
			return;
	disks = xrealloc(disks, ndisks + 1, sizeof *disks);
	disks[ndisks].dev = st.st_dev;
	if ((disks[ndisks].fd = fcntl(fd, F_DUPFD_CLOEXEC, 0)) < 0)
		die("cannot open %s: %s", root_path, strerror(errno));
	ndisks++;
}

void fs_sync(void)
{
	for (size_t i = 0; !opt.no_sync && i < ndisks; i++)
		if (syncfs(disks[i].fd))
			die("cannot write to %s: %s", root_path, strerror(errno));
}

int fs_parent(const char *path, bool create, const char **base)
{
	const char *slash = strrchr(path, '/');
	size_t n = slash ? (size_t)(slash - path) : 0;
	*base = slash ? slash + 1 : path;
	if (cached_fd >= 0 && strlen(cached_dir) == n && !memcmp(cached_dir, path, n))
		return cached_fd;
	char *dir = xstrndup(path, n);
	int fd = fs_dir(dir, create);
	if (fd < 0) {
		int e = errno;
		free(dir);
		errno = e;
		return -1;
	}
	fs_forget();
	fs_will_sync(fd);
	cached_dir = dir;
	return cached_fd = fd;
}

/* A path of an open directory, relative to the root; NULL if that cannot be told. */
static char *dir_path(int fd)
{
	char link[64], out[4096];
	snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
	ssize_t n = readlink(link, out, sizeof out - 1);
	size_t r = strcmp(root_path, "/") ? strlen(root_path) : 0;
	if (n <= 0)
		return NULL;
	out[n] = 0;
	if (strncmp(out, root_path, r) || (out[r] != '/' && out[r]))
		return NULL;
	return xstrdup(out[r] ? out + r + 1 : "");
}

/* Where a path really is, relative to the root: resolves symlinks in its directory part. */
char *fs_real(const char *path)
{
	static map cache;
	const char *base, *slash = strrchr(path, '/');
	if (!slash)
		return xstrdup(path);
	char *dir = xstrndup(path, (size_t)(slash - path));
	char *real = map_get(&cache, dir);
	if (!real) {
		int fd = fs_parent(path, false, &base);
		real = fd >= 0 ? dir_path(fd) : NULL;
		if (!real)
			real = dir;
		map_set(&cache, dir, real);
	}
	return *real ? xasprintf("%s/%s", real, slash + 1) : xstrdup(slash + 1);
}

/* Where a directory is, or would be made, right now. */
char *fs_real_dir(const char *dir)
{
	char *up = xstrdup(dir);
	for (;;) {
		int fd = fs_dir(up, false);
		if (fd >= 0) {
			char *real = dir_path(fd);
			close(fd);
			if (!real)
				die("cannot tell where /%s is", dir);
			const char *rest = dir + strlen(up);
			rest += *rest == '/';
			return !*rest ? real : *real ? xasprintf("%s/%s", real, rest) : xstrdup(rest);
		}
		if ((errno != ENOENT && errno != ENOTDIR) || !*up)
			die("cannot open /%s: %s", up, strerror(errno));
		char *slash = strrchr(up, '/');
		*(slash ? slash : up) = 0;
	}
}

char *read_at(int dir, const char *name, size_t *len)
{
	int fd = openat(dir, name, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		if (errno == ENOENT)
			return NULL;
		die("cannot read %s: %s", name, strerror(errno));
	}
	return read_fd(fd, name, len);
}

char *read_fd(int fd, const char *name, size_t *len)
{
	buf b = { 0 };
	static char tmp[1 << 16];
	ssize_t n;
	while ((n = read(fd, tmp, sizeof tmp)) != 0) {
		if (n < 0 && errno != EINTR)
			die("cannot read %s: %s", name, strerror(errno));
		if (n > 0)
			buf_add(&b, tmp, (size_t)n);
	}
	close(fd);
	buf_add(&b, "", 0);
	if (len)
		*len = b.n;
	return b.p;
}

void write_at(int dir, const char *name, const void *data, size_t len, bool atomic)
{
	char *tmp = atomic ? xasprintf("%s.tmp~", name) : xstrdup(name);
	int fd = openat(dir, tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0)
		die("cannot write %s: %s", name, strerror(errno));
	for (size_t off = 0; off < len;) {
		ssize_t n = write(fd, (const char *)data + off, len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			die("cannot write %s: %s", name, strerror(errno));
		}
		off += (size_t)n;
	}
	if (atomic && !opt.no_sync && fsync(fd))
		die("cannot write %s: %s", name, strerror(errno));
	if (close(fd))
		die("cannot write %s: %s", name, strerror(errno));
	if (atomic) {
		if (renameat(dir, tmp, dir, name))
			die("cannot write %s: %s", name, strerror(errno));
		if (!opt.no_sync)
			fsync(dir);
	}
	free(tmp);
}

void sync_at(int dir, const char *name)
{
	if (opt.no_sync)
		return;
	int fd = openat(dir, name, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0 || fsync(fd))
		die("cannot write %s: %s", name, strerror(errno));
	close(fd);
}

void remove_tree_at(int dir, const char *name)
{
	if (!unlinkat(dir, name, 0) || errno == ENOENT)
		return;
	int fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	if (fd < 0)
		return;
	DIR *d = fdopendir(fd);
	for (struct dirent *e; d && (e = readdir(d));)
		if (strcmp(e->d_name, ".") && strcmp(e->d_name, ".."))
			remove_tree_at(dirfd(d), e->d_name);
	if (d)
		closedir(d);
	unlinkat(dir, name, AT_REMOVEDIR);
}
