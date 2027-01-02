/* Account-name snapshots are advisory; the installer/daemon validates again
 * before actually creating any account. No NSS calls run on the UI thread. */
#include "account-names.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define NAME_BYTES 32 /* matches the account page's 31-character limit */
#define DB_BYTES (1024 * 1024)
#define MAX_NAMES 32768

struct AccountNames {
	size_t count, capacity;
	char (*items)[NAME_BYTES];
};

void account_names_free(AccountNames *names)
{
	if (names) {
		free(names->items);
		free(names);
	}
}

static bool add_name(AccountNames *names, const char *name)
{
	if (names->count == MAX_NAMES)
		return false;
	if (names->count == names->capacity) {
		size_t capacity = names->capacity ? names->capacity * 2 : 32;
		void *items = realloc(names->items, capacity * sizeof *names->items);
		if (!items)
			return false;
		names->items = items;
		names->capacity = capacity;
	}
	strcpy(names->items[names->count++], name);
	return true;
}

/* Only retain first fields, never password, group-member or home data. Open
 * local regular files non-blocking, and bound reads even if a file grows. */
static bool read_names(AccountNames *names, const char *path)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return false;
	struct stat st;
	FILE *f = !fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size <= DB_BYTES ? fdopen(fd, "r") : NULL;
	if (!f) {
		close(fd);
		return false;
	}
	size_t bytes = 0, len = 0, before = names->count;
	char name[NAME_BYTES];
	bool first = true, colon = false, started = false, ok = true;
	int ch;
	while ((ch = getc_unlocked(f)) != EOF) {
		if (++bytes > DB_BYTES || ch == '\0') {
			ok = false;
			break;
		}
		if (ch == '\n') {
			/* Every record, including the last one, must have its name field. */
			if (!colon) {
				ok = false;
				break;
			}
			first = true;
			colon = started = false;
			len = 0;
			continue;
		}
		started = true;
		if (ch == ':') {
			colon = true;
			if (first) {
				name[len] = '\0';
				if (!len || !add_name(names, name)) {
					ok = false;
					break;
				}
				first = false;
			}
		} else if (first) {
			if (len + 1 < sizeof name)
				name[len++] = (char)ch;
			else
				first = false; /* too long to be a valid candidate name */
		}
	}
	if (ok && started && !colon)
		ok = false; /* the last line was truncated before its colon */
	ok = ok && !ferror(f) && names->count > before;
	fclose(f);
	return ok;
}

static int compare_names(const void *a, const void *b)
{
	return strcmp(a, b);
}

AccountNames *account_names_read(const char *passwd_path, const char *group_path)
{
	AccountNames *names = calloc(1, sizeof *names);
	if (!names)
		return NULL;
	if (!read_names(names, passwd_path) || !read_names(names, group_path)) {
		account_names_free(names);
		return NULL;
	}
	qsort(names->items, names->count, sizeof *names->items, compare_names);
	return names;
}

bool account_names_contains(const AccountNames *names, const char *name)
{
	return names && bsearch(name, names->items, names->count, sizeof *names->items, compare_names) != NULL;
}
