/* Reading .qpk files: a zstd-compressed tar (ustar with GNU long names) whose
 * first members are .PKGINFO, .FILES and optionally .INSTALL. Nothing in an
 * archive is trusted: each member must match its line in .FILES exactly. */
#include "quarry.h"
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
#include <zstd.h>

typedef struct {
	const char *path;
	int fd;
	ZSTD_DStream *z;
	uint8_t in[1 << 17], out[1 << 17];
	ZSTD_inBuffer ib;
	size_t pos, len;
	bool eof, partial;
	/* current member */
	char type, *name, *link;
	uint64_t size;
	mode_t mode;
	uint64_t left; /* bytes of data and padding not read yet */
	unsigned pad;
} ar;

static ar *ar_open(const char *path)
{
	ar *a = xcalloc(1, sizeof *a);
	a->path = path;
	if ((a->fd = open(path, O_RDONLY | O_CLOEXEC)) < 0)
		die("%s: %s", path, strerror(errno));
	if (!(a->z = ZSTD_createDStream()))
		die("out of memory");
	a->ib.src = a->in;
	return a;
}

static void ar_close(ar *a)
{
	close(a->fd);
	ZSTD_freeDStream(a->z);
	free(a);
}

/* Make some output available; false at the end of the archive. */
static bool ar_fill(ar *a)
{
	while (a->pos == a->len) {
		if (a->ib.pos == a->ib.size && !a->eof) {
			ssize_t n = read(a->fd, a->in, sizeof a->in);
			if (n < 0 && errno == EINTR)
				continue;
			if (n < 0)
				die("%s: %s", a->path, strerror(errno));
			a->ib.size = (size_t)n;
			a->ib.pos = 0;
			a->eof = n == 0;
		}
		ZSTD_outBuffer ob = { a->out, sizeof a->out, 0 };
		size_t in_before = a->ib.pos, r = ZSTD_decompressStream(a->z, &ob, &a->ib);
		if (ZSTD_isError(r))
			die("%s: damaged package: %s", a->path, ZSTD_getErrorName(r));
		if (a->ib.pos != in_before || ob.pos)
			a->partial = r != 0;
		a->pos = 0;
		a->len = ob.pos;
		if (!ob.pos && a->eof && a->ib.pos == a->ib.size) {
			if (a->partial)
				die("%s: damaged package: truncated", a->path);
			return false;
		}
	}
	return true;
}

static size_t ar_read(ar *a, void *dst, size_t n)
{
	size_t got = 0;
	while (got < n && ar_fill(a)) {
		size_t k = a->len - a->pos < n - got ? a->len - a->pos : n - got;
		if (dst)
			memcpy((char *)dst + got, a->out + a->pos, k);
		a->pos += k;
		got += k;
	}
	return got;
}

static uint64_t octal(const ar *a, const char *s, size_t n)
{
	uint64_t v = 0;
	size_t i = 0;
	while (i < n && s[i] == ' ')
		i++;
	for (; i < n && s[i] && s[i] != ' '; i++) {
		if (s[i] < '0' || s[i] > '7')
			die("%s: damaged package: bad number in header", a->path);
		v = v << 3 | (uint64_t)(s[i] - '0');
	}
	return v;
}

/* Read a whole member into memory. */
static char *ar_text(ar *a, uint64_t max)
{
	if (a->size > max)
		die("%s: %s is unreasonably large", a->path, a->name ? a->name : "a header");
	char *p = xcalloc(a->size + 1, 1);
	if (ar_read(a, p, a->size) != a->size)
		die("%s: damaged package: truncated", a->path);
	a->left -= a->size;
	return p;
}

static bool ar_next(ar *a)
{
	char h[512], *longname = NULL, *longlink = NULL;
	for (;;) {
		uint64_t skip = a->left + a->pad;
		while (skip) {
			size_t k = skip > 1 << 30 ? 1 << 30 : (size_t)skip;
			if (ar_read(a, NULL, k) != k)
				die("%s: damaged package: truncated", a->path);
			skip -= k;
		}
		a->left = a->pad = 0;
		size_t n = ar_read(a, h, sizeof h);
		if (n != sizeof h)
			die("%s: damaged package: truncated", a->path);
		if (!h[0]) { /* the end marker: there must be nothing but zeros */
			do {
				for (size_t i = 0; i < n; i++)
					if (h[i])
						die("%s: damaged package: data after the end", a->path);
			} while ((n = ar_read(a, h, sizeof h)));
			return false;
		}
		uint64_t want = octal(a, h + 148, 8), sum = 0;
		memset(h + 148, ' ', 8);
		for (size_t i = 0; i < sizeof h; i++)
			sum += (uint8_t)h[i];
		if (sum != want || memcmp(h + 257, "ustar", 5))
			die("%s: damaged package: bad header", a->path);
		a->type = h[156] ? h[156] : '0';
		a->size = octal(a, h + 124, 12);
		a->mode = (mode_t)octal(a, h + 100, 8);
		if (a->size > 1ull << 40)
			die("%s: damaged package: absurd size", a->path);
		if (a->type != '0' && a->type != 'L' && a->type != 'K' && a->size)
			die("%s: damaged package: link or directory with contents", a->path);
		a->left = a->size;
		a->pad = (unsigned)(-a->size & 511);
		if (a->type == 'L' || a->type == 'K') {
			a->name = NULL;
			char **which = a->type == 'L' ? &longname : &longlink;
			*which = ar_text(a, 8192);
			continue;
		}
		if (!memcmp(h + 257, "ustar\0", 6) && h[345])
			a->name = xasprintf("%.155s/%.100s", h + 345, h);
		else
			a->name = longname ? longname : xstrndup(h, 100);
		a->link = longlink ? longlink : xstrndup(h + 157, 100);
		size_t len = strlen(a->name);
		if (a->type == '5' && len > 1 && a->name[len - 1] == '/')
			a->name[len - 1] = 0;
		return true;
	}
}

/* Leaves the archive positioned at the first real member; false if there is none. */
static bool ar_meta(ar *a, pkg **out, char **info, char **files, char **install)
{
	if (!ar_next(a) || strcmp(a->name, ".PKGINFO") || a->type != '0')
		die("%s: not a quarry package", a->path);
	size_t n = a->size;
	*info = ar_text(a, 4 << 20);
	*out = pkg_parse(*info, n, a->path);
	if (!ar_next(a) || strcmp(a->name, ".FILES") || a->type != '0')
		die("%s: no file list", a->path);
	*files = ar_text(a, 512 << 20);
	*install = NULL;
	bool more = ar_next(a);
	if (more && !strcmp(a->name, ".INSTALL") && a->type == '0') {
		*install = ar_text(a, 100000);
		more = ar_next(a);
	}
	return more;
}

static void take_meta(pkg *p, pkg *q, char *info, char *files, char *install)
{
	p->info = info;
	p->files_text = xstrdup(files);
	p->files = manifest_parse(files, p->archive);
	p->install = install;
	/* The package's own metadata is what counts from here on. */
	p->conffile = q->conffile;
	for (size_t i = 0; i < p->conffile.n; i++) {
		entry *e = map_get(&p->files->index, p->conffile.v[i]);
		if (!e || e->type != 'f')
			die("%s: conffile /%s is not a file of the package", p->archive, p->conffile.v[i]);
	}
}

void archive_load_meta(pkg *p)
{
	char *info, *files, *install;
	pkg *q;
	if (p->files)
		return;
	ar *a = ar_open(p->archive);
	ar_meta(a, &q, &info, &files, &install);
	ar_close(a);
	if (strcmp(p->name, q->name) || strcmp(p->version, q->version))
		die("%s: contains %s %s, expected %s %s", p->archive, q->name, q->version, p->name, p->version);
	take_meta(p, q, info, files, install);
}

pkg *archive_open_local(const char *path)
{
	char *info, *files, *install;
	pkg *q;
	struct stat st;
	ar *a = ar_open(path);
	ar_meta(a, &q, &info, &files, &install);
	if (!fstat(a->fd, &st))
		q->csize = (uint64_t)st.st_size;
	ar_close(a);
	q->archive = xstrdup(path);
	take_meta(q, q, info, files, install);
	return q;
}

static char stage_prefix[40] = ".quarry~";

void stage_prefix_reset(void)
{
	strcpy(stage_prefix, ".quarry~");
}

const char *stage_prefix_get(void)
{
	return stage_prefix;
}

void stage_prefix_set(const char *s)
{
	if (strlen(s) != 25 || strncmp(s, ".quarry-", 8) || strspn(s + 8, "0123456789abcdef") != 16 || s[24] != '~')
		die("bad staging prefix in /" STATE_DIR "/journal");
	strcpy(stage_prefix, s);
}

void stage_prefix_new(void)
{
	uint64_t r;
	if (getrandom(&r, sizeof r, 0) != sizeof r)
		die("no random numbers: %s", strerror(errno));
	snprintf(stage_prefix, sizeof stage_prefix, ".quarry-%016llx~", (unsigned long long)r);
}

const char *stage_name(size_t i)
{
	static char n[2][64];
	static int k;
	k = !k;
	snprintf(n[k], sizeof n[k], "%s%zu", stage_prefix, i);
	return n[k];
}

/* Record directories touched before journal/plan exists, so recovery can undo them. */
static void note_staged_dir(char kind, const char *path, mode_t mode)
{
	char line[4200];
	int len = snprintf(line, sizeof line, "%c\t%s\t%04o\n", kind, path, (unsigned)mode);
	if (len < 0 || (size_t)len >= sizeof line)
		die("directory path is too long: %s", path);
	int fd = openat(state_fd, "journal/dirs", O_WRONLY | O_CREAT | O_APPEND | O_NOFOLLOW | O_CLOEXEC, 0644);
	if (fd < 0)
		die("cannot journal directory /%s: %s", path, strerror(errno));
	for (size_t off = 0; off < (size_t)len;) {
		ssize_t n = write(fd, line + off, (size_t)len - off);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			die("cannot journal directory /%s: %s", path, strerror(errno));
		off += (size_t)n;
	}
	if (close(fd))
		die("cannot journal directory /%s: %s", path, strerror(errno));
}

static void set_mode(int fd, const char *path, mode_t mode)
{
	/* chown clears setuid bits, so the mode comes last. */
	if (geteuid() == 0 && fchown(fd, 0, 0))
		die("cannot change the owner of /%s: %s", path, strerror(errno));
	if (fchmod(fd, mode))
		die("cannot change the mode of /%s: %s", path, strerror(errno));
}

static void stage_file(ar *a, const entry *e, int dir, const char *tmp)
{
	static uint8_t b[1 << 16];
	char hex[65];
	sha256_ctx c;
	int fd = openat(dir, tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		die("cannot create /%s: %s", e->path, strerror(errno));
	if (a->size != e->size)
		die("%s: %s does not match the file list", a->path, e->path);
	sha256_init(&c);
	while (a->left) {
		size_t k = a->left < sizeof b ? (size_t)a->left : sizeof b;
		if (ar_read(a, b, k) != k)
			die("%s: damaged package: truncated", a->path);
		a->left -= k;
		sha256_update(&c, b, k);
		for (size_t off = 0; off < k;) {
			ssize_t n = write(fd, b + off, k - off);
			if (n < 0 && errno != EINTR)
				die("cannot write /%s: %s", e->path, strerror(errno));
			if (n > 0)
				off += (size_t)n;
		}
	}
	sha256_final(&c, hex);
	if (strcmp(hex, e->sha256))
		die("%s: checksum of %s does not match the file list", a->path, e->path);
	set_mode(fd, e->path, e->mode);
	if (close(fd))
		die("cannot write /%s: %s", e->path, strerror(errno));
}

void archive_stage(pkg *p)
{
	char *info, *files, *install;
	const char *base;
	pkg *q;
	manifest *m = p->files, *old = NULL;
	bool *seen = xcalloc(m->n, sizeof *seen);
	size_t count = 0;
	ar *a = ar_open(p->archive);
	bool more = ar_meta(a, &q, &info, &files, &install);
	if (strcmp(files, p->files_text))
		die("%s changed while it was being installed", p->archive);
	pkg *cur = db_find(p->name);
	if (cur)
		old = db_files(cur);
	for (; more; more = ar_next(a)) {
		entry *e = map_get(&m->index, a->name);
		if (!e)
			die("%s: %s is not in the file list", a->path, a->name);
		size_t i = (size_t)(e - m->e);
		if (seen[i])
			die("%s: %s appears twice", a->path, a->name);
		seen[i] = true;
		count++;
		int dir = fs_parent(e->path, true, &base);
		if (dir < 0)
			die("cannot open the directory of /%s: %s", e->path, strerror(errno));
		if (a->type == '5' && e->type == 'd') {
			bool fresh = !mkdirat(dir, base, 0700);
			if (!fresh && errno != EEXIST)
				die("cannot create /%s: %s", e->path, strerror(errno));
			if (fresh)
				note_staged_dir('C', e->path, e->mode);
			entry *o = old ? map_get(&old->index, e->path) : NULL;
			/* Leave the mode of existing directories alone unless this package sets a new, special one. */
			if (fresh || (o ? o->mode != e->mode : e->mode != 0755)) {
				int fd = fs_open(e->path, O_RDONLY | O_DIRECTORY, 0);
				if (fd < 0)
					die("cannot open /%s: %s", e->path, strerror(errno));
				if (!fresh) {
					struct stat st;
					if (fstat(fd, &st))
						die("cannot stat /%s: %s", e->path, strerror(errno));
					mode_t old_mode = st.st_mode & 07777;
					if (old_mode != e->mode)
						note_staged_dir('M', e->path, old_mode);
				}
				set_mode(fd, e->path, e->mode);
				close(fd);
			}
			continue;
		}
		const char *tmp = stage_name(i);
		/* O_EXCL/linkat below refuse to reuse an existing path. */
		if (a->type == '0' && e->type == 'f') {
			stage_file(a, e, dir, tmp);
		} else if (a->type == '2' && e->type == 'l') {
			if (strcmp(a->link, e->target))
				die("%s: link %s does not match the file list", a->path, e->path);
			if (symlinkat(e->target, dir, tmp))
				die("cannot create /%s: %s", e->path, strerror(errno));
			if (geteuid() == 0 && fchownat(dir, tmp, 0, 0, AT_SYMLINK_NOFOLLOW))
				die("cannot change the owner of /%s: %s", e->path, strerror(errno));
		} else if (a->type == '1' && e->type == 'f') {
			entry *t = map_get(&m->index, a->link);
			if (!t || t->type != 'f' || !seen[t - m->e] || strcmp(t->sha256, e->sha256) || t->mode != e->mode)
				die("%s: bad hard link %s", a->path, e->path);
			int from = dup(dir); /* fs_parent may close the cached descriptor */
			int src = fs_parent(t->path, false, &base);
			if (from < 0 || src < 0 || linkat(src, stage_name((size_t)(t - m->e)), from, tmp, 0))
				die("cannot link /%s: %s", e->path, strerror(errno));
			close(from);
		} else
			die("%s: %s has the wrong type", a->path, e->path);
	}
	if (count != m->n)
		for (size_t i = 0; i < m->n; i++)
			if (!seen[i])
				die("%s: %s is listed but missing", a->path, m->e[i].path);
	ar_close(a);
}
