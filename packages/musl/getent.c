/* getent: query the name service databases that musl implements.
 * Part of Andesite Linux, MIT licence. */
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <grp.h>
#include <netdb.h>
#include <pwd.h>
#include <shadow.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>

#ifndef SERVICES_FILE
#define SERVICES_FILE "/etc/services"
#endif

enum { OK = 0, USAGE = 1, NOTFOUND = 2, NOENUM = 3 };

static int number(const char *s, unsigned long *n)
{
	char *end;
	if (*s < '0' || *s > '9') return 0;
	errno = 0;
	*n = strtoul(s, &end, 10);
	return !*end && !errno && *n <= 0xffffffffUL;
}

static void put_passwd(const struct passwd *p)
{
	printf("%s:%s:%u:%u:%s:%s:%s\n", p->pw_name, p->pw_passwd, p->pw_uid,
	       p->pw_gid, p->pw_gecos, p->pw_dir, p->pw_shell);
}

static int passwd(int n, char **k)
{
	struct passwd *p;
	unsigned long id;
	int rc = OK;
	if (!n) while ((p = getpwent())) put_passwd(p);
	for (; n; n--, k++) {
		p = number(*k, &id) ? getpwuid(id) : getpwnam(*k);
		if (p) put_passwd(p); else rc = NOTFOUND;
	}
	return rc;
}

static void put_group(const struct group *g)
{
	printf("%s:%s:%u:", g->gr_name, g->gr_passwd, g->gr_gid);
	for (char **m = g->gr_mem; *m; m++) printf("%s%s", m == g->gr_mem ? "" : ",", *m);
	putchar('\n');
}

static int group(int n, char **k)
{
	struct group *g;
	unsigned long id;
	int rc = OK;
	if (!n) while ((g = getgrent())) put_group(g);
	for (; n; n--, k++) {
		g = number(*k, &id) ? getgrgid(id) : getgrnam(*k);
		if (g) put_group(g); else rc = NOTFOUND;
	}
	return rc;
}

static int shadow(int n, char **k)
{
	int rc = OK;
	if (!n) {
		FILE *f = fopen("/etc/shadow", "re");
		struct spwd *s;
		if (!f) return NOTFOUND;
		while ((s = fgetspent(f))) putspent(s, stdout);
		fclose(f);
	}
	for (; n; n--, k++) {
		struct spwd *s = getspnam(*k);
		if (s) putspent(s, stdout); else rc = NOTFOUND;
	}
	return rc;
}

/* Print a database file without comments, for enumeration. */
static int dump(const char *file)
{
	char *line = 0;
	size_t cap = 0;
	FILE *f = fopen(file, "re");
	if (!f) return NOTFOUND;
	while (getline(&line, &cap, f) >= 0) {
		line[strcspn(line, "#\n")] = 0;
		if (line[strspn(line, " \t")]) puts(line);
	}
	free(line);
	fclose(f);
	return OK;
}

static int lookup(int n, char **k, int family, int all)
{
	int rc = OK;
	if (!n) return dump("/etc/hosts");
	for (; n; n--, k++) {
		struct addrinfo hint = { .ai_family = family, .ai_flags = AI_CANONNAME }, *res, *a;
		char addr[INET6_ADDRSTRLEN];
		unsigned char raw[16];
		int found = 0;
		int numeric = inet_pton(AF_INET, *k, raw) == 1 || inet_pton(AF_INET6, *k, raw) == 1;
		if (!all) hint.ai_socktype = SOCK_STREAM;
		if (getaddrinfo(*k, 0, &hint, &res)) { rc = NOTFOUND; continue; }
		if (numeric && !all) {
			char host[NI_MAXHOST];
			if (getnameinfo(res->ai_addr, res->ai_addrlen, host, sizeof host, 0, 0, NI_NAMEREQD))
				rc = NOTFOUND;
			else
				printf("%-15s %s\n", *k, host);
			freeaddrinfo(res);
			continue;
		}
		for (a = res; a; a = a->ai_next) {
			const char *name = res->ai_canonname ? res->ai_canonname : *k;
			if (getnameinfo(a->ai_addr, a->ai_addrlen, addr, sizeof addr, 0, 0, NI_NUMERICHOST)) continue;
			if (all)
				printf("%-15s %-6s %s\n", addr, a->ai_socktype == SOCK_STREAM ? "STREAM" :
				       a->ai_socktype == SOCK_DGRAM ? "DGRAM" : "RAW", found ? "" : name);
			else
				printf("%-15s %s\n", addr, name);
			found = 1;
		}
		freeaddrinfo(res);
		if (!found) rc = NOTFOUND;
	}
	return rc;
}

static int hosts(int n, char **k) { return lookup(n, k, AF_UNSPEC, 0); }
static int ahosts(int n, char **k) { return lookup(n, k, AF_UNSPEC, 1); }
static int ahostsv4(int n, char **k) { return lookup(n, k, AF_INET, 1); }
static int ahostsv6(int n, char **k) { return lookup(n, k, AF_INET6, 1); }

struct service_entry {
	char *name;
	int port;
	char *proto;
	char *aliases[62];
	size_t naliases;
};

static int parse_service_line(char *line, struct service_entry *e)
{
	char *tok[64];
	size_t n = 0;
	line[strcspn(line, "#\n")] = 0;
	for (char *p = line; *p && n < sizeof tok / sizeof *tok; ) {
		while (*p && isspace((unsigned char)*p)) p++;
		if (!*p) break;
		tok[n++] = p;
		while (*p && !isspace((unsigned char)*p)) p++;
		if (*p) *p++ = 0;
	}
	if (n < 2) return 0;
	char *slash = strchr(tok[1], '/');
	if (!slash) return 0;
	*slash++ = 0;
	char *end;
	unsigned long port = strtoul(tok[1], &end, 10);
	if (end == tok[1] || *end || port > 65535) return 0;
	e->name = tok[0];
	e->port = port;
	e->proto = slash;
	e->naliases = 0;
	for (size_t i = 2; i < n; i++)
		e->aliases[e->naliases++] = tok[i];
	return 1;
}

static void put_service_entry(const struct service_entry *e)
{
	printf("%-21s %d/%s", e->name, e->port, e->proto);
	for (size_t i = 0; i < e->naliases; i++) {
		int dup = !strcmp(e->aliases[i], e->name);
		for (size_t j = 0; j < i && !dup; j++)
			if (!strcmp(e->aliases[i], e->aliases[j])) dup = 1;
		if (!dup) printf(" %s", e->aliases[i]);
	}
	putchar('\n');
}

static int dump_services(void)
{
	char *line = 0;
	size_t cap = 0;
	FILE *f = fopen(SERVICES_FILE, "re");
	if (!f) return NOTFOUND;
	while (getline(&line, &cap, f) >= 0) {
		struct service_entry e;
		if (parse_service_line(line, &e)) put_service_entry(&e);
	}
	free(line);
	fclose(f);
	return OK;
}

/* Print a service with its aliases. musl fills s_aliases with just s_name,
 * so when no other alias came from the library, take the canonical name and
 * aliases from the services file for the same port and protocol. */
static void put_service(const struct servent *s)
{
	int port = ntohs(s->s_port);
	int have_alias = 0;
	for (char **a = s->s_aliases; a && *a; a++)
		if (strcmp(*a, s->s_name)) have_alias = 1;
	if (have_alias) {
		printf("%-21s %d/%s", s->s_name, port, s->s_proto);
		const char *seen[64];
		size_t nseen = 0;
		seen[nseen++] = s->s_name;
		for (char **a = s->s_aliases; a && *a; a++) {
			int dup = 0;
			for (size_t i = 0; i < nseen && !dup; i++)
				if (!strcmp(seen[i], *a)) dup = 1;
			if (dup) continue;
			printf(" %s", *a);
			if (nseen < sizeof seen / sizeof *seen) seen[nseen++] = *a;
		}
		putchar('\n');
		return;
	}

	char *line = 0, *best = 0;
	size_t cap = 0;
	FILE *f = fopen(SERVICES_FILE, "re");
	if (f) {
		while (getline(&line, &cap, f) >= 0) {
			char *copy = strdup(line);
			if (!copy) break;
			struct service_entry e;
			if (!parse_service_line(line, &e) || e.port != port ||
			    strcmp(e.proto, s->s_proto)) {
				free(copy);
				continue;
			}
			int named = !strcmp(e.name, s->s_name);
			for (size_t i = 0; i < e.naliases && !named; i++)
				if (!strcmp(e.aliases[i], s->s_name)) named = 1;
			if (named) {
				free(best);
				best = copy;
				break;
			}
			if (!best) best = copy;
			else free(copy);
		}
		free(line);
		fclose(f);
	}
	if (best) {
		struct service_entry e;
		if (parse_service_line(best, &e)) put_service_entry(&e);
		else printf("%-21s %d/%s\n", s->s_name, port, s->s_proto);
		free(best);
		return;
	}
	printf("%-21s %d/%s\n", s->s_name, port, s->s_proto);
}

static int services(int n, char **k)
{
	static const char *const protos[] = { "tcp", "udp" };
	int rc = OK;
	if (!n) return dump_services();
	for (; n; n--, k++) {
		char *proto = strchr(*k, '/');
		unsigned long port;
		int found = 0;
		if (proto) *proto++ = 0;
		for (int i = 0; i < 2 && !found; i++) {
			struct servent *s;
			if (proto && strcmp(proto, protos[i])) continue;
			s = number(*k, &port) && port < 65536 ? getservbyport(htons(port), protos[i])
			                                      : getservbyname(*k, protos[i]);
			if (!s) continue;
			put_service(s);
			found = 1;
		}
		if (!found) rc = NOTFOUND;
	}
	return rc;
}

static int protocols(int n, char **k)
{
	struct protoent *p;
	unsigned long num;
	int rc = OK;
	if (!n) while ((p = getprotoent())) printf("%-21s %d %s\n", p->p_name, p->p_proto, *p->p_aliases ? *p->p_aliases : "");
	for (; n; n--, k++) {
		p = number(*k, &num) ? getprotobynumber(num) : getprotobyname(*k);
		if (p) printf("%-21s %d %s\n", p->p_name, p->p_proto, *p->p_aliases ? *p->p_aliases : "");
		else rc = NOTFOUND;
	}
	return rc;
}

static int networks(int n, char **k) { (void)k; return n ? NOTFOUND : dump("/etc/networks"); }

static const struct { const char *name; int (*fn)(int, char **); } db[] = {
	{ "passwd", passwd }, { "group", group }, { "shadow", shadow },
	{ "hosts", hosts }, { "ahosts", ahosts }, { "ahostsv4", ahostsv4 }, { "ahostsv6", ahostsv6 },
	{ "services", services }, { "protocols", protocols }, { "networks", networks },
};

int main(int argc, char **argv)
{
	int i = 1;
	if (i < argc && !strcmp(argv[i], "--")) i++;
	if (i >= argc || argv[i][0] == '-') {
		FILE *out = i < argc && !strcmp(argv[i], "--help") ? stdout : stderr;
		fprintf(out, "usage: getent database [key...]\ndatabases:");
		for (size_t d = 0; d < sizeof db / sizeof *db; d++) fprintf(out, " %s", db[d].name);
		fputc('\n', out);
		return out == stdout ? OK : USAGE;
	}
	for (size_t d = 0; d < sizeof db / sizeof *db; d++)
		if (!strcmp(argv[i], db[d].name)) {
			int rc = db[d].fn(argc - i - 1, argv + i + 1);
			return fflush(stdout) || ferror(stdout) ? NOENUM : rc;
		}
	fprintf(stderr, "getent: unknown database: %s\n", argv[i]);
	return USAGE;
}
