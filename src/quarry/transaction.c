/* Carrying out a plan so that a crash at any point can be repaired.
 *
 * For each package: (1) its new record goes to journal/, (2) all files are
 * written under temporary names next to their destinations, (3) journal/plan
 * says what becomes of each file; writing it is the point of no return,
 * (4) files are renamed into place, files of the old version removed, and the
 * record moves to installed/. Before (3) recovery throws the work away; after
 * it, recovery repeats step 4. Install scripts run at the end from a list in
 * `pending`, and triggers after them from the directories in `changed`, so they
 * too survive an interruption. */
#include "quarry.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef RENAME_EXCHANGE
#define RENAME_EXCHANGE 2
#endif

#ifdef QUARRY_TEST
void crash_point(const char *name)
{
	const char *at = getenv("QUARRY_CRASH");
	if (at && !strcmp(at, name))
		_exit(99);
}
#endif

static volatile sig_atomic_t interrupted;

static void on_signal(int sig)
{
	(void)sig;
	interrupted = 1;
}

/* --- scripts --- */

/* Run a program inside the root. False if it could not run or failed. */
static bool run_in_root(char *const *argv, const char *name, const char *what)
{
	bool chrooted = strcmp(root_path, "/") != 0;
	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0)
		die("fork: %s", strerror(errno));
	if (!pid) {
		signal(SIGINT, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		if (fchdir(root_fd))
			_exit(126);
		if (chrooted) {
			/* A private view with /proc and /dev, gone when the program ends. */
			if (!unshare(CLONE_NEWNS) && !mount(NULL, "/", NULL, MS_REC | MS_PRIVATE, NULL)) {
				if (mount("proc", "proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL)) {}
				if (mount("/dev", "dev", NULL, MS_BIND | MS_REC, NULL)) {}
			}
			if (chroot(".") || chdir("/")) {
				fprintf(stderr, "chroot: %s\n", strerror(errno));
				_exit(126);
			}
		}
		int null = open("/dev/null", O_RDONLY);
		if (null >= 0)
			dup2(null, 0);
		if (opt.porcelain) /* only progress belongs on standard output */
			dup2(2, 1);
		umask(022);
		char *env[] = { "PATH=/usr/bin:/bin", "HOME=/root", "LC_ALL=C", "TERM=dumb",
				chrooted ? "QUARRY_OFFLINE=1" : NULL, NULL };
		execve(argv[0], argv, env);
		fprintf(stderr, "cannot run %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0 && errno == EINTR)
		;
	if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
		return true;
	warn("%s: %s failed (%s %d)", name, what, WIFEXITED(st) ? "status" : "signal",
	     WIFEXITED(st) ? WEXITSTATUS(st) : WTERMSIG(st));
	return false;
}

static bool can_run(const char *name, const char *what)
{
	if (strcmp(root_path, "/") && geteuid() != 0) {
		warn("%s: skipping %s (needs root to change into %s)", name, what, root_path);
		return false;
	}
	return true;
}

static bool run_script(const char *name, const char *script, const char *fn, const char *arg)
{
	if (opt.no_scripts || !strstr(script, fn))
		return true;
	if (!can_run(name, "its install script"))
		return true;
	int sh = fs_open("bin/sh", O_PATH, 0);
	if (sh < 0) {
		warn("%s: skipping %s, there is no /bin/sh", name, fn);
		return true;
	}
	close(sh);
	char *cmd = xasprintf("%s\nif command -v %s >/dev/null 2>&1; then %s \"$@\"; fi\n", script, fn, fn);
	char *argv[] = { "/bin/sh", "-c", cmd, (char *)name, (char *)(arg ? arg : ""), NULL };
	bool ok = run_in_root(argv, name, fn);
	free(cmd);
	return ok;
}

/* --- triggers ---
 * /usr/lib/quarry/triggers/<name> of any package:
 *   path = usr/share/glib-2.0/schemas/     (one or more)
 *   run = /usr/bin/glib-compile-schemas /usr/share/glib-2.0/schemas
 * runs once after an operation that changed files below a path, or the trigger itself. */

#define TRIGGERS "usr/lib/quarry/triggers"

/* Append the directories of the files that differ between two versions (either may be NULL). */
static void note_changes(const manifest *old, const manifest *new)
{
	buf b = { 0 };
	const char *last = "";
	size_t lastlen = 0;
	for (int pass = 0; pass < 2; pass++) {
		const manifest *m = pass ? old : new, *o = pass ? new : old;
		for (size_t i = 0; m && i < m->n; i++) {
			const entry *e = &m->e[i], *x = o ? map_get(&o->index, e->path) : NULL;
			const char *slash = strrchr(e->path, '/');
			if (e->type == 'd' || !slash)
				continue;
			if (x && (pass || (x->type == e->type && x->mode == e->mode && !strcmp(x->sha256, e->sha256) &&
					   !strcmp(x->target ? x->target : "", e->target ? e->target : ""))))
				continue;
			size_t n = (size_t)(slash - e->path);
			if (n == strlen(TRIGGERS) && !strncmp(e->path, TRIGGERS, n))
				buf_printf(&b, "%s\n", e->path);
			else if (n != lastlen || memcmp(last, e->path, n))
				buf_printf(&b, "%.*s/\n", (int)n, e->path);
			last = e->path;
			lastlen = n;
		}
	}
	if (!b.n)
		return;
	int fd = openat(state_fd, "changed", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0 || write(fd, b.p, b.n) != (ssize_t)b.n || close(fd))
		die("cannot write /" STATE_DIR "/changed: %s", strerror(errno));
	free(b.p);
}

static int by_text(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static int run_trigger(int dir, const char *name, const list *changed)
{
	char *text = read_at(dir, name, NULL), *argv[64], *run = NULL;
	char *self = xasprintf(TRIGGERS "/%s", name);
	bool due = list_has(changed, self);
	for (char *line = text, *next; line && *line; line = next) {
		next = line + strcspn(line, "\n");
		if (*next)
			*next++ = 0;
		char *v = strstr(line, " = ");
		if (*line == '#' || !v)
			continue;
		*v = 0;
		v += 3;
		while (*v == '/' && !strcmp(line, "path"))
			v++;
		if (!strcmp(line, "run"))
			run = v;
		else if (!strcmp(line, "path"))
			for (size_t i = 0; *v && !due && i < changed->n; i++)
				due = starts(changed->v[i], v);
	}
	if (!due)
		return 0;
	int n = 0;
	for (char *w = run ? strtok(run, " \t") : NULL; w && n < 63; w = strtok(NULL, " \t"))
		argv[n++] = w;
	argv[n] = NULL;
	if (!n || *argv[0] != '/') {
		warn("trigger %s: 'run' must name a program with its full path", name);
		return 1;
	}
	int fd = fs_open(argv[0] + 1, O_PATH, 0);
	if (fd < 0) {
		warn("trigger %s: there is no %s", name, argv[0]);
		return 1;
	}
	close(fd);
	note("updating %s", name);
	return !run_in_root(argv, name, "trigger");
}

static int triggers_run(void)
{
	char *text = read_at(state_fd, "changed", NULL);
	list changed = { 0 }, names = { 0 };
	int failed = 0, fd = -1;
	map seen = { 0 };
	for (char *l = text; l && *l; l += strcspn(l, "\n") + 1) {
		char *line = xstrndup(l, strcspn(l, "\n"));
		if (!map_get(&seen, line)) {
			map_set(&seen, line, line);
			list_add(&changed, line);
		}
		if (!l[strcspn(l, "\n")])
			break;
	}
	if (changed.n && !opt.no_scripts)
		fd = fs_dir(TRIGGERS, false);
	DIR *d = fd < 0 ? NULL : fdopendir(fd);
	for (struct dirent *e; d && (e = readdir(d));)
		if (*e->d_name != '.' && !ends(e->d_name, ".new"))
			list_add(&names, e->d_name);
	if (names.n && can_run("triggers", "them")) {
		qsort(names.v, names.n, sizeof *names.v, by_text);
		for (size_t i = 0; i < names.n; i++) {
			failed += run_trigger(fd, names.v[i], &changed);
			crash_point("trigger");
			if (interrupted)
				break;
		}
	}
	if (d)
		closedir(d);
	if (!interrupted)
		unlinkat(state_fd, "changed", 0);
	return failed;
}

/* `pending` has lines "name function argument". */
static void pending_add(const char *name, const char *fn, const char *arg)
{
	size_t n = 0;
	char *old = read_at(state_fd, "pending", &n), *line = xasprintf("%s %s %s\n", name, fn, arg);
	size_t line_len = strlen(line);
	for (char *s = old; s && *s;) {
		char *nl = strchr(s, '\n');
		if (!nl)
			break;
		size_t len = (size_t)(nl - s) + 1;
		if (len == line_len && !memcmp(s, line, len))
			return;
		s = nl + 1;
	}
	buf b = { 0 };
	buf_add(&b, old, n);
	buf_add(&b, line, strlen(line));
	write_at(state_fd, "pending", b.p, b.n, true);
}

static int pending_run(void)
{
	char *t = read_at(state_fd, "pending", NULL);
	int failed = 0;
	for (char *line = t, *next; line && *line; line = next) {
		if (!(next = strchr(line, '\n')))
			break;
		*next++ = 0;
		char *fn = strchr(line, ' '), *arg = fn ? strchr(fn + 1, ' ') : NULL;
		if (!arg)
			continue;
		*fn++ = 0;
		*arg++ = 0;
		if (!name_ok(line))
			continue;
		char *script = read_at(state_fd, xasprintf("installed/%s/install", line), NULL);
		bool ok = true;
		if (script && strstr(script, fn)) {
			note("configuring %s", line);
			ok = run_script(line, script, fn, arg);
			failed += !ok;
		}
		crash_point("script");
		if (interrupted) { /* the signal ended the script too: it and the others are for the next run */
			buf left = { 0 };
			if (!ok)
				buf_printf(&left, "%s %s %s\n", line, fn, arg);
			buf_add(&left, next, strlen(next));
			write_at(state_fd, "pending", left.p, left.n, true);
			return failed;
		}
	}
	unlinkat(state_fd, "pending", 0);
	return failed + triggers_run();
}

/* --- who owns a path ---
 * One package, except for directories and for what packages made from another distribution's have
 * in common with Andesite's own: there the file of Andesite's package is the one that counts. The
 * foreign package does not get it in place, and loses it when Andesite's package comes later. */

struct owner {
	pkg *p;          /* the package that had the path when the transaction began; Andesite's own if there are two */
	unsigned n;      /* installed packages that have it now */
	unsigned native; /* those of them that are not foreign */
};
static map owners; /* path -> struct owner */
static bool owners_ready;

static void owners_add(pkg *p, bool first)
{
	manifest *m = db_files(p);
	struct owner *fresh = xcalloc(m->n, sizeof *fresh);
	for (size_t i = 0; i < m->n; i++) {
		struct owner *o = map_get(&owners, m->e[i].path);
		if (!o)
			map_set(&owners, m->e[i].path, o = &fresh[i]);
		if (first && (!o->p || (m->e[i].type != 'd' && (!p->foreign || o->p->foreign))))
			o->p = p;
		o->n++;
		o->native += !p->foreign;
	}
}

static void owners_drop(pkg *p)
{
	manifest *m = db_files(p);
	for (size_t i = 0; owners_ready && i < m->n; i++) {
		struct owner *o = map_get(&owners, m->e[i].path);
		o->n--;
		o->native -= !p->foreign;
	}
}

static void owners_load(void)
{
	if (owners_ready)
		return;
	owners_ready = true;
	for (size_t i = 0; i < ninstalled; i++)
		owners_add(installed[i], true);
}

static pkg *owner_before(const char *path)
{
	struct owner *o = map_get(&owners, path);
	return o ? o->p : NULL;
}

bool native_has(const char *path)
{
	owners_load();
	struct owner *o = map_get(&owners, path);
	return o && o->native;
}

/* mine: the manifest of an installed package that does not count, or NULL. */
static bool owned_by_other(const manifest *mine, const char *path)
{
	owners_load();
	struct owner *o = map_get(&owners, path);
	return o && o->n > (mine && map_get(&mine->index, path) ? 1 : 0);
}

/* --- files that move from one package to another ---
 * The old owner may be upgraded first. It leaves such a file in place, so that it is never
 * missing. /var/lib/quarry/moving lists them for as long as no package has them. */

static map moving; /* where it is -> "c " (a configuration file of the old owner) or "f ", and its path in the new package */

static void moving_load(void)
{
	char *line = read_at(state_fd, "moving", NULL);
	for (char *next; line && (next = strchr(line, '\n')); line = next) {
		*next++ = 0;
		if (strlen(line) > 2 && path_ok(line + 2))
			map_set(&moving, fs_real(line + 2), line);
	}
}

static void moving_save(void)
{
	buf b = { 0 };
	for (size_t i = 0; i < moving.cap; i++)
		if (moving.e[i].key)
			buf_printf(&b, "%s\n", (char *)moving.e[i].val);
	if (b.n)
		write_at(state_fd, "moving", b.p, b.n, true);
}

static void moving_done(void)
{
	map left = { 0 };
	for (size_t i = 0; i < moving.cap; i++)
		if (moving.e[i].key && !owned_by_other(NULL, (char *)moving.e[i].val + 2) && !owned_by_other(NULL, moving.e[i].key))
			map_set(&left, moving.e[i].key, moving.e[i].val);
	if (!moving.n || left.n == moving.n)
		return;
	moving = left;
	if (left.n)
		moving_save();
	else
		unlinkat(state_fd, "moving", 0);
}

static bool hash_at(int dir, const char *base, char hex[65])
{
	int fd = openat(dir, base, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
	bool ok = fd >= 0 && !sha256_fd(fd, hex, NULL);
	if (fd >= 0)
		close(fd);
	return ok;
}

/* --- checks before anything is touched --- */

static size_t check_files(plan *t)
{
	map incoming = { 0 }, leaving = { 0 };
	size_t bad = 0;
	owners_load();
	for (size_t i = 0; i < t->ndel; i++)
		map_set(&leaving, t->del[i]->name, t->del[i]);
	for (size_t i = 0; i < t->nadd; i++)
		map_set(&leaving, t->add[i]->name, t->add[i]);
	for (size_t i = 0; i < t->nadd && bad < 20; i++) {
		pkg *p = t->add[i];
		for (size_t j = 0; j < p->files->n && bad < 20; j++) {
			entry *e = &p->files->e[j];
			char *real = fs_real(e->path);
			pkg *other = map_get(&incoming, real);
			struct stat st;
			const char *base;
			if (other && other != p) {
				entry *o = map_get(&other->files->index, e->path);
				if (e->type != 'd' && o && o->type != 'd' && other->foreign != p->foreign) {
					if (!p->foreign)
						map_set(&incoming, real, p);
				} else if (e->type != 'd' || (o && o->type != 'd')) {
					fprintf(stderr, "  /%s is in both %s and %s\n", e->path, other->name, p->name);
					bad++;
				}
				continue;
			}
			map_set(&incoming, real, p);
			int dir = fs_parent(e->path, false, &base);
			if (dir < 0 && errno == ENOENT)
				continue;
			if (dir < 0) {
				fprintf(stderr, "  /%s (%s): %s\n", e->path, p->name, strerror(errno));
				bad++;
				continue;
			}
			if (fstatat(dir, base, &st, AT_SYMLINK_NOFOLLOW))
				continue; /* nothing there */
			pkg *own = owner_before(real);
			if (e->type == 'd') {
				int fd = fs_open(e->path, O_PATH | O_DIRECTORY, 0);
				if (fd >= 0)
					close(fd);
				else {
					fprintf(stderr, "  /%s exists and is not a directory (%s wants one)\n", e->path, p->name);
					bad++;
				}
				continue;
			}
			if (S_ISDIR(st.st_mode)) {
				fprintf(stderr, "  /%s is a directory (%s has a file there)\n", e->path, p->name);
				bad++;
				continue;
			}
			if (own && own->foreign != p->foreign)
				continue;
			if (own) {
				/* Fine if its owner is replaced, removed, or no longer has the file. */
				pkg *next = map_get(&leaving, own->name);
				if (next && (next->installed || next == p || !map_get(&next->files->index, e->path))) {
					if (next != p)
						map_set(&moving, real, xasprintf("%c %s", list_has(&own->conffile, real) ? 'c' : 'f', e->path));
					continue;
				}
				if (!strcmp(own->name, p->name))
					continue;
				fprintf(stderr, "  /%s belongs to %s (%s has it too)\n", e->path, own->name, p->name);
				bad++;
				continue;
			}
			if (opt.overwrite || list_has(&p->conffile, e->path) || map_get(&moving, real))
				continue;
			char hex[65];
			if (e->type == 'f' && S_ISREG(st.st_mode) && (uint64_t)st.st_size == e->size &&
			    hash_at(dir, base, hex) && !strcmp(hex, e->sha256))
				continue; /* identical: adopt it */
			fprintf(stderr, "  /%s exists but belongs to no package (%s wants to install it)\n", e->path, p->name);
			bad++;
		}
	}
	return bad;
}

/* --- one package --- */

/* R: rename into place. N: rename to <name>.new. S: discard the new file. -: directory.
 * B: rename into place, but keep the present file as <name>.saved. */
static char *decide(pkg *p, pkg *old)
{
	manifest *om = old ? db_files(old) : NULL;
	char *ops = xcalloc(p->files->n + 1, 1);
	for (size_t i = 0; i < p->files->n; i++) {
		entry *e = &p->files->e[i];
		ops[i] = e->type == 'd' ? '-' : 'R';
		if (e->type != 'd' && p->foreign && (native_has(e->path) || native_has(fs_real(e->path))))
			ops[i] = 'S';
		if (e->type != 'f' || ops[i] == 'S')
			continue;
		/* The file may be moving here from another package. */
		pkg *from = om && map_get(&om->index, e->path) ? old : owner_before(e->path);
		entry *o = from ? map_get(&db_files(from)->index, e->path) : NULL;
		const char *moved = from || !moving.n ? NULL : map_get(&moving, fs_real(e->path));
		bool conf = list_has(&p->conffile, e->path);
		if (!conf && !(o && list_has(&from->conffile, e->path)) && !(moved && *moved == 'c'))
			continue;
		const char *base;
		int dir = fs_parent(e->path, false, &base);
		struct stat st;
		bool same = o && o->type == 'f' && !strcmp(o->sha256, e->sha256);
		if (dir < 0 || fstatat(dir, base, &st, AT_SYMLINK_NOFOLLOW)) {
			if (o && conf)
				ops[i] = same ? 'S' : 'N'; /* the administrator deleted it: respect that */
			continue;
		}
		char hex[65];
		char keep = !conf ? 'B' : same ? 'S' : 'N';
		if (!S_ISREG(st.st_mode) || !hash_at(dir, base, hex)) {
			ops[i] = keep;
			continue;
		}
		if (!strcmp(hex, e->sha256))
			ops[i] = conf ? 'S' : 'R';
		else if (o && o->type == 'f' && !strcmp(hex, o->sha256))
			ops[i] = 'R';
		else
			ops[i] = keep;
		if (ops[i] == 'S' && !o)
			ops[i] = 'R'; /* adopt identical file with our mode */
	}
	return ops;
}

/* Remove what the old manifest has and the new one (if any) does not. */
static void remove_old_files(manifest *old, manifest *new, const list *conf)
{
	map landed = { 0 }; /* where files of the new version really are, if a link leads there */
	for (size_t k = 0; new && k < new->n; k++) {
		char *real = new->e[k].type == 'd' ? NULL : fs_real(new->e[k].path);
		if (real && strcmp(real, new->e[k].path))
			map_set(&landed, real, real);
		else
			free(real);
	}
	for (size_t k = old->n; k-- > 0;) { /* backwards: contents before directories */
		entry *e = &old->e[k];
		const char *base;
		if (new && map_get(&new->index, e->path))
			continue;
		if (owned_by_other(old, e->path))
			continue;
		int dir = fs_parent(e->path, false, &base);
		if (dir < 0)
			continue;
		if (e->type == 'd') {
			if (*base)
				unlinkat(dir, base, AT_REMOVEDIR); /* fails when not empty, as it should */
			continue;
		}
		char hex[65];
		struct stat st;
		if (fstatat(dir, base, &st, AT_SYMLINK_NOFOLLOW))
			continue;
		if (S_ISDIR(st.st_mode)) {
			warn("/%s has become a directory; left alone", e->path);
			continue;
		}
		/* Reached through a link: the real file may be another package's, or one just installed. */
		char *real = fs_real(e->path);
		if (map_get(&landed, real) || map_get(&moving, real))
			continue;
		if (strcmp(real, e->path) && ((new && map_get(&new->index, real)) || owned_by_other(NULL, real)))
			continue;
		if (e->type == 'f' && list_has(conf, e->path) && hash_at(dir, base, hex) && strcmp(hex, e->sha256)) {
			char *saved = xasprintf("%s.saved", base);
			if (!renameat(dir, base, dir, saved))
				note("/%s was changed; kept as /%s.saved", e->path, e->path);
			continue;
		}
		if (unlinkat(dir, base, 0) && errno != ENOENT)
			warn("cannot remove /%s: %s", e->path, strerror(errno));
	}
}

/* Undo directory creation and mode changes made while staging before journal/plan. */
static void restore_staged_dirs(void)
{
	char *text = read_at(state_fd, "journal/dirs", NULL);
	if (!text)
		return;
	list lines = { 0 };
	for (char *s = text; *s;) {
		char *nl = strchr(s, '\n');
		if (!nl)
			break;
		list_add(&lines, xstrndup(s, (size_t)(nl - s)));
		s = nl + 1;
	}
	for (size_t i = lines.n; i-- > 0;) {
		char *line = lines.v[i], *path = strchr(line, '\t'), *mode_text = path ? strchr(path + 1, '\t') : NULL;
		if (!path || !mode_text)
			continue;
		*path++ = 0;
		*mode_text++ = 0;
		mode_t mode = (mode_t)strtoul(mode_text, NULL, 8);
		if (!strcmp(line, "M")) {
			int fd = fs_open(path, O_RDONLY | O_DIRECTORY, 0);
			if (fd >= 0) {
				if (fchmod(fd, mode))
					warn("cannot restore the mode of /%s: %s", path, strerror(errno));
				close(fd);
			}
		} else if (!strcmp(line, "C")) {
			const char *base;
			int dir = fs_parent(path, false, &base);
			if (dir >= 0)
				unlinkat(dir, base, AT_REMOVEDIR);
		}
	}
}

static void load_stage_prefix(void)
{
	size_t len;
	char *p = read_at(state_fd, "journal/stage", &len);
	stage_prefix_reset();
	if (p) {
		if (strlen(p) != len)
			die("bad staging prefix in /" STATE_DIR "/journal");
		stage_prefix_set(p);
		free(p);
	}
}

/* While there is no journal/plan: take back what was staged. */
static void undo_staging(void)
{
	char *files = faccessat(state_fd, "journal/info", F_OK, 0) ? NULL : read_at(state_fd, "journal/files", NULL);
	if (files) {
		load_stage_prefix();
		manifest *m = manifest_parse(files, "journal");
		const char *base;
		for (size_t i = 0; i < m->n; i++) {
			int dir = m->e[i].type == 'd' ? -1 : fs_parent(m->e[i].path, false, &base);
			if (dir >= 0)
				unlinkat(dir, stage_name(i), 0);
		}
		restore_staged_dirs();
	}
	remove_tree_at(state_fd, "journal");
}

/* A full disk, a damaged package: free the space now, and complete the packages before this one. */
static void staging_failed(void)
{
	undo_staging();
	pending_run();
}

/* A record needs no more of its time as a journal; the plan goes last. */
static void record_done(const char *rec)
{
	static const char *const names[] = { "dirs", "stage", "plan" };
	for (size_t i = 0; i < sizeof names / sizeof *names; i++)
		unlinkat(state_fd, xasprintf("%s/%s", rec, names[i]), 0);
}

/* Step 4. Repeatable: also used for recovery. */
static void commit(const char *name)
{
	size_t len;
	const char *base;
	char *ops = read_at(state_fd, "journal/plan", &len);
	manifest *m = manifest_parse(read_at(state_fd, "journal/files", NULL), name);
	if (len != m->n)
		die("the journal in /" STATE_DIR "/journal is damaged");
	load_stage_prefix();
	pkg *old = db_find(name);
	note_changes(old ? db_files(old) : NULL, m);
	for (size_t i = 0; i < m->n; i++) {
		entry *e = &m->e[i];
		if (ops[i] == '-')
			continue;
		int dir = fs_parent(e->path, true, &base), r = 0;
		if (dir < 0)
			die("cannot open the directory of /%s: %s", e->path, strerror(errno));
		const char *tmp = stage_name(i);
		if (ops[i] == 'S')
			r = unlinkat(dir, tmp, 0);
		else if (ops[i] == 'N') {
			if (!(r = renameat(dir, tmp, dir, xasprintf("%s.new", base))))
				note("/%s was changed here; the new version is /%s.new", e->path, e->path);
		} else {
			/* Without the new file this has been done already: base is no longer the old one. */
			if (ops[i] == 'B' && !faccessat(dir, tmp, F_OK, AT_SYMLINK_NOFOLLOW) &&
			    !renameat(dir, base, dir, xasprintf("%s.saved", base)))
				note("/%s was changed; kept as /%s.saved", e->path, e->path);
			r = renameat(dir, tmp, dir, base);
			/* rename() does nothing when both are links to one file already */
			if (!r)
				unlinkat(dir, tmp, 0);
		}
		if (r && errno != ENOENT)
			die("cannot install /%s: %s", e->path, strerror(errno));
		if (i == m->n / 2)
			crash_point("renaming");
	}
	crash_point("renamed");
	if (old)
		remove_old_files(db_files(old), m, &old->conffile);
	if (!faccessat(state_fd, "journal/install", F_OK, 0))
		pending_add(name, old ? "post_upgrade" : "post_install", old ? old->version : "");
	fs_sync();
	crash_point("removed");
	if (mkdirat(state_fd, "installed", 0755) && errno != EEXIST)
		die("/" STATE_DIR ": %s", strerror(errno));
	char *rec = xasprintf("installed/%s", name);
	if (old) {
		if (syscall(SYS_renameat2, state_fd, "journal", state_fd, rec, RENAME_EXCHANGE)) {
			/* File systems without exchange: a short window without a record. */
			remove_tree_at(state_fd, "replaced");
			if (renameat(state_fd, rec, state_fd, "replaced") || renameat(state_fd, "journal", state_fd, rec))
				die("cannot record %s: %s", name, strerror(errno));
			remove_tree_at(state_fd, "replaced");
		}
	} else {
		remove_tree_at(state_fd, rec); /* debris without an info file */
		if (renameat(state_fd, "journal", state_fd, rec))
			die("cannot record %s: %s", name, strerror(errno));
	}
	crash_point("recorded");
	remove_tree_at(state_fd, "journal"); /* while the plan is there, this is known to be the old record */
	record_done(rec);
}

static void replace_installed(pkg *p)
{
	/* Keep the in-memory view current for the ownership checks that follow. */
	pkg *n = xcalloc(1, sizeof *n);
	*n = *p;
	n->installed = true;
	for (size_t i = 0; i < ninstalled; i++)
		if (!strcmp(installed[i]->name, p->name)) {
			owners_drop(installed[i]);
			installed[i] = n;
			owners_add(n, false);
			return;
		}
	installed = xrealloc(installed, ninstalled + 1, sizeof *installed);
	installed[ninstalled++] = n;
	owners_add(n, false);
}

static void install_one(pkg *p)
{
	pkg *old = db_find(p->name);
	if (p->foreign)
		foreign_check_links(p);
	remove_tree_at(state_fd, "journal");
	if (mkdirat(state_fd, "journal", 0755))
		die("/" STATE_DIR "/journal: %s", strerror(errno));
	int j = openat(state_fd, "journal", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (j < 0)
		die("/" STATE_DIR "/journal: %s", strerror(errno));
	on_die = staging_failed;
	write_at(j, "files", p->files_text, strlen(p->files_text), false);
	if (p->install)
		write_at(j, "install", p->install, strlen(p->install), false);
	char *info = xasprintf("%s%sreason = %s\n", p->info, p->foreign ? "foreign = yes\n" : "", p->explicit_ ? "explicit" : "dependency");
	/* Recovery treats a journal with info but no stage as legacy. Publish
	 * the durable stage marker first so new journals never look legacy. */
	stage_prefix_new();
	write_at(j, "stage", stage_prefix_get(), strlen(stage_prefix_get()), false);
	buf dirs = archive_dirs(p);
	if (dirs.n) {
		write_at(j, "dirs", dirs.p, dirs.n, false);
		sync_at(j, "dirs");
	}
	free(dirs.p);
	/* Recovery needs these to find what is staged. The last write syncs their names too. */
	sync_at(j, "files");
	sync_at(j, "stage");
	write_at(j, "info", info, strlen(info), true);
	crash_point("journal-info");
	crash_point("journal");
	archive_stage(p);
	crash_point("staged");
	char *ops = decide(p, old);
	fs_sync();
	write_at(j, "plan", ops, p->files->n, true);
	on_die = NULL;
	crash_point("planned");
	close(j);
	commit(p->name);
	replace_installed(p);
}

static void remove_one(pkg *p)
{
	char *script = read_at(state_fd, xasprintf("installed/%s/install", p->name), NULL);
	if (script)
		run_script(p->name, script, "pre_remove", p->version);
	note_changes(db_files(p), NULL);
	remove_old_files(db_files(p), NULL, &p->conffile);
	crash_point("removing");
	/* The info file goes first: without it the package does not exist. */
	unlinkat(state_fd, xasprintf("installed/%s/info", p->name), 0);
	remove_tree_at(state_fd, xasprintf("installed/%s", p->name));
	for (size_t i = 0; i < ninstalled; i++)
		if (installed[i] == p || !strcmp(installed[i]->name, p->name)) {
			owners_drop(installed[i]);
			memmove(installed + i, installed + i + 1, (ninstalled - i - 1) * sizeof *installed);
			ninstalled--;
			break;
		}
	if (script)
		run_script(p->name, script, "post_remove", p->version);
}

/* --- removals that must not be forgotten ---
 * A package that lost some of its files, or whose successor is there, has to go even if quarry stops.
 * `removing` has lines "name", or "name successor version". */

list removed_late;

static void removing_save(const plan *t)
{
	size_t n = 0;
	buf b = { 0 };
	char *old = read_at(state_fd, "removing", &n);
	buf_add(&b, old, n);
	for (size_t i = 0; i < t->ndel; i++) {
		pkg *p = t->del[i], *by = p->successor;
		buf_printf(&b, "%s%s%s%s%s\n", p->name, by ? " " : "", by ? by->name : "", by ? " " : "", by ? by->version : "");
	}
	if (t->ndel)
		write_at(state_fd, "removing", b.p, b.n, true);
}

static pkg *find_installed(const char *name)
{
	for (size_t i = 0; i < ninstalled; i++)
		if (!strcmp(installed[i]->name, name))
			return installed[i];
	return NULL;
}

static bool still_needed(const pkg *p)
{
	for (size_t i = 0; i < ninstalled; i++)
		for (size_t j = 0; j < installed[i]->depend.n; j++) {
			dep d;
			bool other = installed[i] == p;
			if (!dep_parse(installed[i]->depend.v[j], &d) || !pkg_satisfies(p, &d))
				continue;
			for (size_t k = 0; k < ninstalled && !other; k++)
				other = installed[k] != p && pkg_satisfies(installed[k], &d);
			if (!other)
				return true;
		}
	return false;
}

static void removing_finish(void)
{
	char *line = read_at(state_fd, "removing", NULL);
	buf left = { 0 };
	if (!line)
		return;
	for (char *next; (next = strchr(line, '\n')); line = next) {
		*next++ = 0;
		char *by = strchr(line, ' '), *version = by ? strchr(by + 1, ' ') : NULL;
		if (by)
			*by++ = 0;
		if (version)
			*version++ = 0;
		pkg *p = find_installed(line), *s = version ? find_installed(by) : NULL;
		if (!p || (version ? !s || vercmp(s->version, version) < 0 : interrupted))
			continue; /* gone, or its turn did not come */
		if (version && still_needed(p)) { /* by one that was not upgraded yet */
			buf_printf(&left, "%s %s %s\n", line, by, version);
			continue;
		}
		note("finishing the removal of %s %s", p->name, p->version);
		list_add(&removed_late, p->name);
		remove_one(p);
	}
	if (left.n)
		write_at(state_fd, "removing", left.p, left.n, true);
	else
		unlinkat(state_fd, "removing", 0);
}

void transaction_recover(void)
{
	size_t n;
	moving_load();
	if (!faccessat(state_fd, "journal", F_OK, 0)) {
		char *info = read_at(state_fd, "journal/info", &n);
		char *files = info ? read_at(state_fd, "journal/files", NULL) : NULL;
		pkg *p = files ? pkg_parse(info, n, "journal") : NULL;
		if (p && !faccessat(state_fd, "journal/plan", F_OK, 0)) {
			note("finishing the interrupted installation of %s %s", p->name, p->version);
			commit(p->name);
		} else if (p && !faccessat(state_fd, xasprintf("installed/%s/plan", p->name), F_OK, 0))
			remove_tree_at(state_fd, "journal"); /* the old record, which the new one has replaced */
		else
			undo_staging();
		fs_forget();
		db_reload();
		owners = (map){ 0 };
		owners_ready = false;
	}
	if (!faccessat(state_fd, "replaced", F_OK, 0))
		remove_tree_at(state_fd, "replaced");
	/* The record moved but its plan file was not yet deleted. */
	for (size_t i = 0; i < ninstalled; i++)
		if (!faccessat(state_fd, xasprintf("installed/%s/plan", installed[i]->name), F_OK, 0))
			record_done(xasprintf("installed/%s", installed[i]->name));
	removing_finish();
	if (removed_late.n) {
		db_reload();
		owners = (map){ 0 };
		owners_ready = false;
	}
	if (!faccessat(state_fd, "pending", F_OK, 0) || !faccessat(state_fd, "changed", F_OK, 0)) {
		note("running the install scripts of an interrupted operation");
		pending_run();
	}
	moving_done();
}

/* --- the whole plan --- */

static void show(const char *title, buf *b, size_t n)
{
	if (n)
		printf("%s (%zu):%s\n", title, n, b->p);
}

static bool confirm(void)
{
	char line[16];
	if (opt.yes)
		return true;
	printf("Proceed? [Y/n] ");
	fflush(stdout);
	if (!fgets(line, sizeof line, stdin)) {
		printf("\n");
		return false;
	}
	return line[0] == '\n' || line[0] == 'y' || line[0] == 'Y';
}

static void promote_requested(const plan *t)
{
	for (size_t i = 0; i < t->promote.n; i++) {
		const char *name = t->promote.v[i];
		db_set_reason(db_find(name), true);
		note("marked %s as explicitly installed", name);
	}
}

int transaction_run(plan *t)
{
	buf add = { 0 }, up = { 0 }, re = { 0 }, del = { 0 };
	size_t nadd = 0, nup = 0, nre = 0;
	uint64_t download = 0, new_size = 0, old_size = 0;
	double grown = 0, room = 0; /* old and new files of only one package are there at the same time */
	for (size_t i = 0; opt.dry_run && i < t->promote.n; i++) {
		pkg *p = db_find(t->promote.v[i]);
		if (opt.porcelain)
			printf("explicit\t%s\t%s\t%s\n", p->name, p->version, p->version);
		else
			note("mark %s as explicitly installed", p->name);
	}
	if (!t->nadd && !t->ndel) {
		if (!t->promote.n || opt.download_only)
			note("nothing to do");
		else if (!opt.dry_run)
			promote_requested(t);
		return 0;
	}
	for (size_t i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i], *old = db_find(p->name);
		int c = old ? vercmp(p->version, old->version) : 0;
		if (opt.dry_run && opt.porcelain) {
			const char *action = !old ? "install" : c > 0 ? "upgrade" : c < 0 ? "downgrade" : "reinstall";
			printf("%s\t%s\t%s\t%s\n", action, p->name, old ? old->version : "-", p->version);
		}
		if (!old)
			buf_printf(&add, "%s%s-%s", nadd++ % 4 ? "  " : "\n  ", p->name, p->version);
		else if (c)
			buf_printf(&up, "\n  %s %s -> %s%s", p->name, old->version, p->version, c < 0 ? " (downgrade)" : ""), nup++;
		else
			buf_printf(&re, "%s%s-%s", nre++ % 4 ? "  " : "\n  ", p->name, p->version);
		download += p->repo && !starts(p->repo->url, "file://") ? p->csize : 0;
		new_size += p->size;
		old_size += old ? old->size : 0;
		if (grown + (double)p->size > room)
			room = grown + (double)p->size;
		grown += (double)p->size - (old ? (double)old->size : 0);
	}
	for (size_t i = 0; i < t->ndel; i++) {
		buf_printf(&del, "%s%s-%s", i % 4 ? "  " : "\n  ", t->del[i]->name, t->del[i]->version);
		if (opt.dry_run && opt.porcelain)
			printf("remove\t%s\t%s\t-\n", t->del[i]->name, t->del[i]->version);
		old_size += t->del[i]->size;
	}
	if (!opt.quiet) {
		show("Install", &add, nadd);
		show("Upgrade", &up, nup);
		show("Reinstall", &re, nre);
		show("Remove", &del, t->ndel);
		if (download)
			printf("Download: up to %s. ", human(download));
		printf("Disk space: %s%s\n", new_size >= old_size ? "+" : "-",
		       human(new_size >= old_size ? new_size - old_size : old_size - new_size));
	}
	if (opt.dry_run)
		return 0;
	if (!confirm()) {
		note("cancelled");
		return 1;
	}
	uint64_t done = 0;
	double start = download ? DOWNLOAD_SHARE : 0;
	for (size_t i = 0; i < t->nadd; i++) {
		pkg *p = t->add[i];
		if (p->archive)
			continue;
		progress(download ? DOWNLOAD_SHARE * (double)done / (double)download : 0, true, "Downloading %s", p->name);
		p->archive = repo_fetch_package(p, done, download);
		done += p->csize;
		archive_load_meta(p);
		if (p->repo && p->repo->foreign) {
			foreign_check(p);
			p->foreign = true;
		}
	}
	if (opt.download_only)
		return 0;
	struct statvfs vfs;
	if (!fstatvfs(root_fd, &vfs) && room > (double)vfs.f_bavail * (double)vfs.f_frsize)
		die("not enough disk space: %s needed, %s free", human((uint64_t)room), human((uint64_t)vfs.f_bavail * vfs.f_frsize));
	if (check_files(t))
		die("file conflicts; nothing was changed%s", opt.overwrite ? "" : " (--overwrite takes over files that belong to no package)");

	moving_save();
	removing_save(t);
	progress(start, false, "Installing");
	/* From here on, stop only between packages. */
	struct sigaction sa = { .sa_handler = on_signal };
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN); /* nobody reads the output any more: no reason to stop in the middle */
	size_t total = t->nadd + t->ndel, k = 0;
	double all = (double)new_size + (double)total * 100000, sofar = 0; /* small packages take time too */
	for (size_t i = 0; i < t->nadd && !interrupted; i++) {
		pkg *p = t->add[i];
		note("(%zu/%zu) %s %s %s", ++k, total, db_find(p->name) ? "upgrading" : "installing", p->name, p->version);
		progress(start + (99 - start) * sofar / all, false, "%s %s", db_find(p->name) ? "Upgrading" : "Installing", p->name);
		sofar += (double)p->size + 100000;
		install_one(p);
	}
	for (size_t i = 0; i < t->ndel && !interrupted; i++) {
		note("(%zu/%zu) removing %s %s", ++k, total, t->del[i]->name, t->del[i]->version);
		progress(start + (99 - start) * sofar / all, false, "Removing %s", t->del[i]->name);
		sofar += 100000;
		remove_one(t->del[i]);
	}
	removing_finish();
	if (!interrupted)
		promote_requested(t);
	progress(99, false, "Finishing");
	bool stopped = interrupted;
	interrupted = 0; /* the scripts of the packages handled so far still run, unless there is a second signal */
	int failed = pending_run();
	fs_sync();
	moving_done();
	if (interrupted)
		die("interrupted; the next quarry command that changes something runs the remaining install scripts");
	if (stopped)
		die("interrupted after %zu of %zu packages; the packages handled so far are complete", k, total);
	if (failed)
		warn("%d install script(s) or trigger(s) failed; the packages themselves are installed", failed);
	return 0;
}
