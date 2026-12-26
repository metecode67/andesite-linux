/* Ed25519 (RFC 8032) signatures, through the vendored Monocypher. */
#include "quarry.h"
#include "vendor/monocypher-ed25519.h"
#include "vendor/monocypher.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <unistd.h>

#define PUB_MAGIC "quarry-public-key-1 "
#define SEC_MAGIC "quarry-secret-key-1 "
#define SIG_MAGIC "quarry-signature-1 "

static struct key { uint8_t pk[32]; char *name; } *keys;
static size_t nkeys;

static bool unhex(const char *s, uint8_t *out, size_t n)
{
	for (size_t i = 0; i < 2 * n; i++) {
		int v = s[i] >= '0' && s[i] <= '9' ? s[i] - '0' : s[i] >= 'a' && s[i] <= 'f' ? s[i] - 'a' + 10 : -1;
		if (v < 0)
			return false;
		out[i / 2] = (uint8_t)(i % 2 ? out[i / 2] | v : v << 4);
	}
	return !s[2 * n] || s[2 * n] == '\n' || s[2 * n] == ' ';
}

static char *hex(const uint8_t *p, size_t n)
{
	char *s = xcalloc(2 * n + 1, 1);
	for (size_t i = 0; i < n; i++)
		snprintf(s + 2 * i, 3, "%02x", p[i]);
	return s;
}

static void write_file(const char *path, const char *text, mode_t mode, int flags)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_CLOEXEC | flags, mode);
	size_t n = strlen(text);
	if (fd < 0 || write(fd, text, n) != (ssize_t)n || close(fd))
		die("%s: %s", path, strerror(errno));
}

int cmd_keygen(const char *sec, const char *pub)
{
	uint8_t seed[32], sk[64], pk[32];
	if (getrandom(seed, sizeof seed, 0) != sizeof seed)
		die("no random numbers: %s", strerror(errno));
	write_file(sec, xasprintf(SEC_MAGIC "%s\n", hex(seed, 32)), 0600, O_EXCL);
	crypto_ed25519_key_pair(sk, pk, seed);
	write_file(pub, xasprintf(PUB_MAGIC "%s\n", hex(pk, 32)), 0644, O_TRUNC);
	return 0;
}

int cmd_sign(const char *sec, const char *file, const char *sig)
{
	uint8_t seed[32], sk[64], pk[32], s[64];
	size_t len;
	char *k = read_at(AT_FDCWD, sec, NULL), *data = read_at(AT_FDCWD, file, &len);
	if (!k || !data)
		die("%s: %s", k ? file : sec, strerror(ENOENT));
	if (!starts(k, SEC_MAGIC) || !unhex(k + strlen(SEC_MAGIC), seed, 32))
		die("%s: not a secret key", sec);
	crypto_ed25519_key_pair(sk, pk, seed);
	crypto_ed25519_sign(s, sk, (uint8_t *)data, len);
	write_file(sig, xasprintf(SIG_MAGIC "%s %s\n", hex(pk, 8), hex(s, 64)), 0644, O_TRUNC);
	return 0;
}

static void add_key(int dir, const char *path)
{
	struct key k = { .name = xstrdup(path) };
	char *t = read_at(dir, path, NULL);
	if (!t)
		die("key %s: %s", path, strerror(ENOENT));
	if (!starts(t, PUB_MAGIC) || !unhex(t + strlen(PUB_MAGIC), k.pk, 32)) {
		warn("%s is not a quarry public key, ignored", path);
		return;
	}
	keys = xrealloc(keys, nkeys + 1, sizeof *keys);
	keys[nkeys++] = k;
}

static void scan(int fd)
{
	DIR *d = fd < 0 ? NULL : fdopendir(fd);
	for (struct dirent *e; d && (e = readdir(d));)
		if (ends(e->d_name, ".pub"))
			add_key(fd, e->d_name);
	if (d)
		closedir(d);
}

void keys_load(const list *extra)
{
	for (size_t i = 0; i < extra->n; i++)
		add_key(AT_FDCWD, extra->v[i]);
	if (extra->n)
		return; /* --key: trust exactly these */
	scan(fs_open(KEY_DIR, O_RDONLY | O_DIRECTORY, 0));
	if (!nkeys && strcmp(root_path, "/")) /* a new root trusts what this system trusts */
		scan(open("/" KEY_DIR, O_RDONLY | O_DIRECTORY | O_CLOEXEC));
}

size_t keys_count(void)
{
	return nkeys;
}

bool sig_verify(const void *data, size_t len, const char *text, const char **key_name)
{
	uint8_t sig[64];
	if (!starts(text, SIG_MAGIC) || strlen(text) < strlen(SIG_MAGIC) + 17 + 128 ||
	    !unhex(text + strlen(SIG_MAGIC) + 17, sig, 64))
		return false;
	for (size_t i = 0; i < nkeys; i++)
		if (!crypto_ed25519_check(sig, keys[i].pk, data, len)) {
			*key_name = keys[i].name;
			return true;
		}
	return false;
}
