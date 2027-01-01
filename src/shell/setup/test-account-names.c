/* Rootless account/group snapshot fixtures; never read host account files. */
#include "account-names.h"
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static void check(bool condition, const char *message)
{
	if (!condition) {
		fprintf(stderr, "%s\n", message);
		exit(1);
	}
}

static void write_file(const char *path, const char *content)
{
	FILE *f = fopen(path, "w");
	check(f != NULL, "open fixture");
	check(fputs(content, f) >= 0 && fclose(f) == 0, "write fixture");
}

int main(void)
{
	char dir[] = "/tmp/andesite-account-names-XXXXXX", passwd[128], group[128];
	check(mkdtemp(dir) != NULL, "create temporary fixture directory");
	snprintf(passwd, sizeof passwd, "%s/passwd", dir);
	snprintf(group, sizeof group, "%s/group", dir);
	write_file(passwd, "root:x:0:0::/root:/bin/bash\nmessagebus:x:12:12::/:/bin/false\n"
		   "abcdefghijklmnopqrstuvwxyz123456:x:13:13::/:/bin/false\n");
	write_file(group, "root:x:0:\nwheel:x:10:member\naudio:x:18:\n");
	AccountNames *names = account_names_read(passwd, group);
	check(names != NULL, "read both local databases");
	check(account_names_contains(names, "messagebus"), "existing account");
	check(account_names_contains(names, "wheel"), "group-only name");
	check(account_names_contains(names, "root"), "duplicate name");
	check(!account_names_contains(names, "member"), "group members are not names");
	check(!account_names_contains(names, "message"), "match whole name");
	check(!account_names_contains(names, "fresh"), "fresh name");
	check(!account_names_contains(names, "abcdefghijklmnopqrstuvwxyz12345"), "do not truncate a long name");

	write_file(group, "root:x:0:\nnewgroup:x:100:\n");
	AccountNames *updated = account_names_read(passwd, group);
	check(updated && account_names_contains(updated, "newgroup"), "refresh names on next page entry");
	check(!account_names_contains(updated, "wheel") && account_names_contains(names, "wheel"),
	      "snapshots are independent");
	account_names_free(updated);
	account_names_free(names);

	const char *valid_passwd = "root:x:0:0::/root:/bin/bash\nmessagebus:x:12:12::/:/bin/false\n";
	write_file(passwd, "root:x:0:0::/root:/bin/bash\ntruncated-without-colon\n");
	check(account_names_read(passwd, group) == NULL, "line without colon fails closed");
	write_file(passwd, "root:x:0:0::/root:/bin/bash\ntruncated-at-eof");
	check(account_names_read(passwd, group) == NULL, "truncated final line fails closed");
	write_file(passwd, "root:x:0:0::/root:/bin/bash\n\nmessagebus:x:12:12::/:/bin/false\n");
	check(account_names_read(passwd, group) == NULL, "blank line fails closed");
	write_file(passwd, "root:x:0:0::/root:/bin/bash\n:x:13:13::/:/bin/false\n");
	check(account_names_read(passwd, group) == NULL, "empty account name fails closed");
	write_file(passwd, valid_passwd);

	check(unlink(group) == 0, "remove group fixture");
	check(account_names_read(passwd, group) == NULL, "missing group fails closed");
	check(account_names_read(group, passwd) == NULL, "missing passwd fails closed");
	check(account_names_read(passwd, dir) == NULL, "non-regular database fails closed");
	write_file(group, "");
	check(account_names_read(passwd, group) == NULL, "empty database fails closed");
	int fd = open(group, O_WRONLY);
	check(fd >= 0 && ftruncate(fd, 2 * 1024 * 1024) == 0 && close(fd) == 0, "oversized fixture");
	check(account_names_read(passwd, group) == NULL, "oversized database fails closed");
	check(unlink(group) == 0 && unlink(passwd) == 0 && rmdir(dir) == 0, "remove fixtures");
	puts("account-name snapshots: ok");
	return 0;
}
