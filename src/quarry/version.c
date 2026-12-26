/* Version comparison. tools/lib/andesite.py implements the same algorithm. */
#include "quarry.h"
#include <ctype.h>
#include <string.h>

static bool prerelease(const char *s, size_t n)
{
	static const char *const words[] = { "alpha", "beta", "pre", "rc", "dev" };
	for (size_t i = 0; i < sizeof words / sizeof *words; i++)
		if (n >= strlen(words[i]) && !memcmp(s, words[i], strlen(words[i])))
			return true;
	return false;
}

static size_t skip(const char *s, size_t n)
{
	size_t i = 0;
	while (i < n && strchr("._+", s[i]))
		i++;
	return i;
}

static size_t run(const char *s, size_t n, bool digits)
{
	size_t i = 0;
	while (i < n && (digits ? isdigit((unsigned char)s[i]) : isalpha((unsigned char)s[i])))
		i++;
	return i;
}

static int part(const char *a, size_t na, const char *b, size_t nb)
{
	for (;;) {
		size_t k = skip(a, na);
		a += k, na -= k;
		k = skip(b, nb);
		b += k, nb -= k;
		bool ta = na && *a == '~', tb = nb && *b == '~';
		if (ta != tb)
			return ta ? -1 : 1; /* ~ sorts before everything, even the end */
		if (ta) {
			a++, na--, b++, nb--;
			continue;
		}
		if (!na || !nb)
			break;
		bool digits = isdigit((unsigned char)*a);
		size_t x = run(a, na, digits), y = run(b, nb, digits);
		if (!x)
			return 0; /* not a valid version; nothing sensible to say */
		if (!y)
			return digits ? 1 : -1; /* numbers are newer than letters */
		const char *p = a, *q = b;
		size_t np = x, nq = y;
		if (digits) {
			while (np > 1 && *p == '0')
				p++, np--;
			while (nq > 1 && *q == '0')
				q++, nq--;
			if (np != nq)
				return np > nq ? 1 : -1;
		}
		int c = memcmp(p, q, np < nq ? np : nq);
		if (c || np != nq)
			return c ? (c > 0 ? 1 : -1) : np > nq ? 1 : -1;
		a += x, na -= x, b += y, nb -= y;
	}
	if (!na && !nb)
		return 0;
	/* 1.0.1 > 1.0, but 1.0rc1 < 1.0 */
	int sign = na ? 1 : -1;
	return prerelease(na ? a : b, na ? na : nb) ? -sign : sign;
}

int vercmp(const char *a, const char *b)
{
	size_t na = strcspn(a, "-"), nb = strcspn(b, "-");
	int c = part(a, na, b, nb);
	if (c || !a[na] || !b[nb]) /* a missing release matches any release */
		return c;
	return part(a + na + 1, strlen(a + na + 1), b + nb + 1, strlen(b + nb + 1));
}

bool ver_ok(const char *have, int op, const char *want)
{
	int c = op == OP_ANY ? 0 : vercmp(have, want);
	switch (op) {
	case OP_EQ: return c == 0;
	case OP_GE: return c >= 0;
	case OP_LE: return c <= 0;
	case OP_GT: return c > 0;
	case OP_LT: return c < 0;
	}
	return true;
}

bool dep_parse(const char *s, dep *d)
{
	size_t n = strcspn(s, "<>=");
	if (!n || n >= sizeof d->name || strlen(s) - n >= sizeof d->ver)
		return false;
	memcpy(d->name, s, n);
	d->name[n] = 0;
	d->ver[0] = 0;
	d->op = OP_ANY;
	s += n;
	if (!*s)
		return name_ok(d->name);
	if (!strncmp(s, ">=", 2))
		d->op = OP_GE, s += 2;
	else if (!strncmp(s, "<=", 2))
		d->op = OP_LE, s += 2;
	else
		d->op = *s == '>' ? OP_GT : *s == '<' ? OP_LT : OP_EQ, s++;
	strcpy(d->ver, s);
	return *s && !strpbrk(s, "<>= ") && name_ok(d->name);
}
