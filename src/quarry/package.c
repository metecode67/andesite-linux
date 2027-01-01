#include "quarry.h"
#include <stdlib.h>
#include <string.h>

bool name_ok(const char *s)
{
	size_t n = strlen(s);
	return n && n < 100 && strchr("abcdefghijklmnopqrstuvwxyz0123456789", *s) &&
	       strspn(s, "abcdefghijklmnopqrstuvwxyz0123456789+._-") == n;
}

static bool version_ok(const char *s)
{
	size_t n = strlen(s);
	return n && n < 100 &&
	       strspn(s, "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+._~-") == n;
}

static uint64_t number(const char *s, const char *what)
{
	char *end;
	unsigned long long v = strtoull(s, &end, 10);
	if (!*s || *s == '-' || *end)
		die("%s: bad number '%s'", what, s);
	return v;
}

/* Parse "key = value" lines (.PKGINFO, an index block, or an installed record). */
pkg *pkg_parse(const char *text, size_t len, const char *what)
{
	pkg *p = xcalloc(1, sizeof *p);
	const char *end = text + len;
	while (text < end) {
		const char *nl = memchr(text, '\n', (size_t)(end - text));
		if (!nl)
			nl = end;
		char *line = xstrndup(text, (size_t)(nl - text));
		text = nl + 1;
		char *v = strstr(line, " = ");
		if (!v)
			continue;
		*v = 0;
		v += 3;
		for (char *c = v; *c; c++) /* no terminal escapes from package data; tabs separate the fields of app */
			if (((unsigned char)*c < 0x20 && *c != '\t') || *c == 0x7f)
				*c = '?';
		static const struct { const char *key; size_t off; } strs[] = {
			{ "name", offsetof(pkg, name) }, { "version", offsetof(pkg, version) },
			{ "arch", offsetof(pkg, arch) }, { "base", offsetof(pkg, base) },
			{ "summary", offsetof(pkg, summary) }, { "url", offsetof(pkg, url) },
			{ "license", offsetof(pkg, license) }, { "file", offsetof(pkg, file) },
			{ "sha256", offsetof(pkg, sha256) },
		}, lists[] = {
			{ "depend", offsetof(pkg, depend) }, { "provide", offsetof(pkg, provide) },
			{ "conflict", offsetof(pkg, conflict) }, { "replace", offsetof(pkg, replace) },
			{ "conffile", offsetof(pkg, conffile) }, { "soname", offsetof(pkg, soname) },
			{ "needs", offsetof(pkg, needs) }, { "command", offsetof(pkg, command) },
			{ "app", offsetof(pkg, app) },
		};
		for (size_t i = 0; i < sizeof strs / sizeof *strs; i++)
			if (!strcmp(line, strs[i].key))
				*(char **)((char *)p + strs[i].off) = v;
		for (size_t i = 0; i < sizeof lists / sizeof *lists; i++)
			if (!strcmp(line, lists[i].key)) {
				dep d;
				if (i < 4 && !dep_parse(v, &d))
					die("%s: bad dependency '%s'", what, v);
				list_add((list *)((char *)p + lists[i].off), i == 4 && *v == '/' ? v + 1 : v);
			}
		if (!strcmp(line, "size"))
			p->size = number(v, what);
		else if (!strcmp(line, "csize"))
			p->csize = number(v, what);
		else if (!strcmp(line, "reason"))
			p->explicit_ = !strcmp(v, "explicit");
		else if (!strcmp(line, "foreign"))
			p->foreign = true;
	}
	if (!p->name || !name_ok(p->name))
		die("%s: bad or missing package name", what);
	if (!p->version || !version_ok(p->version))
		die("%s: bad or missing version of %s", what, p->name);
	return p;
}

bool pkg_satisfies(const pkg *p, const dep *d)
{
	if (!strcmp(p->name, d->name) && ver_ok(p->version, d->op, d->ver))
		return true;
	for (size_t i = 0; i < p->provide.n; i++) {
		dep v;
		if (!dep_parse(p->provide.v[i], &v) || strcmp(v.name, d->name))
			continue;
		if (d->op == OP_ANY || (v.op == OP_EQ && ver_ok(v.ver, d->op, d->ver)))
			return true;
	}
	return false;
}

static bool is_hex64(const char *s)
{
	return strlen(s) == 64 && strspn(s, "0123456789abcdef") == 64;
}

/* type \t mode \t size \t sha256 \t path [\t target] */
manifest *manifest_parse(char *text, const char *what)
{
	manifest *m = xcalloc(1, sizeof *m);
	size_t lines = 0;
	for (const char *c = text; *c; c++)
		lines += *c == '\n';
	m->e = xcalloc(lines + 1, sizeof *m->e);
	for (char *line = text, *next; *line; line = next) {
		next = strchr(line, '\n');
		if (!next)
			die("%s: truncated file list", what);
		*next++ = 0;
		char *f[6] = { 0 };
		size_t n = 0;
		for (char *t = line; t && n < 6; n++) {
			f[n] = t;
			if ((t = strchr(t, '\t')))
				*t++ = 0;
		}
		if (n < 5 || strlen(f[0]) != 1 || !strchr("fdl", *f[0]))
			die("%s: malformed file list", what);
		entry *e = &m->e[m->n];
		char *end;
		e->type = *f[0];
		e->mode = (mode_t)strtoul(f[1], &end, 8);
		if (*end || e->mode > 07777)
			die("%s: malformed file list", what);
		e->size = number(f[2], what);
		e->sha256 = f[3];
		e->path = f[4];
		e->target = n == 6 ? f[5] : NULL;
		if (!path_ok(e->path))
			die("%s: unsafe path in file list: '%s'", what, e->path);
		if (e->type == 'f' && !is_hex64(e->sha256))
			die("%s: bad checksum for %s", what, e->path);
		if ((e->type == 'l') != (e->target != NULL) || (e->target && (!*e->target || strlen(e->target) > 4000)))
			die("%s: bad link %s", what, e->path);
		if (map_get(&m->index, e->path))
			die("%s: %s is listed twice", what, e->path);
		map_set(&m->index, e->path, e);
		m->n++;
	}
	/* Nothing may be installed through a link or file of the same package. */
	for (size_t i = 0; i < m->n; i++) {
		char *dir = xstrdup(m->e[i].path);
		for (char *s; (s = strrchr(dir, '/'));) {
			*s = 0;
			entry *up = map_get(&m->index, dir);
			if (up && up->type != 'd')
				die("%s: %s lies below %s, which is not a directory", what, m->e[i].path, dir);
			if (up)
				break; /* its own parents are checked with it */
		}
		free(dir);
	}
	return m;
}
