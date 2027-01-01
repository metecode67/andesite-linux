#include "quarry.h"
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

options opt;

static const char usage_text[] =
"quarry " QUARRY_VERSION ", the Andesite Linux package manager\n"
"\n"
"usage: quarry [options] <command> [arguments]\n"
"\n"
"  install <name|file.qpk>...  install packages and what they need (.deb files: see quarry-debian)\n"
"  remove <name>...            remove packages\n"
"  upgrade [name]...           refresh the indexes and upgrade (default: everything)\n"
"  autoremove                  remove dependencies nothing needs any more\n"
"  sync                        refresh the repository indexes\n"
"  search <word>...            find packages by name, summary or provided name\n"
"  info <name>...              describe packages\n"
"  list [-e|-u|-r]             installed packages (-e explicit, -u upgradable, -r in the repositories)\n"
"  files <name>...             files of an installed package\n"
"  owner <path>...             the package a file belongs to\n"
"  verify [name]...            compare installed files with the package manifests\n"
"  mark <explicit|dependency> <name>...\n"
"  provides <command>...       packages that have a command\n"
"  clean                       delete downloaded packages\n"
"\n"
"  -y, --yes           do not ask\n"
"  -q, --quiet         print less\n"
"      --porcelain     list, info, --dry-run: records for programs; changes: progress lines\n"
"      --root DIR      work on the system in DIR\n"
"      --repo URL|DIR  use only this repository\n"
"      --repo-dir DIR  install: read .repo files from DIR on the host\n"
"      --key FILE      trust only this public key (repeatable)\n"
"      --allow-unsigned  accept unsigned repositories\n"
"      --no-scripts    do not run install scripts\n"
"      --no-refresh    upgrade: use the indexes already here\n"
"      --no-sync       do not force data to disk (for building images)\n"
"      --reinstall     install: also packages that are up to date\n"
"      --overwrite     take over files that belong to no package\n"
"      --cascade       remove: also everything that depends on the packages\n"
"      --autoremove    remove: also dependencies that are then no longer needed\n"
"      --dry-run       preview package changes without modifying the system\n"
"      --download-only fetch packages, change nothing\n"
"  -V, --version  -h, --help\n"
"\n"
"for repository maintainers: keygen <secret> <public>, sign <secret> <file> <signature>,\n"
"  check-signature <file> <signature> (with --key), vercmp <a> <b>\n";

static void words(const char *label, const list *l)
{
	if (!l->n)
		return;
	printf("%-13s", label);
	for (size_t i = 0; i < l->n; i++)
		printf(" %s", l->v[i]);
	printf("\n");
}

/* Records of "key = value" lines, separated by blank lines. Stable, for andesited and scripts. */
static void record(pkg *p, pkg *in, pkg *av)
{
	printf("name = %s\nversion = %s\nsize = %llu\n", p->name, p->version, (unsigned long long)p->size);
	if (p->summary)
		printf("summary = %s\n", p->summary);
	if (p->url)
		printf("url = %s\n", p->url);
	if (p->license)
		printf("license = %s\n", p->license);
	if (in)
		printf("installed = %s\nreason = %s\n", in->version, in->explicit_ ? "explicit" : "dependency");
	if (av) {
		printf("available = %s\nrepository = %s\ncsize = %llu\n", av->version, av->repo->name, (unsigned long long)av->csize);
		if (in && vercmp(av->version, in->version) > 0)
			printf("update = %s\n", av->version);
	}
	const struct { const char *key; const list *l; } lists[] = {
		{ "depend", &p->depend }, { "provide", &p->provide }, { "command", &p->command }, { "app", &p->app },
	};
	for (size_t i = 0; i < sizeof lists / sizeof *lists; i++)
		for (size_t j = 0; j < lists[i].l->n; j++)
			printf("%s = %s\n", lists[i].key, lists[i].l->v[j]);
	printf("\n");
}

static int cmd_provides(const list *a)
{
	int found = 0;
	for (size_t i = 0; i < a->n; i++)
		for (size_t r = 0; r < nrepos; r++)
			for (size_t j = 0; j < repos[r].npkgs; j++) {
				pkg *p = repos[r].pkgs[j];
				if (list_has(&p->command, a->v[i]) && repo_find(p->name) == p) {
					printf("%s%s\n", p->name, db_find(p->name) && !opt.porcelain ? " [installed]" : "");
					found++;
				}
			}
	return !found;
}

static int cmd_info(const list *a)
{
	int rc = 0;
	for (size_t i = 0; i < a->n; i++) {
		pkg *local = ends(a->v[i], ".qpk") ? archive_open_local(a->v[i]) : NULL;
		const char *name = local ? local->name : a->v[i];
		pkg *in = db_find(name), *av = local ? NULL : repo_find(name), *p = local ? local : in ? in : av;
		if (!p) {
			warn("no package named '%s'", a->v[i]);
			rc = 1;
			continue;
		}
		if (opt.porcelain) {
			record(p, in, av);
			continue;
		}
		if (i)
			printf("\n");
		printf("Name          %s\nVersion       %s\nSummary       %s\nHomepage      %s\nLicense       %s\n", p->name,
		       p->version, p->summary ? p->summary : "", p->url ? p->url : "", p->license ? p->license : "");
		printf("Size          %s\n", human(p->size));
		words("Depends on", &p->depend);
		words("Provides", &p->provide);
		words("Conflicts", &p->conflict);
		words("Replaces", &p->replace);
		words("Libraries", &p->soname);
		words("Config files", &p->conffile);
		if (in) {
			list by = { 0 };
			for (size_t k = 0; k < ninstalled; k++)
				for (size_t j = 0; j < installed[k]->depend.n; j++) {
					dep d;
					if (dep_parse(installed[k]->depend.v[j], &d) && pkg_satisfies(in, &d)) {
						list_add(&by, installed[k]->name);
						break;
					}
				}
			words("Needed by", &by);
			printf("Installed     %s\n", in->explicit_ ? "on request" : "as a dependency");
			if (av && strcmp(av->version, in->version))
				printf("Available     %s (%s)\n", av->version, av->repo->name);
		} else if (!av)
			printf("Installed     no\n");
		else
			printf("Installed     no\nRepository    %s\nDownload      %s\n", av->repo->name, human(av->csize));
	}
	return rc;
}

static int cmd_search(const list *a)
{
	int found = 0;
	for (size_t r = 0; r < nrepos; r++)
		for (size_t i = 0; i < repos[r].npkgs; i++) {
			pkg *p = repos[r].pkgs[i];
			bool match = repo_find(p->name) == p;
			for (size_t k = 0; match && k < a->n; k++) {
				match = strcasestr(p->name, a->v[k]) || (p->summary && strcasestr(p->summary, a->v[k]));
				for (size_t j = 0; !match && j < p->provide.n; j++)
					match = strcasestr(p->provide.v[j], a->v[k]);
			}
			if (!match)
				continue;
			pkg *in = db_find(p->name);
			printf("%s %s%s\n    %s\n", p->name, p->version, !in ? "" : strcmp(in->version, p->version) ? " [installed: other version]" : " [installed]",
			       p->summary ? p->summary : "");
			found++;
		}
	if (!nrepos || !repos[0].npkgs)
		warn("no repository index here yet; run 'quarry sync'");
	return !found;
}

static bool any_index(void)
{
	for (size_t r = 0; r < nrepos; r++)
		if (repos[r].npkgs)
			return true;
	return false;
}

static int cmd_list(bool explicit_, bool upgradable, bool available)
{
	if (opt.porcelain) {
		if (available) { /* every package in the repositories */
			for (size_t r = 0; r < nrepos; r++)
				for (size_t i = 0; i < repos[r].npkgs; i++) {
					pkg *p = repos[r].pkgs[i];
					if (repo_find(p->name) != p)
						continue;
					pkg *in = db_find(p->name);
					if (in)
						record(in, in, p);
					else
						record(p, NULL, p);
				}
			return 0;
		}
		if (!explicit_ && !upgradable) { /* everything, installed or available */
			for (size_t i = 0; i < ninstalled; i++)
				record(installed[i], installed[i], repo_find(installed[i]->name));
			for (size_t r = 0; r < nrepos; r++)
				for (size_t i = 0; i < repos[r].npkgs; i++) {
					pkg *p = repos[r].pkgs[i];
					if (!db_find(p->name) && repo_find(p->name) == p)
						record(p, NULL, p);
				}
			return 0;
		}
		for (size_t i = 0; i < ninstalled; i++) {
			pkg *p = installed[i], *up = repo_find(p->name);
			if (explicit_ && !p->explicit_)
				continue;
			if (upgradable && !(up && vercmp(up->version, p->version) > 0))
				continue;
			record(p, p, up);
		}
		return 0;
	}
	if (available) {
		for (size_t r = 0; r < nrepos; r++)
			for (size_t i = 0; i < repos[r].npkgs; i++)
				if (repo_find(repos[r].pkgs[i]->name) == repos[r].pkgs[i])
					printf("%s %s%s\n", repos[r].pkgs[i]->name, repos[r].pkgs[i]->version,
					       db_find(repos[r].pkgs[i]->name) ? " [installed]" : "");
		return 0;
	}
	for (size_t i = 0; i < ninstalled; i++) {
		pkg *p = installed[i], *up = repo_find(p->name);
		if (explicit_ && !p->explicit_)
			continue;
		if (upgradable) {
			if (up && vercmp(up->version, p->version) > 0)
				printf("%s %s -> %s\n", p->name, p->version, up->version);
		} else
			printf("%s %s\n", p->name, p->version);
	}
	return 0;
}

static int cmd_owner(const list *a)
{
	int rc = 0;
	for (size_t i = 0; i < a->n; i++) {
		const char *arg = a->v[i];
		char *cwd = NULL;
		if (*arg != '/' && !strcmp(root_path, "/") && (cwd = getcwd(NULL, 0)))
			arg = xasprintf("%s/%s", cwd, arg);
		while (*arg == '/')
			arg++;
		char *path = xstrdup(arg), *real;
		while (*path && ends(path, "/"))
			path[strlen(path) - 1] = 0;
		if (*path)
			real = fs_real(path);
		else
			real = path;
		bool found = false;
		for (size_t k = 0; k < ninstalled; k++) {
			manifest *m = db_files(installed[k]);
			if (map_get(&m->index, path) || map_get(&m->index, real)) {
				printf("/%s: %s %s\n", path, installed[k]->name, installed[k]->version);
				found = true;
			}
		}
		if (!found) {
			fprintf(stderr, "/%s belongs to no package\n", path);
			rc = 1;
		}
	}
	return rc;
}

static int verify_one(pkg *p)
{
	manifest *m = db_files(p);
	int bad = 0;
	for (size_t i = 0; i < m->n; i++) {
		entry *e = &m->e[i];
		const char *base, *what = NULL;
		struct stat st;
		if (e->type != 'd' && p->foreign && native_has(e->path))
			continue;
		int dir = fs_parent(e->path, false, &base);
		bool conf = list_has(&p->conffile, e->path);
		if (dir < 0 || fstatat(dir, base, &st, AT_SYMLINK_NOFOLLOW))
			what = errno == EACCES ? "cannot be read" : "missing";
		else if (e->type == 'd') {
			if (S_ISDIR(st.st_mode)) {
				/* Only what lets others do more than the package allows is a problem. A directory can be stricter:
				 * another package that shares it asked for that, or it is /proc. What is mounted on it has its own mode. */
				struct stat up;
				bool mounted = !fstat(dir, &up) && up.st_dev != st.st_dev;
				if (!mounted && ((st.st_mode & ~e->mode & 077) || (e->mode & ~st.st_mode & S_ISVTX)))
					what = "mode differs";
			} else {
				/* An administrator may point a directory at another one. */
				int fd = fs_open(e->path, O_PATH | O_DIRECTORY, 0);
				if (fd < 0)
					what = "not a directory";
				else
					close(fd);
			}
		} else if (e->type == 'l') {
			char t[4096];
			ssize_t n = S_ISLNK(st.st_mode) ? readlinkat(dir, base, t, sizeof t - 1) : -1;
			if (n < 0)
				what = "not a symbolic link";
			else if (t[n] = 0, strcmp(t, e->target))
				what = "points elsewhere";
		} else if (!S_ISREG(st.st_mode))
			what = "not a regular file";
		else {
			char hex[65];
			int fd = openat(dir, base, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
			if (fd < 0 || sha256_fd(fd, hex, NULL))
				what = "cannot be read";
			else if (strcmp(hex, e->sha256))
				what = "contents differ";
			else if ((st.st_mode & 07777) != e->mode)
				what = "mode differs";
			if (fd >= 0)
				close(fd);
		}
		if (!what)
			continue;
		printf("%s: /%s: %s%s\n", p->name, e->path, what, conf ? " (configuration file)" : "");
		bad += !conf;
	}
	return bad;
}

static int cmd_verify(const list *a)
{
	int bad = 0;
	size_t n = 0;
	for (size_t i = 0; i < a->n; i++)
		if (!db_find(a->v[i]))
			die("%s is not installed", a->v[i]);
	for (size_t i = 0; i < ninstalled; i++)
		if (!a->n || list_has(a, installed[i]->name)) {
			bad += verify_one(installed[i]);
			n++;
		}
	note("%zu packages checked, %d problem%s", n, bad, bad == 1 ? "" : "s");
	return bad != 0;
}

enum { O_ROOT = 256, O_REPO, O_REPODIR, O_KEY, O_UNSIGNED, O_NOSCRIPTS, O_NOREFRESH, O_NOSYNC, O_REINSTALL, O_OVERWRITE, O_CASCADE, O_DOWNLOAD, O_DRYRUN, O_PORCELAIN, O_AUTOREMOVE };

int main(int argc, char **argv)
{
	static const struct option longs[] = {
		{ "yes", 0, 0, 'y' }, { "quiet", 0, 0, 'q' }, { "version", 0, 0, 'V' }, { "help", 0, 0, 'h' },
		{ "explicit", 0, 0, 'e' }, { "upgradable", 0, 0, 'u' }, { "available", 0, 0, 'r' },
		{ "root", 1, 0, O_ROOT }, { "repo", 1, 0, O_REPO }, { "repo-dir", 1, 0, O_REPODIR }, { "key", 1, 0, O_KEY },
		{ "allow-unsigned", 0, 0, O_UNSIGNED }, { "no-scripts", 0, 0, O_NOSCRIPTS },
		{ "no-refresh", 0, 0, O_NOREFRESH }, { "no-sync", 0, 0, O_NOSYNC }, { "reinstall", 0, 0, O_REINSTALL },
		{ "overwrite", 0, 0, O_OVERWRITE }, { "cascade", 0, 0, O_CASCADE }, { "download-only", 0, 0, O_DOWNLOAD },
		{ "dry-run", 0, 0, O_DRYRUN }, { "porcelain", 0, 0, O_PORCELAIN }, { "autoremove", 0, 0, O_AUTOREMOVE }, { 0 }
	};
	const char *root = "/";
	bool e = false, u = false, r = false;
	umask(022);
	for (int c; (c = getopt_long(argc, argv, "yqVheur", longs, NULL)) != -1;)
		switch (c) {
		case 'y': opt.yes = true; break;
		case 'q': opt.quiet = true; break;
		case 'V': puts("quarry " QUARRY_VERSION); return 0;
		case 'h': fputs(usage_text, stdout); return 0;
		case 'e': e = true; break;
		case 'u': u = true; break;
		case 'r': r = true; break;
		case O_ROOT: root = optarg; break;
		case O_REPO: opt.repo_url = optarg; break;
		case O_REPODIR: opt.repo_dir = optarg; break;
		case O_KEY: list_add(&opt.keys, optarg); break;
		case O_UNSIGNED: opt.allow_unsigned = true; break;
		case O_NOSCRIPTS: opt.no_scripts = true; break;
		case O_NOREFRESH: opt.no_refresh = true; break;
		case O_NOSYNC: opt.no_sync = true; break;
		case O_REINSTALL: opt.reinstall = true; break;
		case O_OVERWRITE: opt.overwrite = true; break;
		case O_CASCADE: opt.cascade = true; break;
		case O_DRYRUN: opt.dry_run = true; break;
		case O_DOWNLOAD: opt.download_only = true; break;
		case O_AUTOREMOVE: opt.autoremove = true; break;
		case O_PORCELAIN: opt.porcelain = opt.quiet = true; break;
		default: fputs("try 'quarry --help'\n", stderr); return 2;
		}
	if (optind == argc) {
		fputs(usage_text, stderr);
		return 2;
	}
	const char *cmd = argv[optind++];
	list args = { 0 };
	for (int i = optind; i < argc; i++)
		list_add(&args, argv[i]);

	static const struct { const char *name; size_t min, max; bool changes; } cmds[] = {
		{ "install", 1, 9999, true }, { "remove", 1, 9999, true }, { "upgrade", 0, 9999, true },
		{ "autoremove", 0, 0, true }, { "sync", 0, 0, true }, { "clean", 0, 0, true }, { "mark", 2, 9999, true },
		{ "search", 1, 99, false }, { "provides", 1, 99, false }, { "info", 1, 999, false }, { "list", 0, 0, false }, { "files", 1, 999, false },
		{ "owner", 1, 999, false }, { "verify", 0, 9999, false }, { "keygen", 2, 2, false }, { "sign", 3, 3, false },
		{ "check-signature", 2, 2, false }, { "vercmp", 2, 2, false },
	};
	size_t k = 0;
	while (k < sizeof cmds / sizeof *cmds && strcmp(cmd, cmds[k].name))
		k++;
	if (k == sizeof cmds / sizeof *cmds)
		die("unknown command '%s' (try 'quarry --help')", cmd);
	if (args.n < cmds[k].min || args.n > cmds[k].max)
		die("wrong number of arguments for '%s' (try 'quarry --help')", cmd);

	if (opt.dry_run && strcmp(cmd, "install") && strcmp(cmd, "upgrade") && strcmp(cmd, "remove") && strcmp(cmd, "autoremove"))
		die("--dry-run is for install, upgrade, remove and autoremove");
	if (opt.dry_run && opt.download_only)
		die("--dry-run and --download-only cannot be combined");
	if (opt.repo_dir && (opt.repo_url || strcmp(cmd, "install")))
		die("use --repo-dir with install and without --repo");
	bool upgrade = !strcmp(cmd, "upgrade");
	if (upgrade && opt.no_refresh && opt.repo_url)
		die("--no-refresh cannot be used with --repo: one-off indexes are not cached");
	bool changes = cmds[k].changes && !opt.dry_run;

	if (!strcmp(cmd, "keygen"))
		return cmd_keygen(args.v[0], args.v[1]);
	if (!strcmp(cmd, "sign"))
		return cmd_sign(args.v[0], args.v[1], args.v[2]);
	if (!strcmp(cmd, "vercmp")) {
		printf("%d\n", vercmp(args.v[0], args.v[1]));
		return 0;
	}
	fs_open_root(root);
	if (!strcmp(cmd, "check-signature")) {
		size_t len;
		const char *name;
		char *d = read_at(AT_FDCWD, args.v[0], &len), *s = read_at(AT_FDCWD, args.v[1], NULL);
		if (!d || !s)
			die("%s: no such file", d ? args.v[1] : args.v[0]);
		keys_load(&opt.keys);
		if (!sig_verify(d, len, s, &name))
			die("BAD signature");
		printf("good signature by %s\n", name);
		return 0;
	}
	if (changes && geteuid() != 0 && !strcmp(root_path, "/"))
		die("'%s' changes the system and must run as root (try: doas quarry %s)", cmd, cmd);

	repos_configure();
	db_open(changes);

	if (!strcmp(cmd, "clean"))
		return cache_clean();
	if (!strcmp(cmd, "files")) {
		for (size_t i = 0; i < args.n; i++) {
			pkg *p = db_find(args.v[i]);
			if (!p)
				die("%s is not installed", args.v[i]);
			for (size_t j = 0; j < db_files(p)->n; j++)
				printf("/%s%s\n", p->files->e[j].path, p->files->e[j].type == 'd' ? "/" : "");
		}
		return 0;
	}
	if (!strcmp(cmd, "owner"))
		return cmd_owner(&args);
	if (!strcmp(cmd, "verify"))
		return cmd_verify(&args);
	if (!strcmp(cmd, "mark")) {
		bool ex = !strcmp(args.v[0], "explicit");
		if (!ex && strcmp(args.v[0], "dependency"))
			die("mark explicit or mark dependency, not '%s'", args.v[0]);
		for (size_t i = 1; i < args.n; i++)
			if (!db_find(args.v[i]))
				die("%s is not installed", args.v[i]);
		for (size_t i = 1; i < args.n; i++)
			db_set_reason(db_find(args.v[i]), ex);
		return 0;
	}
	if (!strcmp(cmd, "remove") || !strcmp(cmd, "autoremove")) {
		plan t = !strcmp(cmd, "remove") ? resolve_remove(&args) : resolve_autoremove();
		return transaction_run(&t);
	}

	/* Commands that need the repository indexes. */
	bool explicit_repo = opt.repo_url || opt.repo_dir;
	bool repo_query = opt.repo_url && (!strcmp(cmd, "search") || !strcmp(cmd, "provides") ||
					   !strcmp(cmd, "info") || !strcmp(cmd, "list"));
	bool sync = !strcmp(cmd, "sync") || repo_query || (upgrade && !opt.no_refresh) ||
		    (explicit_repo && cmds[k].changes);
	if (sync) {
		keys_load(&opt.keys);
		int failed = repos_sync();
		if (!strcmp(cmd, "sync"))
			return failed != 0;
		if (failed && (explicit_repo || !any_index()))
			return 1;
	} else {
		bool cached = repos_load();
		if (upgrade && !cached)
			die("no cached repository index for --no-refresh; run 'quarry sync' first");
	}
	if (!strcmp(cmd, "search"))
		return cmd_search(&args);
	if (!strcmp(cmd, "provides"))
		return cmd_provides(&args);
	if (!strcmp(cmd, "info"))
		return cmd_info(&args);
	if (!strcmp(cmd, "list"))
		return cmd_list(e, u, r);
	if (upgrade) {
		plan t = resolve_upgrade(&args);
		int failed = transaction_run(&t);
		if (t.nadd && !failed)
			repos_clean();
		return failed;
	}

	/* Only a named install may implicitly fetch missing indexes. */
	bool local_only = true;
	for (size_t i = 0; i < args.n; i++)
		local_only = local_only && ends(args.v[i], ".qpk");
	if (!local_only && !sync && !any_index()) {
		note("no repository index here yet; fetching it");
		keys_load(&opt.keys);
		if (repos_sync() && !any_index()) /* one repository of several is enough to go on */
			return 1;
	}
	if (!repos_prepare(&args))
		return 1;
	plan t = resolve_install(&args);
	int failed = transaction_run(&t);
	bool foreign = false;
	for (size_t i = 0; i < t.nadd; i++)
		foreign |= t.add[i]->repo && t.add[i]->repo->foreign;
	if (foreign && !failed)
		repos_clean();
	return failed;
}
