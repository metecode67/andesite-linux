/* The installed package database: /var/lib/quarry/installed/<name>/{info,files,install} */
#include "quarry.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

pkg **installed;
size_t ninstalled;
int state_fd = -1;
static map by_name;

static int by_pkg_name(const void *a, const void *b)
{
	return strcmp((*(pkg *const *)a)->name, (*(pkg *const *)b)->name);
}

void db_reload(void)
{
	installed = NULL;
	ninstalled = 0;
	by_name = (map){ 0 };
	int fd = fs_dir(STATE_DIR "/installed", false);
	if (fd < 0) {
		int err = errno;
		struct stat st;
		/* Only a genuinely absent inventory means a new, empty root.
		 * A dangling link to a relocated database is not an empty one. */
		if (err == ENOENT && (state_fd < 0 ||
		    (fstatat(state_fd, "installed", &st, AT_SYMLINK_NOFOLLOW) < 0 && errno == ENOENT)))
			return;
		die("cannot open /" STATE_DIR "/installed: %s", strerror(err));
	}
	DIR *d = fdopendir(fd);
	if (!d)
		die("cannot read /" STATE_DIR "/installed: %s", strerror(errno));
	for (;;) {
		errno = 0;
		struct dirent *e = readdir(d);
		if (!e) {
			if (errno)
				die("cannot read /" STATE_DIR "/installed: %s", strerror(errno));
			break;
		}
		size_t n;
		if (!name_ok(e->d_name))
			continue;
		char *t = read_at(fd, xasprintf("%s/info", e->d_name), &n);
		if (!t)
			continue;
		pkg *p = pkg_parse(t, n, xasprintf("/" STATE_DIR "/installed/%s/info", e->d_name));
		if (strcmp(p->name, e->d_name))
			die("the record of %s in /" STATE_DIR " is damaged", e->d_name);
		p->info = t;
		p->installed = true;
		installed = xrealloc(installed, ninstalled + 1, sizeof *installed);
		installed[ninstalled++] = p;
		map_set(&by_name, p->name, p);
	}
	closedir(d);
	if (ninstalled)
		qsort(installed, ninstalled, sizeof *installed, by_pkg_name);
}

void db_open(bool lock)
{
	state_fd = fs_dir(STATE_DIR, lock);
	if (state_fd < 0 && (lock || errno != ENOENT))
		die("/" STATE_DIR ": %s", strerror(errno));
	if (lock) {
		fs_will_sync(root_fd);
		fs_will_sync(state_fd);
		int fd = openat(state_fd, "lock", O_RDWR | O_CREAT | O_CLOEXEC, 0644);
		if (fd < 0)
			die("cannot lock the package database: %s", strerror(errno));
		if (flock(fd, LOCK_EX | LOCK_NB)) {
			if (errno != EWOULDBLOCK)
				die("cannot lock the package database: %s", strerror(errno));
			note("another quarry is running; waiting for it");
			while (flock(fd, LOCK_EX))
				if (errno != EINTR)
					die("cannot lock the package database: %s", strerror(errno));
		}
	}
	db_reload();
	if (lock)
		transaction_recover();
	else if (state_fd >= 0 && !faccessat(state_fd, "journal/plan", F_OK, 0))
		warn("an earlier operation was interrupted; run any changing command as root to finish it");
}

pkg *db_find(const char *name)
{
	return map_get(&by_name, name);
}

manifest *db_files(pkg *p)
{
	if (!p->files) {
		char *t = read_at(state_fd, xasprintf("installed/%s/files", p->name), NULL);
		if (!t)
			die("the file list of %s is missing from /" STATE_DIR, p->name);
		p->files = manifest_parse(t, p->name);
	}
	return p->files;
}

void db_set_reason(pkg *p, bool explicit_)
{
	if (p->explicit_ == explicit_)
		return;
	buf b = { 0 };
	for (char *s = p->info, *nl; *s; s = nl + 1) {
		if (!(nl = strchr(s, '\n')))
			break;
		if (!starts(s, "reason = "))
			buf_add(&b, s, (size_t)(nl - s) + 1);
	}
	buf_printf(&b, "reason = %s\n", explicit_ ? "explicit" : "dependency");
	write_at(state_fd, xasprintf("installed/%s/info", p->name), b.p, b.n, true);
	p->explicit_ = explicit_;
	p->info = b.p;
}
