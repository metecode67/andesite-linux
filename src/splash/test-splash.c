/* Unit and protocol tests for the boot splash, without DRM or a terminal.
 * Includes splash.c so the static command, keyboard and reply paths are tested
 * exactly as they run from the initramfs. */
#define main splash_program_main
#include "splash.c"
#undef main

#include <assert.h>
#include <sys/socket.h>
#include <sys/wait.h>

static void reset_globals(void)
{
	if (tty >= 0) {
		close(tty);
		tty = -1;
	}
	if (asker >= 0) {
		close(asker);
		asker = -1;
	}
	dev_dir = run_dir = card = -1;
	nouts = 0;
	hidden = retained = text_only = false;
	progress = -1;
	wrong_answer = false;
	message[0] = prompt[0] = 0;
	wipe();
}

static ssize_t read_all(int fd, char *buf, size_t size)
{
	size_t len = 0;
	while (len < size - 1) {
		ssize_t n = read(fd, buf + len, size - 1 - len);
		if (n <= 0)
			break;
		len += (size_t)n;
	}
	buf[len] = 0;
	return (ssize_t)len;
}

static void test_utf8(void)
{
	static const struct {
		const char *text;
		int cp;
		size_t used;
	} cases[] = {
		{ "A", 'A', 1 },
		{ "é", 0xe9, 2 },
		{ "€", 0x20ac, 3 },
		{ "😀", 0x1f600, 4 },
		{ "\xffx", '?', 1 },
		{ "\xc3", '?', 1 }, /* a cut-off two-byte character */
		{ "\xe2\x82", '?', 2 }, /* cut-off three-byte character */
		{ "\xc0\xaf", '?', 2 }, /* overlong encoding of '/' */
		{ "\xed\xa0\x80", '?', 3 }, /* UTF-16 surrogate */
		{ "\xf4\x90\x80\x80", '?', 4 }, /* above U+10FFFF */
		{ "\xc3\x28", '?', 1 }, /* lead byte followed by another character */
	};
	for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
		const char *p = cases[i].text;
		int cp = utf8(&p);
		assert(cp == cases[i].cp);
		assert((size_t)(p - cases[i].text) == cases[i].used);
	}
}

static void test_keys_passphrase(void)
{
	int tin[2], tout[2];
	char got[1024];
	const char *source = "hello\n";

	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
	tty = tin[0];
	asker = tout[0];
	assert(write(tin[1], source, strlen(source)) == (ssize_t)strlen(source));
	keys();
	assert(asker == -1);
	assert(read_all(tout[1], got, sizeof got) == (ssize_t)strlen("hello\n"));
	assert(strcmp(got, "hello\n") == 0);
	for (size_t i = 0; i < sizeof secret; i++)
		assert(secret[i] == 0);
	assert(secret_len == 0);
	close(tout[1]);

	/* Backspace removes a whole UTF-8 character, and Ctrl+U clears the line. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
	tty = tin[0];
	asker = tout[0];
	source = "éx\x7f\x7f" "a\tb\x15ok\n";
	assert(write(tin[1], source, strlen(source)) == (ssize_t)strlen(source));
	keys();
	assert(read_all(tout[1], got, sizeof got) == 3);
	assert(strcmp(got, "ok\n") == 0);
	close(tout[1]);

	/* A multi-byte character split across reads is kept. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
	tty = tin[0];
	asker = tout[0];
	assert(write(tin[1], "\xc3", 1) == 1);
	keys();
	assert(asker >= 0);
	assert(write(tin[1], "\xa9\n", 2) == 2);
	keys();
	assert(read_all(tout[1], got, sizeof got) == 3);
	assert(strcmp(got, "é\n") == 0);
	close(tout[1]);

	/* More than the buffer can hold is cut off without writing past it. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
	tty = tin[0];
	asker = tout[0];
	char flood[601];
	memset(flood, 'x', 600);
	flood[600] = '\n';
	assert(write(tin[1], flood, sizeof flood) == (ssize_t)sizeof flood);
	for (int i = 0; i < 10 && asker >= 0; i++)
		keys();
	assert(asker == -1);
	ssize_t n = read_all(tout[1], got, sizeof got);
	assert(n == (ssize_t)sizeof secret - 2 + 1);
	assert(got[0] == 'x' && got[n - 2] == 'x' && got[n - 1] == '\n');
	for (size_t i = 0; i < sizeof secret; i++)
		assert(secret[i] == 0);
	assert(secret_len == 0);
	close(tout[1]);
}

static void test_keys_without_asker(void)
{
	int tin[2];
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	tty = tin[0];
	assert(write(tin[1], "ignored\n", 8) == 8);
	keys();
	assert(asker == -1);
	assert(secret_len == 0);
	close(tin[1]);
}

static ssize_t simple_command(const char *line, char *reply, size_t size)
{
	int c[2];
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, c) == 0);
	assert(write(c[1], line, strlen(line)) == (ssize_t)strlen(line));
	command(c[0]); /* closes c[0] */
	ssize_t n = read_all(c[1], reply, size);
	close(c[1]);
	return n;
}

static void test_commands(void)
{
	char reply[64], got[256];
	int tin[2], c[2];

	reset_globals();
	assert(simple_command("message hello there\n", reply, sizeof reply) == 3);
	assert(strcmp(reply, "ok\n") == 0);
	assert(progress == -1);
	assert(strcmp(message, "hello there") == 0);

	assert(simple_command("progress 42 checking disk\n", reply, sizeof reply) == 3);
	assert(progress == 42);
	assert(strcmp(message, "checking disk") == 0);

	assert(simple_command("progress 150 nearly done\n", reply, sizeof reply) == 3);
	assert(progress == 100);
	assert(strcmp(message, "nearly done") == 0);

	assert(simple_command("progress -5 backwards\n", reply, sizeof reply) == 3);
	assert(progress == -5);
	assert(strcmp(message, "backwards") == 0);

	assert(simple_command("message\n", reply, sizeof reply) == 3);
	assert(message[0] == 0);

	/* A password request holds the connection until the keyboard answers. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	tty = tin[0];
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, c) == 0);
	const char *request = "password Unlock the disk\n";
	assert(write(c[1], request, strlen(request)) == (ssize_t)strlen(request));
	command(c[0]);
	assert(asker == c[0]);
	assert(strcmp(prompt, "Unlock the disk") == 0);
	assert(!wrong_answer);
	assert(write(tin[1], "secret\n", 7) == 7);
	keys();
	assert(asker == -1);
	assert(read_all(c[1], got, sizeof got) == 7);
	assert(strcmp(got, "secret\n") == 0);
	close(c[1]);

	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	tty = tin[0];
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, c) == 0);
	const char *retry = "retry\n";
	assert(write(c[1], retry, strlen(retry)) == (ssize_t)strlen(retry));
	command(c[0]);
	assert(asker == c[0]);
	assert(strcmp(prompt, "Passphrase") == 0);
	assert(wrong_answer);
	assert(write(tin[1], "again\n", 6) == 6);
	keys();
	assert(asker == -1);
	assert(read_all(c[1], got, sizeof got) == 6);
	assert(strcmp(got, "again\n") == 0);
	close(c[1]);
	close(tin[1]);
}

static void test_hide_show(void)
{
	char reply[16];
	int tin[2];
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	tty = tin[0];
	assert(simple_command("hide\n", reply, sizeof reply) == 3);
	assert(strcmp(reply, "ok\n") == 0);
	assert(hidden);
	assert(simple_command("show\n", reply, sizeof reply) == 3);
	assert(strcmp(reply, "ok\n") == 0);
	assert(!hidden);
	close(tin[1]);
}

static void test_quit_command(const char *line)
{
	int c[2];
	char reply[16];
	pid_t p;

	reset_globals();
	hidden = true; /* keep tty operations away from the test terminal */
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, c) == 0);
	assert(write(c[1], line, strlen(line)) == (ssize_t)strlen(line));
	p = fork();
	assert(p >= 0);
	if (p == 0) {
		close(c[1]);
		command(c[0]);
		_exit(1); /* quit and retain do not return */
	}
	close(c[0]);
	ssize_t n = read_all(c[1], reply, sizeof reply);
	close(c[1]);
	int status = 0;
	assert(waitpid(p, &status, 0) == p);
	assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
	assert(n == 3 && strcmp(reply, "ok\n") == 0);
}

int main(void)
{
	test_utf8();
	test_keys_passphrase();
	test_keys_without_asker();
	test_commands();
	test_hide_show();
	test_quit_command("quit\n");
	test_quit_command("retain\n");
	reset_globals();
	puts("splash tests passed");
	return 0;
}
