/* Working out what a request means for the whole system.
 *
 * `final` is the set of packages the system will have. It starts as the
 * installed set; requested packages go in, and then missing dependencies,
 * broken reverse dependencies and replacements are fixed until nothing changes.
 * There is one candidate version per package, so no search is needed. */
#include "quarry.h"
#include <stdlib.h>
#include <string.h>

typedef struct { pkg **v; size_t n; map by_name; } set;

static set final;
static map why; /* name of a removed package -> the package replacing it */
static map all_sonames; /* sonames provided by the installed packages */

static void set_put(set *s, pkg *p)
{
	for (size_t i = 0; i < s->n; i++)
		if (!strcmp(s->v[i]->name, p->name)) {
			s->v[i] = p;
			map_set(&s->by_name, p->name, p);
			return;
		}
	s->v = xrealloc(s->v, s->n + 1, sizeof *s->v);
	s->v[s->n++] = p;
	map_set(&s->by_name, p->name, p);
}

static void set_drop(set *s, const pkg *p)
{
	for (size_t i = 0; i < s->n; i++)
		if (s->v[i] == p) {
			memmove(s->v + i, s->v + i + 1, (s->n - i - 1) * sizeof *s->v);
			s->n--;
			map_set(&s->by_name, p->name, NULL);
			return;
		}
}

static pkg *set_find(const set *s, const dep *d)
{
	pkg *p = map_get(&s->by_name, d->name);
	if (p && pkg_satisfies(p, d))
		return p;
	for (size_t i = 0; i < s->n; i++)
		if (s->v[i]->provide.n && pkg_satisfies(s->v[i], d))
			return s->v[i];
	return NULL;
}

static void final_init(void)
{
	final = (set){ 0 };
	why = all_sonames = (map){ 0 };
	for (size_t i = 0; i < ninstalled; i++) {
		set_put(&final, installed[i]);
		for (size_t j = 0; j < installed[i]->soname.n; j++)
			map_set(&all_sonames, installed[i]->soname.v[j], installed[i]);
	}
}

static bool replaces(const pkg *p, const pkg *old)
{
	for (size_t i = 0; i < p->replace.n; i++) {
		dep d;
		if (dep_parse(p->replace.v[i], &d) && !strcmp(d.name, old->name) && ver_ok(old->version, d.op, d.ver))
			return true;
	}
	return false;
}

static bool conflicts(const pkg *a, const pkg *b, const char **with)
{
	for (size_t i = 0; i < a->conflict.n; i++) {
		dep d;
		if (dep_parse(a->conflict.v[i], &d) && pkg_satisfies(b, &d)) {
			*with = a->conflict.v[i];
			return true;
		}
	}
	return false;
}

static int by_name(const void *a, const void *b)
{
	return strcmp((*(pkg *const *)a)->name, (*(pkg *const *)b)->name);
}

/* The package to install for a dependency. */
static pkg *candidate(const dep *d, const char *wanted_by)
{
	/* As in queries and upgrades, a later repository cannot override the
	 * first copy of a package, even for a versioned request. */
	pkg *named = repo_find(d->name);
	if (named && ver_ok(named->version, d->op, d->ver))
		return named;
	pkg **c = NULL;
	size_t n = 0;
	for (size_t i = 0; i < nrepos; i++)
		for (size_t j = 0; j < repos[i].npkgs; j++) {
			pkg *p = repos[i].pkgs[j];
			if (!p->provide.n || !pkg_satisfies(p, d) || repo_find(p->name) != p)
				continue;
			c = xrealloc(c, n + 1, sizeof *c);
			c[n++] = p;
		}
	if (!n)
		return NULL;
	qsort(c, n, sizeof *c, by_name);
	if (n > 1) {
		buf b = { 0 };
		for (size_t i = 0; i < n; i++)
			buf_printf(&b, " %s", c[i]->name);
		note("%s%s%s is provided by:%s; choosing %s", d->name, wanted_by ? " for " : "",
		     wanted_by ? wanted_by : "", b.p, c[0]->name);
	}
	return c[0];
}

static bool select_pkg(pkg *p)
{
	pkg *cur = map_get(&final.by_name, p->name);
	if (cur == p)
		return false;
	if (cur && !cur->installed)
		return false; /* already chosen; a second version cannot be */
	set_put(&final, p);
	return true;
}

static void show_missing(const pkg *p, const char *need)
{
	die("%s %s needs %s, which %s", p->name, p->version, need,
	    p->installed ? "this operation would take away; no fitting upgrade is available" : "is not available in any repository");
}

/* One round of repairs; true if something changed. */
static bool settle(void)
{
	for (size_t i = 0; i < final.n; i++) {
		pkg *p = final.v[i];
		if (p->installed)
			continue;
		for (size_t j = 0; p->replace.n && j < final.n; j++) {
			pkg *q = final.v[j];
			if (q != p && q->installed && replaces(p, q)) {
				if (q->explicit_)
					p->explicit_ = true;
				map_set(&why, q->name, p);
				q->successor = p;
				set_drop(&final, q);
				return true;
			}
		}
	}
	for (size_t i = 0; i < final.n; i++) {
		pkg *p = final.v[i];
		for (size_t j = 0; j < p->depend.n; j++) {
			dep d;
			dep_parse(p->depend.v[j], &d);
			if (set_find(&final, &d))
				continue;
			if (p->installed) {
				bool was = false;
				for (size_t k = 0; k < ninstalled && !was; k++)
					was = pkg_satisfies(installed[k], &d);
				if (!was)
					continue; /* already broken before; not our business */
				pkg *up = repo_find(p->name); /* a newer version may have moved on */
				if (up && strcmp(up->version, p->version) && !map_get(&why, p->name) && select_pkg(up)) {
					up->explicit_ = p->explicit_;
					return true;
				}
			}
			pkg *c = candidate(&d, p->name);
			if (c && map_get(&why, c->name))
				die("%s needs %s, but %s replaces that and does not provide it", p->name, p->depend.v[j],
				    ((pkg *)map_get(&why, c->name))->name);
			if (!c || !select_pkg(c))
				show_missing(p, p->depend.v[j]);
			if (db_find(c->name))
				c->explicit_ = db_find(c->name)->explicit_;
			return true;
		}
	}
	return false;
}

static void check_conflicts(void)
{
	const char *with;
	for (size_t i = 0; i < final.n; i++)
		for (size_t j = 0; j < final.n; j++) {
			pkg *a = final.v[i], *b = final.v[j];
			if (a == b || (a->installed && b->installed) || !conflicts(a, b, &with))
				continue;
			pkg *old = a->installed ? a : b->installed ? b : NULL;
			die("%s %s conflicts with %s %s%s%s", a->name, a->version, b->name, b->version,
			    old ? "; remove it first: quarry remove " : "", old ? old->name : "");
		}
}

/* Depth first, so that dependencies come before their dependents. */
static void visit(const set *s, pkg *p, pkg ***out, size_t *n, bool (*want)(const pkg *))
{
	if (p->mark)
		return;
	p->mark = 1;
	for (size_t i = 0; i < p->depend.n; i++) {
		dep d;
		dep_parse(p->depend.v[i], &d);
		pkg *q = set_find(s, &d);
		if (q)
			visit(s, q, out, n, want);
	}
	if (want(p)) {
		*out = xrealloc(*out, *n + 1, sizeof **out);
		(*out)[(*n)++] = p;
	}
}

static bool is_new(const pkg *p)
{
	return !p->installed;
}

static bool is_leaving(const pkg *p)
{
	return !map_get(&final.by_name, p->name);
}

static plan make_plan(void)
{
	plan t = { 0 };
	set old = { 0 };
	for (size_t i = 0; i < ninstalled; i++)
		set_put(&old, installed[i]);
	if (final.n)
		qsort(final.v, final.n, sizeof *final.v, by_name); /* the same request gives the same order */
	for (size_t i = 0; i < final.n; i++)
		final.v[i]->mark = 0;
	for (size_t i = 0; i < old.n; i++)
		old.v[i]->mark = 0;
	for (size_t i = 0; i < final.n; i++)
		visit(&final, final.v[i], &t.add, &t.nadd, is_new);
	for (size_t i = 0; i < old.n; i++)
		old.v[i]->mark = 0;
	for (size_t i = 0; i < old.n; i++)
		visit(&old, old.v[i], &t.del, &t.ndel, is_leaving);
	for (size_t i = 0; i < t.ndel / 2; i++) {
		pkg *x = t.del[i];
		t.del[i] = t.del[t.ndel - 1 - i];
		t.del[t.ndel - 1 - i] = x;
	}
	return t;
}

static pkg *newer(const pkg *p)
{
	pkg *up = repo_find(p->name);
	return up && vercmp(up->version, p->version) > 0 ? up : NULL;
}

static bool keep_all(const pkg *p)
{
	(void)p;
	return true;
}

/* A dependency can satisfy the package name but be too old for a new
 * binary. The builder also counts libraries from indirect dependencies. */
static pkg *library_upgrade(pkg *p, const char *so)
{
	pkg **deps = NULL, *up = NULL;
	size_t n = 0;
	visit(&final, p, &deps, &n, keep_all);
	for (size_t i = 0; i < n; i++) {
		pkg *q = deps[i];
		q->mark = 0;
		if (!q->installed || up)
			continue;
		pkg *c = newer(q);
		if (c && list_has(&c->soname, so))
			up = c;
	}
	free(deps);
	return up;
}

static bool settle_libraries(void)
{
	bool changing = false;
	for (size_t i = 0; i < final.n; i++)
		changing |= !final.v[i]->installed;
	if (!changing)
		return false;

	map provided = { 0 };
	for (size_t i = 0; i < final.n; i++)
		for (size_t j = 0; j < final.v[i]->soname.n; j++)
			map_set(&provided, final.v[i]->soname.v[j], final.v[i]);

	pkg *blocked = NULL;
	const char *missing = NULL;
	for (size_t i = 0; i < final.n; i++) {
		pkg *p = final.v[i];
		for (size_t j = 0; j < p->needs.n; j++) {
			const char *so = p->needs.v[j];
			if (map_get(&provided, so) || (p->installed && !map_get(&all_sonames, so)))
				continue;
			pkg *up = p->installed ? newer(p) : library_upgrade(p, so);
			if (up && !list_has(&up->needs, so) && select_pkg(up)) {
				up->explicit_ = db_find(up->name)->explicit_;
				free(provided.e);
				return true;
			}
			/* Another upgrade in this round may still supply it. */
			blocked = p;
			missing = so;
		}
	}
	free(provided.e);
	if (blocked)
		die("%s %s needs %s, which would be missing after this operation", blocked->name, blocked->version, missing);
	return false;
}

static plan finish(void)
{
	while (settle() || settle_libraries())
		;
	check_conflicts();
	return make_plan();
}

plan resolve_install(const list *targets)
{
	final_init();
	list requested = { 0 };
	for (size_t i = 0; i < targets->n; i++) {
		const char *t = targets->v[i];
		pkg *p;
		if (ends(t, ".qpk")) {
			p = archive_open_local(t);
			note("%s is a local file; its origin is not verified", t);
			pkg *cur = map_get(&final.by_name, p->name);
			if (cur && !cur->installed)
				die("%s was requested twice", p->name);
		} else {
			dep d;
			if (!dep_parse(t, &d))
				die("'%s' is not a package name", t);
			pkg *have = db_find(d.name);
			p = candidate(&d, NULL);
			if (have && pkg_satisfies(have, &d) && (!p || (vercmp(p->version, have->version) <= 0 && !opt.reinstall))) {
				note("%s %s is already installed", have->name, have->version);
				if (!have->explicit_ && !list_has(&requested, have->name))
					list_add(&requested, have->name);
				continue;
			}
			if (!p) {
				pkg *any = repo_find(d.name);
				if (any)
					die("%s: only version %s is available", t, any->version);
				die("no package named '%s' (try 'quarry search %s', or 'quarry sync')", d.name, d.name);
			}
			if (opt.reinstall && have && !vercmp(p->version, have->version)) {
				p->explicit_ = have->explicit_;
				select_pkg(p);
				continue;
			}
		}
		p->explicit_ = true;
		select_pkg(p);
	}
	/* Resolving the rest of the request can still fail, upgrade or replace
	 * an already installed dependency. Leave disk changes to the transaction. */
	plan t = finish();
	/* Pulling in a newer library can invalidate a version the installed
	 * package satisfied when we first read the request. */
	for (size_t i = 0; i < targets->n; i++) {
		const char *arg = targets->v[i];
		dep d;
		if (!ends(arg, ".qpk") && dep_parse(arg, &d) && d.op != OP_ANY && !set_find(&final, &d))
			die("cannot satisfy %s together with the other requests", arg);
	}
	for (size_t i = 0; i < requested.n; i++) {
		pkg *p = map_get(&final.by_name, requested.v[i]);
		if (!p)
			p = map_get(&why, requested.v[i]);
		if (p && p->installed)
			list_add(&t.promote, p->name);
		else if (p)
			p->explicit_ = true;
	}
	return t;
}

plan resolve_upgrade(const list *names)
{
	final_init();
	for (size_t i = 0; i < names->n; i++)
		if (!db_find(names->v[i]))
			die("%s is not installed", names->v[i]);
	for (size_t i = 0; i < ninstalled; i++) {
		pkg *p = installed[i];
		if (names->n && !list_has(names, p->name))
			continue;
		pkg *up = newer(p);
		if (up) {
			up->explicit_ = p->explicit_;
			select_pkg(up);
		}
		for (size_t r = 0; r < nrepos; r++)
			for (size_t j = 0; j < repos[r].npkgs; j++) {
				pkg *q = repos[r].pkgs[j];
				if (q->replace.n && strcmp(q->name, p->name) && replaces(q, p) && repo_find(q->name) == q && !db_find(q->name)) {
					q->explicit_ |= p->explicit_;
					select_pkg(q);
				}
			}
	}
	return finish();
}

/* What the explicitly installed packages of a set, and those of `also`, need; themselves included. */
static set needed(set *s, const set *also)
{
	set out = { 0 };
	pkg **v = NULL;
	size_t n = 0;
	for (size_t i = 0; i < s->n; i++)
		s->v[i]->mark = 0;
	for (size_t i = 0; i < s->n; i++)
		if (s->v[i]->explicit_ || (also && map_get(&also->by_name, s->v[i]->name)))
			visit(s, s->v[i], &v, &n, keep_all);
	for (size_t i = 0; i < n; i++)
		set_put(&out, v[i]);
	return out;
}

/* Take out dependencies that were needed until now. Older orphans stay, with what they need. */
static void drop_orphans(void)
{
	set all = { 0 }, old = { 0 };
	for (size_t i = 0; i < ninstalled; i++)
		set_put(&all, installed[i]);
	set before = needed(&all, NULL);
	for (size_t i = 0; i < ninstalled; i++)
		if (!map_get(&before.by_name, installed[i]->name))
			set_put(&old, installed[i]);
	set after = needed(&final, &old);
	for (size_t i = 0; i < before.n; i++)
		if (!before.v[i]->explicit_ && !map_get(&after.by_name, before.v[i]->name))
			set_drop(&final, before.v[i]);
}

plan resolve_remove(const list *names)
{
	final_init();
	for (size_t i = 0; i < names->n; i++) {
		pkg *p = db_find(names->v[i]);
		if (!p && list_has(&removed_late, names->v[i]))
			continue;
		if (!p)
			die("%s is not installed", names->v[i]);
		set_drop(&final, p);
	}
	/* Before the check: a program and its data may need each other, and the one that was not asked
	 * for goes as well unless something else needs it. */
	if (opt.autoremove)
		drop_orphans();
	for (bool again = true; again;) {
		again = false;
		buf b = { 0 };
		for (size_t i = 0; i < final.n && !again; i++) {
			pkg *p = final.v[i];
			for (size_t j = 0; j < p->depend.n; j++) {
				dep d;
				dep_parse(p->depend.v[j], &d);
				bool was = false;
				if (set_find(&final, &d))
					continue;
				for (size_t k = 0; k < ninstalled && !was; k++)
					was = pkg_satisfies(installed[k], &d);
				if (!was)
					continue;
				if (opt.cascade) {
					set_drop(&final, p);
					again = true;
				} else
					buf_printf(&b, "%s%s needs %s", b.n ? ", " : "", p->name, p->depend.v[j]);
				break;
			}
		}
		if (b.n)
			die("cannot remove: %s%s", b.p, opt.porcelain ? "" : " (--cascade removes these too)");
	}
	if (opt.autoremove && opt.cascade)
		drop_orphans();
	return make_plan();
}

plan resolve_autoremove(void)
{
	final_init();
	final = needed(&final, NULL);
	return make_plan();
}
