/* Configuration, repositories and downloads. */
#include "quarry.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

repo *repos;
size_t nrepos;

static bool yes(const char *v, const char *what)
{
	if (!strcmp(v, "yes") || !strcmp(v, "true") || !strcmp(v, "1") || !strcmp(v, "required"))
		return true;
	if (!strcmp(v, "no") || !strcmp(v, "false") || !strcmp(v, "0") || !strcmp(v, "optional"))
		return false;
	die("%s: expected yes or no, not '%s'", what, v);
}

/* Calls set() for each "key = value" line; # starts a comment line. */
static void config(char *text, const char *what, void (*set)(void *, const char *, char *, const char *), void *arg)
{
	int line = 0;
	for (char *s = text, *next; s && *s; s = next) {
		line++;
		if ((next = strchr(s, '\n')))
			*next++ = 0;
		while (isspace((unsigned char)*s))
			s++;
		if (!*s || *s == '#')
			continue;
		char *eq = strchr(s, '='), *where = xasprintf("%s:%d", what, line);
		if (!eq)
			die("%s: expected 'key = value'", where);
		*eq = 0;
		char *v = eq + 1 + strspn(eq + 1, " \t"), *e = v + strlen(v), *k = eq;
		while (k > s && isspace((unsigned char)k[-1]))
			*--k = 0;
		while (e > v && isspace((unsigned char)e[-1]))
			*--e = 0;
		set(arg, s, v, where);
	}
}

static void set_global(void *arg, const char *k, char *v, const char *where)
{
	(void)arg;
	if (!strcmp(k, "scripts"))
		opt.no_scripts |= !yes(v, where);
	else if (!strcmp(k, "sync_disk"))
		opt.no_sync |= !yes(v, where);
	else
		die("%s: unknown setting '%s'", where, k);
}

struct rconf { repo r; bool enabled; };

static void set_repo(void *arg, const char *k, char *v, const char *where)
{
	struct rconf *c = arg;
	if (!strcmp(k, "url"))
		c->r.url = v;
	else if (!strcmp(k, "enabled"))
		c->enabled = yes(v, where);
	else if (!strcmp(k, "signature"))
		c->r.signature_required = yes(v, where);
	else if (!strcmp(k, "foreign"))
		c->r.foreign = v;
	else if (!strcmp(k, "helper"))
		c->r.helper = v;
	else
		die("%s: unknown setting '%s'", where, k);
}

static void add_repo(repo r)
{
	while (strlen(r.url) > 1 && ends(r.url, "/") && !ends(r.url, "://"))
		r.url[strlen(r.url) - 1] = 0;
	if (*r.url == '/')
		r.url = xasprintf("file://%s", r.url);
	if (!starts(r.url, "https://") && !starts(r.url, "http://") && !starts(r.url, "file:///"))
		die("repository %s: url must start with https://, http:// or file:///", r.name);
	repos = xrealloc(repos, nrepos + 1, sizeof *repos);
	repos[nrepos++] = r;
}

static int by_string(const void *a, const void *b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

void repos_configure(void)
{
	int etc = fs_dir("etc", false);
	char *t = etc < 0 ? NULL : read_at(etc, "quarry.conf", NULL);
	if (t)
		config(t, "/" CONF_FILE, set_global, NULL);
	if (etc >= 0)
		close(etc);
	if (opt.repo_url) {
		char *url = xstrdup(opt.repo_url);
		if (!strstr(url, "://") && !(url = realpath(url, NULL)))
			die("--repo %s: %s", opt.repo_url, strerror(errno));
		add_repo((repo){ .name = xstrdup("cmdline"), .url = url, .signature_required = !opt.allow_unsigned });
		return;
	}
	int fd = opt.repo_dir ? open(opt.repo_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC) : fs_dir(REPO_DIR, false);
	DIR *d = fd < 0 ? NULL : fdopendir(fd);
	if (!d && opt.repo_dir)
		die("%s: %s", opt.repo_dir, strerror(errno));
	list names = { 0 };
	for (struct dirent *e; d && (e = readdir(d));)
		if (ends(e->d_name, ".repo"))
			list_add(&names, e->d_name);
	if (names.n)
		qsort(names.v, names.n, sizeof *names.v, by_string); /* earlier names win */
	for (size_t i = 0; i < names.n; i++) {
		char *where = xasprintf("%s/%s", opt.repo_dir ? opt.repo_dir : "/" REPO_DIR, names.v[i]);
		struct rconf c = { .enabled = true, .r.signature_required = true };
		c.r.name = xstrndup(names.v[i], strlen(names.v[i]) - 5);
		if (!name_ok(c.r.name))
			die("%s: repository names are lower case letters, digits and -", where);
		config(read_at(fd, names.v[i], NULL), where, set_repo, &c);
		if (!c.enabled)
			continue;
		if (!c.r.url)
			die("%s: no url", where);
		if (opt.allow_unsigned)
			c.r.signature_required = false;
		if (!c.r.foreign != !c.r.helper)
			die("%s: foreign and helper belong together", where);
		if (c.r.foreign && (!name_ok(c.r.foreign) || *c.r.helper != '/' || (*c.r.url != '/' && !starts(c.r.url, "file:///"))))
			die("%s: a foreign repository needs a name, a helper with its full path, and a directory", where);
		add_repo(c.r);
	}
	if (d)
		closedir(d);
}

/* --- downloads --- */

static char *url_join(const char *base, const char *file)
{
	buf b = { 0 };
	buf_printf(&b, "%s/", base);
	for (const char *c = file; *c; c++)
		if (isalnum((unsigned char)*c) || strchr("-._~", *c))
			buf_add(&b, c, 1);
		else
			buf_printf(&b, "%%%02X", (unsigned char)*c);
	return b.p;
}

/* Run curl with its output going to fd. */
static bool curl(const char *url, int fd, const pkg *p, uint64_t done, uint64_t total)
{
	for (int attempt = 0; attempt < 3; attempt++) {
		if (ftruncate(fd, 0) || lseek(fd, 0, SEEK_SET))
			die("cannot write the download: %s", strerror(errno));
		if (attempt) {
			note("retrying %s", url);
			sleep(2);
		}
		fflush(NULL);
		pid_t pid = fork();
		if (pid < 0)
			die("fork: %s", strerror(errno));
		if (!pid) {
			prctl(PR_SET_PDEATHSIG, SIGTERM); /* cancelling quarry stops the download too */
			dup2(fd, 1);
			execlp("curl", "curl", "-fL", p && isatty(2) && !opt.porcelain ? "-#" : "-sS", "--proto", "=https,http",
			       "--connect-timeout", "20", "--speed-limit", "100", "--speed-time", "60",
			       "--", url, (char *)NULL);
			fprintf(stderr, "cannot run curl: %s\n", strerror(errno));
			_exit(127);
		}
		int st;
		pid_t w;
		struct stat now;
		while ((w = waitpid(pid, &st, p && opt.porcelain ? WNOHANG : 0)) <= 0) {
			if (w < 0 && errno != EINTR)
				die("waitpid: %s", strerror(errno));
			if (w == 0) {
				usleep(200000);
				if (total && !fstat(fd, &now))
					progress(DOWNLOAD_SHARE * (double)(done + (uint64_t)now.st_size) / (double)total, true, "Downloading %s", p->name);
			}
		}
		if (WIFEXITED(st) && WEXITSTATUS(st) == 0)
			return true;
		int rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
		/* Only what may be better in a moment is tried again: the connection, a time limit, a broken transfer. */
		static const char again[] = { 7, 18, 28, 35, 52, 55, 56, 92 };
		if (rc < 0 || !memchr(again, rc, sizeof again))
			return false;
	}
	return false;
}

/* Even a preview can need a fresh signed index. Use an anonymous file so
 * fetching it never needs write access to the system or a named cache file. */
static char *fetch_text(const repo *r, const char *file, size_t *len)
{
	if (starts(r->url, "file://"))
		return read_at(AT_FDCWD, xasprintf("%s/%s", r->url + 7, file), len);
	int fd = memfd_create("quarry-index", MFD_CLOEXEC);
	if (fd < 0)
		die("cannot create a temporary index: %s", strerror(errno));
	if (!curl(url_join(r->url, file), fd, NULL, 0, 0)) {
		close(fd);
		return NULL;
	}
	if (lseek(fd, 0, SEEK_SET) < 0)
		die("cannot rewind the index: %s", strerror(errno));
	return read_fd(fd, file, len);
}

/* "debian-gimp" is a package of the repository with foreign = debian. */
static bool is_foreign(const repo *r, const char *name)
{
	size_t n = r->foreign ? strlen(r->foreign) : 0;
	return n && !strncmp(name, r->foreign, n) && name[n] == '-' && name[n + 1];
}

static void repo_parse(repo *r, char *data, size_t len)
{
	char *end = data + len, *s = data;
	r->pkgs = NULL;
	r->npkgs = 0;
	r->by_name = (map){ 0 };
	while (s < end) {
		char *stop = strstr(s, "\n\n");
		size_t n = stop ? (size_t)(stop - s) + 1 : (size_t)(end - s);
		if (starts(s, "serial = ")) {
			r->serial = strtoull(s + 9, NULL, 10);
		} else if (n > 1) {
			char *what = xasprintf("index of %s", r->name);
			pkg *p = pkg_parse(s, n, what);
			if (!p->file || strchr(p->file, '/') || *p->file == '.' || !ends(p->file, ".qpk") ||
			    !p->sha256 || strlen(p->sha256) != 64)
				die("%s: bad entry for %s", what, p->name);
			if (r->foreign && !is_foreign(r, p->name))
				die("%s: %s is not named %s-...", what, p->name, r->foreign);
			p->repo = r;
			r->pkgs = xrealloc(r->pkgs, r->npkgs + 1, sizeof *r->pkgs);
			r->pkgs[r->npkgs++] = p;
			map_set(&r->by_name, p->name, p);
		}
		s += n + 1;
	}
}

/* Helpers work on the running system only. */
static bool can_help(void)
{
#ifdef QUARRY_TEST
	return true;
#else
	return !strcmp(root_path, "/");
#endif
}

static bool is_deb(const char *name)
{
	return ends(name, ".deb");
}

/* Runs a repository's helper: HELPER sync, HELPER clean, or HELPER prepare with names
 * without the prefix and full paths of .deb files. */
static bool run_helper(const repo *r, const char *what, const list *names)
{
	list argv = { 0 };
	list_add(&argv, r->helper);
	list_add(&argv, what);
	for (size_t i = 0; names && i < names->n; i++)
		if (is_deb(names->v[i])) {
			char *path = realpath(names->v[i], NULL);
			if (!path)
				die("%s: %s", names->v[i], strerror(errno));
			list_add(&argv, path);
		} else if (is_foreign(r, names->v[i]))
			list_add(&argv, names->v[i] + strlen(r->foreign) + 1);
	argv.v = xrealloc(argv.v, argv.n + 1, sizeof *argv.v);
	argv.v[argv.n] = NULL;
	fflush(NULL);
	pid_t pid = fork();
	if (pid < 0)
		die("fork: %s", strerror(errno));
	if (!pid) {
		prctl(PR_SET_PDEATHSIG, SIGTERM);
		if (opt.porcelain)
			setenv("QUARRY_PORCELAIN", "1", 1);
		execv(r->helper, argv.v);
		fprintf(stderr, "cannot run %s: %s\n", r->helper, strerror(errno));
		_exit(127);
	}
	int st;
	while (waitpid(pid, &st, 0) < 0)
		if (errno != EINTR)
			die("waitpid: %s", strerror(errno));
	return WIFEXITED(st) && !WEXITSTATUS(st);
}

/* Fetches one index and keeps it in `dir`, if that is not -1. */
static bool repo_sync(repo *r, int dir)
{
	size_t len = 0, oldlen;
	char *name = xasprintf("%s.db", r->name), *old = dir < 0 ? NULL : read_at(dir, name, &oldlen);
	char *db = fetch_text(r, INDEX, &len);
	if (!db) {
		if (r->foreign && !old)
			return true; /* nothing was asked for yet */
		warn("cannot fetch the index of %s from %s", r->name, r->url);
		if (old && !opt.repo_url)
			repo_parse(r, old, oldlen);
		return false;
	}
	char *sig = r->signature_required || starts(r->url, "file://") ? fetch_text(r, INDEX ".sig", NULL) : NULL;
	const char *key;
	if (r->signature_required) {
		if (!keys_count())
			die("no trusted keys in /" KEY_DIR " (use --key FILE)");
		if (!sig)
			die("repository %s has no signature", r->name);
		if (!sig_verify(db, len, sig, &key))
			die("the index of %s has a BAD SIGNATURE; not using it", r->name);
	}
	bool same = old && oldlen == len && !memcmp(old, db, len);
	repo prev = { .name = r->name };
	if (old && !opt.repo_url)
		repo_parse(&prev, old, oldlen);
	repo_parse(r, db, len);
	if (prev.serial > r->serial) {
		repo_parse(r, old, oldlen);
		warn("%s offers an older index than the one already here (a stale mirror?); keeping the newer one", r->name);
		return false;
	}
	if (!same && !opt.dry_run && dir >= 0)
		write_at(dir, name, db, len, true);
	note("%s: %zu packages%s", r->name, r->npkgs, same ? ", unchanged" : "");
	return true;
}

int repos_sync(void)
{
	if (!nrepos)
		die("no repositories are configured in %s", opt.repo_dir ? opt.repo_dir : "/" REPO_DIR);
	/* Host definitions can reuse names from the target for unrelated
	 * repositories. Keep their indexes separate and in memory. */
	int dir = opt.repo_dir || opt.repo_url ? -1 : fs_dir(STATE_DIR "/repos", !opt.dry_run);
	int failed = 0;
	if (!opt.repo_dir && !opt.repo_url && dir < 0 && (!opt.dry_run || errno != ENOENT))
		die("/" STATE_DIR "/repos: %s", strerror(errno));
	for (size_t i = 0; i < nrepos; i++) {
		bool ok = !repos[i].helper || dir < 0 || opt.dry_run || !can_help() || run_helper(&repos[i], "sync", NULL);
		if (!ok)
			warn("the updates of %s could not be looked up", repos[i].name);
		failed += !repo_sync(&repos[i], dir) || !ok;
	}
	if (dir >= 0)
		close(dir);
	return failed;
}

bool repos_prepare(list *names)
{
	if (opt.repo_dir || opt.repo_url || !can_help())
		return true;
	bool files = false;
	for (size_t i = 0; i < names->n; i++)
		files |= is_deb(names->v[i]);
	for (size_t i = 0; i < nrepos; i++) {
		repo *r = &repos[i];
		bool wanted = files && r->helper;
		for (size_t j = 0; j < names->n; j++)
			wanted |= is_foreign(r, names->v[j]);
		if (!wanted)
			continue;
		if (opt.dry_run)
			die("packages of %s are made when they are installed; there is no preview", r->foreign);
		int dir = fs_dir(STATE_DIR "/repos", true);
		bool ok = run_helper(r, "prepare", names) && repo_sync(r, dir);
		if (dir >= 0)
			close(dir);
		if (!ok)
			return false;
		/* Only the helper knows which packages came out of the files. */
		char *made = files ? read_at(AT_FDCWD, xasprintf("%s/requested", r->url + 7), NULL) : NULL;
		list rest = { 0 };
		for (size_t j = 0; j < names->n; j++)
			if (!files || !is_deb(names->v[j]))
				list_add(&rest, names->v[j]);
		for (char *line = made ? strtok(made, "\n") : NULL; line; line = strtok(NULL, "\n"))
			if (is_foreign(r, line))
				list_add(&rest, line);
		*names = rest;
		files = false;
	}
	if (files)
		die("to install .deb files, install the package quarry-debian first");
	return true;
}

/* What the helpers made has been installed: they need not keep it. */
void repos_clean(void)
{
	for (size_t i = 0; i < nrepos; i++)
		if (repos[i].helper && can_help() && !opt.dry_run && !opt.download_only)
			run_helper(&repos[i], "clean", NULL);
}

bool repos_load(void)
{
	bool loaded = false;
	int dir = fs_dir(STATE_DIR "/repos", false);
	for (size_t i = 0; i < nrepos; i++) {
		size_t len;
		char *db = dir < 0 ? NULL : read_at(dir, xasprintf("%s.db", repos[i].name), &len);
		if (db && len) {
			repo_parse(&repos[i], db, len);
			/* A synced repository can have just a serial and no packages. */
			loaded = true;
		}
	}
	if (dir >= 0)
		close(dir);
	return loaded;
}

pkg *repo_find(const char *name)
{
	for (size_t i = 0; i < nrepos; i++) {
		pkg *p = map_get(&repos[i].by_name, name);
		if (p)
			return p;
	}
	return NULL;
}

static bool good(int fd, const pkg *p)
{
	char hex[65];
	uint64_t size;
	return lseek(fd, 0, SEEK_SET) == 0 && !sha256_fd(fd, hex, &size) && size == p->csize && !strcmp(hex, p->sha256);
}

char *repo_fetch_package(pkg *p, uint64_t done, uint64_t total)
{
	if (starts(p->repo->url, "file://")) {
		char *path = xasprintf("%s/%s", p->repo->url + 7, p->file);
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			die("%s: %s", path, strerror(errno));
		if (!good(fd, p))
			die("%s does not match the repository index", path);
		close(fd);
		return path;
	}
	int cache = fs_dir(CACHE_DIR, true);
	if (cache < 0)
		die("/" CACHE_DIR ": %s", strerror(errno));
	char *path = xasprintf("%s/" CACHE_DIR "/%s", strcmp(root_path, "/") ? root_path : "", p->file);
	int fd = openat(cache, p->file, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
	if (fd >= 0) {
		bool ok = good(fd, p);
		close(fd);
		if (ok) {
			close(cache);
			return path;
		}
	}
	char *part = xasprintf("%s.part", p->file);
	fd = openat(cache, part, O_RDWR | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0)
		die("cannot write to /" CACHE_DIR ": %s", strerror(errno));
	note("downloading %s %s (%s)", p->name, p->version, human(p->csize));
	if (!curl(url_join(p->repo->url, p->file), fd, p, done, total)) {
		unlinkat(cache, part, 0);
		die("cannot download %s from %s", p->file, p->repo->url);
	}
	if (!good(fd, p)) {
		unlinkat(cache, part, 0);
		die("%s: the download does not match the signed index (try 'quarry sync')", p->file);
	}
	close(fd);
	if (renameat(cache, part, cache, p->file))
		die("cannot write to /" CACHE_DIR ": %s", strerror(errno));
	close(cache);
	return path;
}

int cache_clean(void)
{
	int fd = fs_dir(CACHE_DIR, false);
	uint64_t total = 0;
	size_t n = 0;
	DIR *d = fd < 0 ? NULL : fdopendir(fd);
	for (struct dirent *e; d && (e = readdir(d));) {
		struct stat st;
		if (!ends(e->d_name, ".qpk") && !ends(e->d_name, ".part"))
			continue;
		if (!fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) && !unlinkat(fd, e->d_name, 0)) {
			total += (uint64_t)st.st_size;
			n++;
		}
	}
	if (d)
		closedir(d);
	note("removed %zu cached packages, %s freed", n, human(total));
	return 0;
}
