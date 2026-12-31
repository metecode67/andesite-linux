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
	key_state = KEY_NONE;
	key_esc_at = 0;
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

static void test_keys_escape_sequences(void)
{
	int tin[2], tout[2];
	char got[1024];

	/* An arrow sequence followed by the passphrase in one read: only the
	 * sequence is consumed, the rest answers the pending asker. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
	tty = tin[0];
	asker = tout[0];
	const char *source = "\x1b[Aok\n";
	assert(write(tin[1], source, strlen(source)) == (ssize_t)strlen(source));
	keys();
	assert(asker == -1);
	assert(read_all(tout[1], got, sizeof got) == 3);
	assert(strcmp(got, "ok\n") == 0);
	assert(secret_len == 0);
	close(tin[1]);
	close(tout[1]);

	/* ESC and the rest of the arrow sequence split across reads. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
	tty = tin[0];
	asker = tout[0];
	assert(write(tin[1], "\x1b", 1) == 1);
	keys();
	assert(!hidden);
	assert(asker >= 0);
	assert(secret_len == 0);
	assert(write(tin[1], "[Aok\n", 5) == 5);
	keys();
	assert(asker == -1);
	assert(read_all(tout[1], got, sizeof got) == 3);
	assert(strcmp(got, "ok\n") == 0);
	assert(secret_len == 0);
	close(tin[1]);
	close(tout[1]);

	/* A split in the middle of the sequence is also consumed. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
	tty = tin[0];
	asker = tout[0];
	assert(write(tin[1], "\x1b[", 2) == 2);
	keys();
	assert(!hidden);
	assert(asker >= 0);
	assert(secret_len == 0);
	assert(write(tin[1], "Aok\n", 4) == 4);
	keys();
	assert(asker == -1);
	assert(read_all(tout[1], got, sizeof got) == 3);
	assert(strcmp(got, "ok\n") == 0);
	assert(secret_len == 0);
	close(tin[1]);
	close(tout[1]);

	/* A lone ESC still toggles the view after the sequence timeout. */
	reset_globals();
	assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
	tty = tin[0];
	assert(write(tin[1], "\x1b", 1) == 1);
	keys();
	assert(!hidden);
	keys_timeout();
	assert(hidden);
	assert(secret_len == 0);
	close(tin[1]);
}

/* Linux tty1 uses ESC [[ A through ESC [[ E for F1 through F5.
 * Neither the function key nor a malformed prefix should eat typed input. */
static void test_keys_linux_function_sequences(void)
{
	for (unsigned char key = 'A'; key <= 'E'; key++) {
		for (size_t split = 0; split < 4; split++) {
			int tin[2], tout[2];
			char got[64];
			unsigned char input[] = { 27, '[', '[', key, 'o', 'k', '\n' };
			reset_globals();
			assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
			assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
			tty = tin[0];
			asker = tout[0];
			if (split) {
				assert(write(tin[1], input, split) == (ssize_t)split);
				keys();
				assert(secret_len == 0);
			}
			assert(write(tin[1], input + split, sizeof input - split) ==
			       (ssize_t)(sizeof input - split));
			keys();
			assert(asker == -1);
			assert(read_all(tout[1], got, sizeof got) == 3);
			assert(strcmp(got, "ok\n") == 0);
			assert(secret_len == 0);
			close(tin[1]);
			close(tout[1]);
		}
	}

	/* A truncated or malformed key must not silently eat the next real
	 * input, even if the first letter could finish an escape sequence. */
	for (int expired = 0; expired <= 1; expired++) {
		int tin[2], tout[2];
		char got[64];
		const char *typed = expired ? "Able\n" : "xyz\n";
		reset_globals();
		assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tin) == 0);
		assert(socketpair(AF_UNIX, SOCK_STREAM, 0, tout) == 0);
		tty = tin[0];
		asker = tout[0];
		assert(write(tin[1], "\x1b[[", 3) == 3);
		keys();
		assert(secret_len == 0);
		if (expired)
			keys_timeout();
		assert(!hidden);
		assert(write(tin[1], typed, strlen(typed)) == (ssize_t)strlen(typed));
		keys();
		assert(asker == -1);
		assert(read_all(tout[1], got, sizeof got) == (ssize_t)strlen(typed));
		assert(strcmp(got, typed) == 0);
		close(tin[1]);
		close(tout[1]);
	}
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

static uint32_t slow_bg_pixel(const uint8_t *bg, int w, int h, int ow, int oh, int x, int y)
{
	double s = fmax((double)ow / w, (double)oh / h), ox = (w - ow / s) / 2, oy = (h - oh / s) / 2;
	double fy = fmin(fmax(oy + (y + .5) / s - .5, 0), h - 1.001);
	int iy = fy, ty = (fy - iy) * 255;
	double fx = fmin(fmax(ox + (x + .5) / s - .5, 0), w - 1.001);
	int ix = fx, tx = (fx - ix) * 255;
	const uint8_t *p = bg + (iy * w + ix) * 3, *q = p + w * 3;
	return mix(mix(rgb(p), rgb(p + 3), tx), mix(rgb(q), rgb(q + 3), tx), ty);
}

static void test_scale_background(void)
{
	const int sw = 17, sh = 11;
	uint8_t *bg = malloc((size_t)sw * sh * 3);
	assert(bg);
	for (int i = 0; i < sw * sh * 3; i++)
		bg[i] = (unsigned)(i * 73 + i / 7 * 19) & 0xff;
	static const int sizes[][2] = { { 17, 11 }, { 23, 15 }, { 13, 9 }, { 40, 10 }, { 10, 30 }, { 1, 1 } };
	for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
		int ow = sizes[k][0], oh = sizes[k][1];
		Output o;
		memset(&o, 0, sizeof o);
		o.w = ow, o.h = oh;
		o.base = malloc((size_t)ow * oh * 4);
		assert(o.base);
		assert(scale_background(&o, bg, sw, sh));
		for (int y = 0; y < oh; y++)
			for (int x = 0; x < ow; x++)
				assert(o.base[y * ow + x] == slow_bg_pixel(bg, sw, sh, ow, oh, x, y));
		free(o.base);
	}
	free(bg);
}

static void check_full_paint(Output *o, double t)
{
	uint32_t *ref = malloc(o->size);
	assert(ref);
	memcpy(ref, o->base, o->size);
	Canvas full = { ref, o->w, 0, 0, o->w, o->h };
	paint(o, &full, t);
	draw_at(o, t);
	assert(memcmp(ref, o->map, o->size) == 0);
	/* Nothing outside the dynamic rectangle may differ from the base picture. */
	Rect r = o->last;
	assert(!rect_empty(r));
	for (int y = 0; y < (int)o->h; y++)
		for (int x = 0; x < (int)o->w; x++)
			if (x < r.x0 || x >= r.x1 || y < r.y0 || y >= r.y1)
				assert(((const uint32_t *)o->map)[(size_t)y * o->w + x] ==
				       o->base[(size_t)y * o->w + x]);
	free(ref);
}

static void test_draw_damage(void)
{
	assert(stbtt_InitFont(&font, font_data, 0));
	static const int sizes[][2] = { { 640, 480 }, { 800, 600 }, { 333, 211 }, { 300, 200 } };
	for (size_t k = 0; k < sizeof sizes / sizeof *sizes; k++) {
		int w = sizes[k][0], h = sizes[k][1];
		reset_globals();
		Output o;
		memset(&o, 0, sizeof o);
		o.w = w, o.h = h, o.pitch = w * 4, o.size = (uint64_t)w * h * 4;
		o.base = malloc(o.size);
		o.map = malloc(o.size);
		assert(o.base && o.map);
		for (size_t i = 0; i < (size_t)w * h; i++)
			o.base[i] = 0x10000000u + (uint32_t)(i * 2654435761u >> 8);
		memcpy(o.map, o.base, o.size);

		progress = -1, asker = -1;
		check_full_paint(&o, .1);
		snprintf(message, sizeof message, "Checking disk, step 2 of 5");
		check_full_paint(&o, .33);
		progress = 42;
		check_full_paint(&o, .4);
		message[0] = 0, progress = 100;
		check_full_paint(&o, .5);
		progress = -1, asker = 0;
		snprintf(prompt, sizeof prompt, "Passphrase for the encrypted root filesystem");
		snprintf(secret, sizeof secret, "abc");
		secret_len = 3;
		check_full_paint(&o, .2);
		wrong_answer = true;
		check_full_paint(&o, .6);
		wipe(), wrong_answer = false, asker = -1;
		snprintf(message, sizeof message, "Done");
		check_full_paint(&o, .9);
		free(o.base);
		free(o.map);
		free(o.stage);
	}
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
	test_keys_escape_sequences();
	test_keys_linux_function_sequences();
	test_commands();
	test_hide_show();
	test_scale_background();
	test_draw_damage();
	test_quit_command("quit\n");
	test_quit_command("retain\n");
	reset_globals();
	puts("splash tests passed");
	return 0;
}
