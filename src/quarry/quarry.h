/* quarry - the Andesite Linux package manager */
#ifndef QUARRY_H
#define QUARRY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#ifndef QUARRY_VERSION
#define QUARRY_VERSION "1.0"
#endif

#define STATE_DIR "var/lib/quarry"
#define CACHE_DIR "var/cache/quarry"
#define KEY_DIR "usr/share/quarry/keys"
#define CONF_FILE "etc/quarry.conf"
#define REPO_DIR "etc/quarry.d"
#define INDEX "andesite.db"

/* --- util.c --- memory is never freed: quarry is a short-lived process. */
_Noreturn void die(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
extern void (*on_die)(void); /* die() runs this once, after the message */
void warn(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void *xcalloc(size_t n, size_t size);
void *xrealloc(void *p, size_t n, size_t size);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool starts(const char *s, const char *prefix);
bool ends(const char *s, const char *suffix);
/* A line for programs, only with --porcelain; percent of the whole operation. */
void progress(double percent, bool cancellable, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
const char *human(uint64_t bytes); /* one of a few static buffers */

typedef struct { char **v; size_t n, cap; } list;
void list_add(list *l, const char *s);
bool list_has(const list *l, const char *s);

typedef struct { char *p; size_t n, cap; } buf;
void buf_add(buf *b, const void *data, size_t n);
void buf_printf(buf *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

typedef struct { struct mapent { const char *key; void *val; } *e; size_t n, cap; } map;
void *map_get(const map *m, const char *key);
void map_set(map *m, const char *key, void *val); /* key is not copied */

typedef struct { uint32_t h[8]; uint64_t len; uint8_t block[64]; size_t fill; } sha256_ctx;
void sha256_init(sha256_ctx *c);
void sha256_update(sha256_ctx *c, const void *data, size_t n);
void sha256_final(sha256_ctx *c, char hex[65]);
int sha256_fd(int fd, char hex[65], uint64_t *size);

/* --- fs.c --- every path is relative to the target root and cannot leave it. */
extern int root_fd;
extern const char *root_path;
void fs_open_root(const char *path);
bool path_ok(const char *path);
int fs_open(const char *path, int flags, mode_t mode); /* symlinks resolve inside the root */
int fs_dir(const char *path, bool create);
/* Open the parent directory of path (cached; do not close). -1 with errno when absent. */
int fs_parent(const char *path, bool create, const char **base);
void fs_forget(void); /* drop the cached parent directory */
void fs_will_sync(int fd); /* fs_sync() includes this file system; those of fs_parent() are */
void fs_sync(void);
char *fs_real(const char *path); /* canonical path of the parent directory + base name */
char *fs_real_dir(const char *dir); /* the same of a directory that need not be there yet, as it is now */
char *read_fd(int fd, const char *name, size_t *len); /* reads and closes fd */
char *read_at(int dir, const char *name, size_t *len); /* NULL when absent; dies on other errors */
void write_at(int dir, const char *name, const void *data, size_t len, bool atomic);
void sync_at(int dir, const char *name);
void remove_tree_at(int dir, const char *name);

/* --- version.c --- */
int vercmp(const char *a, const char *b);
enum { OP_ANY, OP_EQ, OP_GE, OP_LE, OP_GT, OP_LT };
typedef struct { char name[128]; int op; char ver[128]; } dep;
bool dep_parse(const char *s, dep *d);
bool ver_ok(const char *have, int op, const char *want);

/* --- package.c --- */
typedef struct {
	char type; /* f d l */
	mode_t mode;
	uint64_t size;
	const char *sha256, *path, *target;
} entry;
typedef struct { entry *e; size_t n; map index; } manifest; /* index: path -> &e[i] */

typedef struct repo {
	char *name, *url;
	char *foreign, *helper; /* see repo_prepare() */
	bool signature_required;
	struct pkg **pkgs;
	size_t npkgs;
	map by_name;
	uint64_t serial;
} repo;

typedef struct pkg {
	char *name, *version, *arch, *base, *summary, *url, *license;
	char *file, *sha256; /* from the repository index */
	uint64_t size, csize;
	list depend, provide, conflict, replace, conffile, soname, needs, command, app;
	bool explicit_, installed;
	bool foreign; /* made from a package of another distribution */
	repo *repo;
	char *archive;      /* path of the .qpk on the running system */
	manifest *files;
	struct pkg *successor; /* the package that takes the place of this one, which goes */
	char *info, *files_text, *install;
	int mark;
} pkg;

pkg *pkg_parse(const char *text, size_t len, const char *what);
bool name_ok(const char *s);
bool pkg_satisfies(const pkg *p, const dep *d);
manifest *manifest_parse(char *text, const char *what); /* text is kept and modified */

/* --- archive.c --- */
void archive_load_meta(pkg *p); /* fills info, files, install from p->archive */
pkg *archive_open_local(const char *path);
bool native_has(const char *path); /* transaction.c: whether a package of Andesite's own has this file, too */
void foreign_check(const pkg *p); /* dies unless the package keeps to what a foreign one may do */
void foreign_check_links(const pkg *p); /* the part that links on the disk can change */
/* The directories that archive_stage() will create or change, as lines for journal/dirs. */
buf archive_dirs(const pkg *p);
/* Write every file of the package under temporary names beside its destination. */
void archive_stage(pkg *p);
void stage_prefix_reset(void);
void stage_prefix_set(const char *s);
void stage_prefix_new(void);
const char *stage_prefix_get(void);
const char *stage_name(size_t i); /* random per-package prefix, journal/stage */

/* --- sig.c --- */
int cmd_keygen(const char *sec, const char *pub);
int cmd_sign(const char *sec, const char *file, const char *sig);
void keys_load(const list *extra);
size_t keys_count(void);
bool sig_verify(const void *data, size_t len, const char *sig_text, const char **key_name);

/* --- repo.c --- */
typedef struct {
	bool yes, no_scripts, no_sync, allow_unsigned, reinstall, cascade, dry_run, download_only, no_refresh, overwrite, quiet, porcelain, autoremove;
	const char *repo_url, *repo_dir;
	list keys;
} options;
extern options opt;
extern repo *repos;
extern size_t nrepos;
void repos_configure(void);
bool repos_load(void);            /* true if at least one cached index was loaded */
int repos_sync(void);
/* Packages of a foreign repository are made from those of another distribution when somebody
 * asks for them. Returns false when the names could not be had. */
bool repos_prepare(list *names); /* replaces .deb files by the names of their packages */
void repos_clean(void);
/* Returns the verified archive's path. done and total are the bytes of the whole download. */
char *repo_fetch_package(pkg *p, uint64_t done, uint64_t total);
int cache_clean(void);
pkg *repo_find(const char *name);

#define DOWNLOAD_SHARE 60.0 /* percent of an operation spent downloading */

/* --- db.c --- the installed packages */
extern pkg **installed;
extern size_t ninstalled;
extern int state_fd;
void db_open(bool lock);
pkg *db_find(const char *name);
manifest *db_files(pkg *p);
void db_set_reason(pkg *p, bool explicit_);
void db_reload(void);

/* --- resolve.c --- */
typedef struct {
	pkg **add; size_t nadd;    /* in dependency-first order */
	pkg **del; size_t ndel;    /* dependents first */
	list promote;               /* unchanged dependencies now explicitly requested */
} plan;
plan resolve_install(const list *targets);
plan resolve_upgrade(const list *names);
plan resolve_remove(const list *names);
plan resolve_autoremove(void);

/* --- transaction.c --- */
int transaction_run(plan *t);
void transaction_recover(void);
extern list removed_late; /* by the recovery of an interrupted operation */

#ifdef QUARRY_TEST
void crash_point(const char *name);
#else
#define crash_point(name) ((void)0)
#endif

#endif
