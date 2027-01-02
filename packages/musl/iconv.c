/* iconv: convert text between character sets with the C library's iconv(3).
 * Part of Andesite Linux, MIT licence. */
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <iconv.h>
#include <langinfo.h>
#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* The names musl knows; anything it accepts beyond these works as well. */
static const char charsets[] =
	"ASCII BIG5 CP1250 CP1251 CP1252 CP1253 CP1254 CP1255 CP1256 CP1257 CP1258 "
	"CP437 CP850 CP866 EUC-JP EUC-KR EUC-TW GB18030 GB2312 GBK "
	"ISO-2022-JP ISO-8859-1 ISO-8859-2 ISO-8859-3 ISO-8859-4 ISO-8859-5 ISO-8859-6 "
	"ISO-8859-7 ISO-8859-8 ISO-8859-9 ISO-8859-10 ISO-8859-11 ISO-8859-13 "
	"ISO-8859-14 ISO-8859-15 ISO-8859-16 KOI8-R KOI8-U SHIFT_JIS TIS-620 "
	"UCS-2 UCS-2BE UCS-2LE UCS-4 UCS-4BE UCS-4LE UTF-16 UTF-16BE UTF-16LE "
	"UTF-32 UTF-32BE UTF-32LE UTF-7 UTF-8 WCHAR_T";

static int skip, silent;
static const char *from, *to;

static int put(const char *buf, size_t n, FILE *out)
{
	if (fwrite(buf, 1, n, out) == n) return 0;
	perror("iconv: write error");
	return 1;
}

static int convert(FILE *in, const char *name, FILE *out)
{
	static char ibuf[65536], obuf[4 * sizeof ibuf];
	size_t have = 0;
	int rc = 0, eof = 0;
	iconv_t cd = iconv_open(to, from);
	if (cd == (iconv_t)-1) {
		fprintf(stderr, "iconv: conversion from %s to %s is not supported\n", from, to);
		return 1;
	}
	while (!eof || have) {
		char *ip = ibuf;
		size_t got = 0;
		if (!eof) {
			got = fread(ibuf + have, 1, sizeof ibuf - have, in);
			if (!got) {
				if (ferror(in)) { fprintf(stderr, "iconv: %s: %s\n", name, strerror(errno)); rc = 1; }
				eof = 1;
			}
			have += got;
		}
		while (have) {
			char *op = obuf;
			size_t room = sizeof obuf;
			size_t r = iconv(cd, &ip, &have, &op, &room);
			int e = errno;
			if (put(obuf, op - obuf, out)) { iconv_close(cd); return 1; }
			if (r != (size_t)-1) break;
			if (e == E2BIG) continue;
			if (e == EINVAL && !eof) break; /* a character cut in two: read more */
			if (e == EILSEQ && skip) { ip++; have--; continue; }
			if (!silent)
				fprintf(stderr, e == EINVAL ? "iconv: %s: incomplete character at the end\n"
				                            : "iconv: %s: illegal input sequence\n", name);
			iconv_close(cd);
			return 1;
		}
		memmove(ibuf, ip, have);
	}
	{
		char *op = obuf;
		size_t room = sizeof obuf;
		iconv(cd, 0, 0, &op, &room); /* return to the initial shift state */
		if (put(obuf, op - obuf, out)) rc = 1;
	}
	iconv_close(cd);
	return rc;
}

/* "//TRANSLIT" and "//IGNORE" are GNU suffixes. musl always transliterates to '*'. */
static const char *charset(char *s)
{
	char *p = strstr(s, "//");
	if (p) {
		if (strstr(p, "IGNORE")) skip = 1;
		*p = 0;
	}
	return *s ? s : nl_langinfo(CODESET);
}

static int input_stat(const char *name, struct stat *st)
{
	return !strcmp(name, "-") ? fstat(STDIN_FILENO, st) : stat(name, st);
}

static void discard_output(const char *name, const struct stat *dest)
{
	struct stat now;
	if (!lstat(name, &now) && now.st_dev == dest->st_dev && now.st_ino == dest->st_ino)
		unlink(name);
}

/* Opening in "w" mode would already have destroyed an aliased input. Check
 * every operand first, keep the output descriptor and delay truncation until
 * those checks have passed. */
static FILE *open_output(const char *name, char **inputs)
{
	char *standard_input[] = { "-", NULL };
	char **list = *inputs ? inputs : standard_input;
	struct stat in, dest;
	int have_dest = 0;
	for (char **p = list; *p; p++) {
		if (input_stat(*p, &in) < 0) {
			fprintf(stderr, "iconv: %s: %s\n", *p, strerror(errno));
			return NULL;
		}
	}
	int existed = lstat(name, &dest) == 0;
	int fd = open(name, O_WRONLY | O_CREAT | O_CLOEXEC, 0666);
	if (fd < 0 || fstat(fd, &dest) < 0) goto error;
	have_dest = 1;
	if (S_ISREG(dest.st_mode)) {
		for (char **p = list; *p; p++) {
			if (input_stat(*p, &in) < 0) {
				fprintf(stderr, "iconv: %s: %s\n", *p, strerror(errno));
				goto rejected;
			}
			if (in.st_dev == dest.st_dev && in.st_ino == dest.st_ino) {
				fprintf(stderr, "iconv: %s: input and output are the same file\n", name);
				goto rejected;
			}
		}
		if (ftruncate(fd, 0) < 0) goto error;
	}
	FILE *out = fdopen(fd, "w");
	if (out) return out;
error:
	fprintf(stderr, "iconv: %s: %s\n", name, strerror(errno));
	if (fd >= 0) close(fd);
	if (!existed && have_dest) discard_output(name, &dest);
	return NULL;
rejected:
	close(fd);
	if (!existed) discard_output(name, &dest);
	return NULL;
}

int main(int argc, char **argv)
{
	static const struct option opts[] = {
		{ "from-code", 1, 0, 'f' }, { "to-code", 1, 0, 't' }, { "list", 0, 0, 'l' },
		{ "output", 1, 0, 'o' }, { "silent", 0, 0, 's' }, { "help", 0, 0, 'h' }, { 0 }
	};
	FILE *out = stdout;
	const char *outname = 0;
	int c, rc = 0;
	setlocale(LC_ALL, "");
	from = to = nl_langinfo(CODESET);
	while ((c = getopt_long(argc, argv, "f:t:lo:csh", opts, 0)) != -1) switch (c) {
	case 'f': from = charset(optarg); break;
	case 't': to = charset(optarg); break;
	case 'o': outname = optarg; break;
	case 'c': skip = 1; break;
	case 's': silent = 1; break;
	case 'l':
		for (const char *p = charsets; *p; p++) putchar(*p == ' ' ? '\n' : *p);
		putchar('\n');
		return fflush(stdout) != 0;
	default:
		fprintf(c == 'h' ? stdout : stderr,
		        "usage: iconv [-cs] [-f from] [-t to] [-o file] [file...]\n       iconv -l\n");
		return c != 'h';
	}
	if (outname && !(out = open_output(outname, argv + optind))) return 1;
	if (optind == argc) rc = convert(stdin, "standard input", out);
	for (; optind < argc; optind++) {
		const char *name = argv[optind];
		FILE *in = strcmp(name, "-") ? fopen(name, "re") : stdin;
		if (!in) {
			fprintf(stderr, "iconv: %s: %s\n", name, strerror(errno));
			rc = 1;
			continue;
		}
		rc |= convert(in, name, out);
		if (in != stdin) fclose(in);
	}
	if (fflush(out) || (out != stdout && fclose(out))) {
		perror("iconv: write error");
		rc = 1;
	}
	return rc;
}
