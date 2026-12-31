#include "quarry.h"
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __x86_64__
#include <cpuid.h>
#include <immintrin.h>
#endif

static bool color(int fd)
{
	static int c[3] = { -1, -1, -1 };
	if (c[fd] < 0)
		c[fd] = isatty(fd) && !getenv("NO_COLOR");
	return c[fd];
}

static void vmsg(FILE *f, const char *col, const char *label, const char *fmt, va_list ap)
{
	fflush(stdout);
	if (color(fileno(f)))
		fprintf(f, "%s%s\033[0m ", col, label);
	else
		fprintf(f, "%s ", label);
	vfprintf(f, fmt, ap);
	fputc('\n', f);
	fflush(f);
}

void (*on_die)(void);

void die(const char *fmt, ...)
{
	va_list ap;
	void (*last)(void) = on_die;
	va_start(ap, fmt);
	vmsg(stderr, "\033[1;31m", "error:", fmt, ap);
	va_end(ap);
	on_die = NULL;
	if (last)
		last();
	exit(1);
}

void warn(const char *fmt, ...)
{
	va_list ap;
	va_start(ap, fmt);
	vmsg(stderr, "\033[1;33m", "warning:", fmt, ap);
	va_end(ap);
}

void note(const char *fmt, ...)
{
	va_list ap;
	if (opt.quiet)
		return;
	va_start(ap, fmt);
	vmsg(stdout, "\033[1;34m", "::", fmt, ap);
	va_end(ap);
}

void progress(double percent, bool cancellable, const char *fmt, ...)
{
	va_list ap;
	if (!opt.porcelain)
		return;
	va_start(ap, fmt);
	printf("progress\t%.1f\t%d\t", percent, cancellable);
	vprintf(fmt, ap);
	putchar('\n');
	fflush(stdout);
	va_end(ap);
}

void *xrealloc(void *p, size_t n, size_t size)
{
	size_t total;
	if (__builtin_mul_overflow(n, size, &total) || !(p = realloc(p, total ? total : 1)))
		die("out of memory");
	return p;
}

void *xcalloc(size_t n, size_t size)
{
	void *p = calloc(n ? n : 1, size);
	if (!p)
		die("out of memory");
	return p;
}

char *xstrndup(const char *s, size_t n)
{
	char *p = strndup(s, n);
	if (!p)
		die("out of memory");
	return p;
}

char *xstrdup(const char *s)
{
	return xstrndup(s, strlen(s));
}

char *xasprintf(const char *fmt, ...)
{
	char *p;
	va_list ap;
	va_start(ap, fmt);
	if (vasprintf(&p, fmt, ap) < 0)
		die("out of memory");
	va_end(ap);
	return p;
}

bool starts(const char *s, const char *prefix)
{
	return strncmp(s, prefix, strlen(prefix)) == 0;
}

bool ends(const char *s, const char *suffix)
{
	size_t a = strlen(s), b = strlen(suffix);
	return a >= b && memcmp(s + a - b, suffix, b) == 0;
}

const char *human(uint64_t n)
{
	static char out[4][32];
	static int i;
	char *o = out[i++ % 4];
	if (n < 1024)
		snprintf(o, 32, "%llu B", (unsigned long long)n);
	else if (n < 1024 * 1024)
		snprintf(o, 32, "%.1f KiB", (double)n / 1024);
	else if (n < 1024ull * 1024 * 1024)
		snprintf(o, 32, "%.1f MiB", (double)n / 1048576);
	else
		snprintf(o, 32, "%.2f GiB", (double)n / 1073741824);
	return o;
}

void list_add(list *l, const char *s)
{
	if (l->n == l->cap)
		l->v = xrealloc(l->v, l->cap = l->cap ? l->cap * 2 : 8, sizeof *l->v);
	l->v[l->n++] = xstrdup(s);
}

bool list_has(const list *l, const char *s)
{
	for (size_t i = 0; i < l->n; i++)
		if (!strcmp(l->v[i], s))
			return true;
	return false;
}

void buf_add(buf *b, const void *data, size_t n)
{
	if (b->cap - b->n < n + 1) {
		size_t cap = b->cap ? b->cap : 256;
		while (cap - b->n < n + 1)
			cap *= 2;
		b->p = xrealloc(b->p, b->cap = cap, 1);
	}
	if (n)
		memcpy(b->p + b->n, data, n);
	b->n += n;
	b->p[b->n] = 0;
}

void buf_printf(buf *b, const char *fmt, ...)
{
	char *s;
	va_list ap;
	va_start(ap, fmt);
	int n = vasprintf(&s, fmt, ap);
	va_end(ap);
	if (n < 0)
		die("out of memory");
	buf_add(b, s, (size_t)n);
	free(s);
}

static size_t map_slot(const map *m, const char *key)
{
	uint64_t h = 14695981039346656037ull;
	for (const char *p = key; *p; p++)
		h = (h ^ (uint8_t)*p) * 1099511628211ull;
	size_t i = (h ^ h >> 32) & (m->cap - 1);
	while (m->e[i].key && strcmp(m->e[i].key, key))
		i = (i + 1) & (m->cap - 1);
	return i;
}

void *map_get(const map *m, const char *key)
{
	return m->cap ? m->e[map_slot(m, key)].val : NULL;
}

void map_set(map *m, const char *key, void *val)
{
	if ((m->n + 1) * 4 > m->cap * 3) {
		map big = { .cap = m->cap ? m->cap * 2 : 64 };
		big.e = xcalloc(big.cap, sizeof *big.e);
		for (size_t i = 0; i < m->cap; i++)
			if (m->e[i].key) {
				big.e[map_slot(&big, m->e[i].key)] = m->e[i];
				big.n++;
			}
		free(m->e);
		*m = big;
	}
	size_t i = map_slot(m, key);
	if (!m->e[i].key) {
		m->e[i].key = key;
		m->n++;
	}
	m->e[i].val = val;
}

/* --- SHA-256 (FIPS 180-4) --- */

static const uint32_t K[64] = {
	0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
	0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
	0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
	0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
	0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
	0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
	0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
	0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

#define ROR(x, n) ((x) >> (n) | (x) << (32 - (n)))

static void sha256_portable(uint32_t h[8], const uint8_t *p, size_t blocks)
{
	uint32_t w[64];
	for (; blocks--; p += 64) {
		for (int i = 0; i < 16; i++)
			w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
		for (int i = 16; i < 64; i++)
			w[i] = w[i - 16] + w[i - 7] + (ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ w[i - 15] >> 3) +
			       (ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ w[i - 2] >> 10);
		uint32_t s0 = h[0], s1 = h[1], s2 = h[2], s3 = h[3], s4 = h[4], s5 = h[5], s6 = h[6], s7 = h[7];
/* The variables change places from round to round instead of their values. */
#define ROUND(a, b, c, d, e, f, g, h, i) \
	h += (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + (g ^ (e & (f ^ g))) + K[i] + w[i]; \
	d += h; \
	h += (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) | (c & (a | b)))
		for (int i = 0; i < 64; i += 8) {
			ROUND(s0, s1, s2, s3, s4, s5, s6, s7, i);
			ROUND(s7, s0, s1, s2, s3, s4, s5, s6, i + 1);
			ROUND(s6, s7, s0, s1, s2, s3, s4, s5, i + 2);
			ROUND(s5, s6, s7, s0, s1, s2, s3, s4, i + 3);
			ROUND(s4, s5, s6, s7, s0, s1, s2, s3, i + 4);
			ROUND(s3, s4, s5, s6, s7, s0, s1, s2, i + 5);
			ROUND(s2, s3, s4, s5, s6, s7, s0, s1, i + 6);
			ROUND(s1, s2, s3, s4, s5, s6, s7, s0, i + 7);
		}
#undef ROUND
		h[0] += s0, h[1] += s1, h[2] += s2, h[3] += s3, h[4] += s4, h[5] += s5, h[6] += s6, h[7] += s7;
	}
}

#ifdef __x86_64__
/* The same with the SHA instructions, which most processors since about 2019 have. */
__attribute__((target("sha,sse4.1")))
static void sha256_x86(uint32_t h[8], const uint8_t *p, size_t blocks)
{
	const __m128i order = _mm_set_epi64x(0x0c0d0e0f08090a0b, 0x0405060700010203);
	__m128i t = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)h), 0xb1);
	__m128i s1 = _mm_shuffle_epi32(_mm_loadu_si128((const __m128i *)(h + 4)), 0x1b);
	__m128i s0 = _mm_alignr_epi8(t, s1, 8); /* a b e f; s1 has c d g h */
	s1 = _mm_blend_epi16(s1, t, 0xf0);
	for (; blocks--; p += 64) {
		__m128i a = s0, b = s1, w[4];
		for (int i = 0; i < 4; i++)
			w[i] = _mm_shuffle_epi8(_mm_loadu_si128((const __m128i *)(p + 16 * i)), order);
#pragma GCC unroll 16
		for (int i = 0; i < 16; i++) {
			__m128i k = _mm_add_epi32(w[i & 3], _mm_loadu_si128((const __m128i *)(K + 4 * i)));
			s1 = _mm_sha256rnds2_epu32(s1, s0, k);
			s0 = _mm_sha256rnds2_epu32(s0, s1, _mm_shuffle_epi32(k, 0x0e));
			w[i & 3] = _mm_sha256msg2_epu32(_mm_add_epi32(_mm_sha256msg1_epu32(w[i & 3], w[(i + 1) & 3]),
								      _mm_alignr_epi8(w[(i + 3) & 3], w[(i + 2) & 3], 4)), w[(i + 3) & 3]);
		}
		s0 = _mm_add_epi32(s0, a);
		s1 = _mm_add_epi32(s1, b);
	}
	t = _mm_shuffle_epi32(s0, 0x1b);
	s1 = _mm_shuffle_epi32(s1, 0xb1);
	_mm_storeu_si128((__m128i *)h, _mm_blend_epi16(t, s1, 0xf0));
	_mm_storeu_si128((__m128i *)(h + 4), _mm_alignr_epi8(s1, t, 8));
}

static bool has_sha(void)
{
	unsigned a, b, c, d;
#ifdef QUARRY_TEST
	if (getenv("QUARRY_PORTABLE_SHA"))
		return false;
#endif
	return __get_cpuid(1, &a, &b, &c, &d) && c & bit_SSSE3 && c & bit_SSE4_1 &&
	       __get_cpuid_count(7, 0, &a, &b, &c, &d) && b & bit_SHA;
}
#endif

static void sha256_blocks(uint32_t h[8], const uint8_t *p, size_t blocks)
{
#ifdef __x86_64__
	static int fast = -1;
	if (fast < 0)
		fast = has_sha();
	if (fast) {
		sha256_x86(h, p, blocks);
		return;
	}
#endif
	sha256_portable(h, p, blocks);
}

void sha256_init(sha256_ctx *c)
{
	*c = (sha256_ctx){ .h = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 } };
}

void sha256_update(sha256_ctx *c, const void *data, size_t n)
{
	const uint8_t *p = data;
	c->len += n;
	while (n) {
		if (!c->fill && n >= 64) {
			sha256_blocks(c->h, p, n / 64);
			p += n & ~(size_t)63;
			n &= 63;
			continue;
		}
		size_t k = 64 - c->fill < n ? 64 - c->fill : n;
		memcpy(c->block + c->fill, p, k);
		p += k;
		n -= k;
		if ((c->fill += k) == 64) {
			sha256_blocks(c->h, c->block, 1);
			c->fill = 0;
		}
	}
}

void sha256_final(sha256_ctx *c, char hex[65])
{
	uint64_t bits = c->len * 8;
	uint8_t pad[72] = { 0x80 };
	size_t n = (c->fill < 56 ? 56 : 120) - c->fill;
	for (int i = 0; i < 8; i++)
		pad[n + i] = (uint8_t)(bits >> (56 - 8 * i));
	sha256_update(c, pad, n + 8);
	for (int i = 0; i < 8; i++)
		snprintf(hex + 8 * i, 9, "%08x", c->h[i]);
}

int sha256_fd(int fd, char hex[65], uint64_t *size)
{
	static uint8_t b[1 << 16];
	sha256_ctx c;
	ssize_t n;
	sha256_init(&c);
	while ((n = read(fd, b, sizeof b)) != 0) {
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return -1;
		}
		sha256_update(&c, b, (size_t)n);
	}
	if (size)
		*size = c.len;
	sha256_final(&c, hex);
	return 0;
}
