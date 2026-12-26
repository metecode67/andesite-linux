#include "daemon.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

char *root_path(const char *path)
{
	return opt_root ? g_strconcat(opt_root, path, NULL) : g_strdup(path);
}

char *read_text(const char *path)
{
	g_autofree char *p = root_path(path);
	int fd = open(p, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return NULL;
	GString *s = g_string_new(NULL);
	char buf[4096];
	ssize_t n;
	while (s->len < 1 << 20 && ((n = read(fd, buf, sizeof buf)) > 0 || (n < 0 && errno == EINTR)))
		if (n > 0)
			g_string_append_len(s, buf, n);
	close(fd);
	if (s->len >= 1 << 20) { /* never work with, or write back, half a file */
		g_string_free(s, TRUE);
		return NULL;
	}
	return g_strchomp(g_string_free(s, FALSE));
}

gint64 read_int(const char *path, gint64 fallback)
{
	g_autofree char *t = read_text(path);
	gint64 v;
	return t && g_ascii_string_to_signed(t, 10, G_MININT64, G_MAXINT64, &v, NULL) ? v : fallback;
}

static gboolean set_errno(GError **error, const char *what, const char *path)
{
	int e = errno;
	g_set_error(error, G_IO_ERROR, g_io_error_from_errno(e), "Cannot %s %s: %s", what, path, g_strerror(e));
	return FALSE;
}

gboolean write_atomic(const char *path, const void *data, gsize len, mode_t mode, GError **error)
{
	g_autofree char *p = root_path(path), *dir = g_path_get_dirname(p), *tmp = g_strconcat(p, ".andesited~", NULL);
	const char *d = data;
	g_mkdir_with_parents(dir, 0755);
	unlink(tmp);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
	if (fd < 0)
		return set_errno(error, "write", path);
	for (gsize off = 0; off < len;) {
		ssize_t n = write(fd, d + off, len - off);
		if (n < 0 && errno != EINTR)
			goto fail;
		if (n > 0)
			off += (gsize)n;
	}
	if (fchmod(fd, mode) || fsync(fd))
		goto fail;
	close(fd);
	if (rename(tmp, p)) {
		set_errno(error, "write", path);
		unlink(tmp);
		return FALSE;
	}
	return TRUE;
fail:
	set_errno(error, "write", path);
	close(fd);
	unlink(tmp);
	return FALSE;
}

gboolean write_sysfs(const char *path, const char *value, GError **error)
{
	g_autofree char *p = root_path(path);
	int fd = open(p, O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return set_errno(error, "write", path);
	ssize_t n;
	do
		n = write(fd, value, strlen(value));
	while (n < 0 && errno == EINTR);
	if (n < 0)
		set_errno(error, "write", path);
	close(fd);
	return n >= 0;
}

char *conf_get(const char *path, const char *key)
{
	g_autofree char *t = read_text(path);
	g_auto(GStrv) lines = g_strsplit(t ? t : "", "\n", -1);
	char *found = NULL;
	gsize n = strlen(key);
	for (char **l = lines; *l; l++) {
		if (strncmp(*l, key, n) || (*l)[n] != '=')
			continue;
		char *v = g_strstrip(*l + n + 1);
		gsize len = strlen(v);
		if (len >= 2 && (*v == '"' || *v == '\'') && v[len - 1] == *v) {
			v[len - 1] = 0;
			v++;
		}
		g_free(found);
		found = g_strdup(v);
	}
	return found;
}

gboolean conf_set(const char *path, const char *key, const char *value, GError **error)
{
	g_autofree char *t = read_text(path), *full = root_path(path);
	if (!t && g_file_test(full, G_FILE_TEST_EXISTS)) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot read %s", path);
		return FALSE;
	}
	g_auto(GStrv) lines = g_strsplit(t ? t : "", "\n", -1);
	GString *s = g_string_new(NULL);
	gsize n = strlen(key);
	gboolean done = !value;
	for (char **l = lines; *l; l++) {
		if (!strncmp(*l, key, n) && (*l)[n] == '=') {
			if (!done)
				g_string_append_printf(s, "%s=%s\n", key, value);
			done = TRUE;
		} else if (l[1] || **l)
			g_string_append_printf(s, "%s\n", *l);
	}
	if (!done)
		g_string_append_printf(s, "%s=%s\n", key, value);
	gboolean ok = write_atomic(path, s->str, s->len, 0644, error);
	g_string_free(s, TRUE);
	return ok;
}

void wipe(char *s)
{
	if (s)
		explicit_bzero(s, strlen(s));
}

char *program(const char *name)
{
	if (opt_bin) {
		char *p = g_build_filename(opt_bin, name, NULL);
		if (g_file_test(p, G_FILE_TEST_IS_EXECUTABLE))
			return p;
		g_free(p);
	}
	return g_build_filename("/usr/bin", name, NULL);
}

typedef struct { RunDone done; gpointer data; char *name; GBytes *input; } Run;

static void wipe_bytes(gpointer p)
{
	wipe(p);
	g_free(p);
}

static char *bytes_text(GBytes *b)
{
	gsize n = 0;
	const char *d = b ? g_bytes_get_data(b, &n) : NULL; /* NULL when empty */
	return d ? g_utf8_make_valid(d, (gssize)n) : g_strdup("");
}

static void run_finished(GObject *o, GAsyncResult *res, gpointer user)
{
	Run *r = user;
	GSubprocess *p = G_SUBPROCESS(o);
	g_autoptr(GBytes) out = NULL, err = NULL;
	g_autoptr(GError) error = NULL;
	gboolean ok = g_subprocess_communicate_finish(p, res, &out, &err, &error) && g_subprocess_get_if_exited(p) &&
		      g_subprocess_get_exit_status(p) == 0;
	g_autofree char *osv = bytes_text(out), *esv = bytes_text(err);
	g_strchomp(esv);
	if (!ok)
		g_message("%s failed: %s", r->name, error ? error->message : *esv ? esv : "no message");
	if (r->done)
		r->done(ok, osv, error && !*esv ? error->message : esv, r->data);
	g_clear_pointer(&r->input, g_bytes_unref);
	g_free(r->name);
	g_free(r);
}

void run(const char *const *argv, const char *input, RunDone done, gpointer data)
{
	static const char *const env[] = { "PATH=/usr/bin", "HOME=/root", "LC_ALL=C.UTF-8", NULL };
	g_autoptr(GSubprocessLauncher) l = g_subprocess_launcher_new(
		G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE | (input ? G_SUBPROCESS_FLAGS_STDIN_PIPE : 0));
	g_autoptr(GError) error = NULL;
	g_autofree char *prog = program(argv[0]);
	g_autoptr(GPtrArray) av = g_ptr_array_new();
	g_subprocess_launcher_set_environ(l, (char **)env);
	g_ptr_array_add(av, prog);
	for (int i = 1; argv[i]; i++)
		g_ptr_array_add(av, (char *)argv[i]);
	g_ptr_array_add(av, NULL);
	g_autoptr(GSubprocess) p = g_subprocess_launcher_spawnv(l, (const char *const *)av->pdata, &error);
	if (!p) {
		g_message("cannot run %s: %s", argv[0], error->message);
		if (done)
			done(FALSE, "", error->message, data);
		return;
	}
	Run *r = g_new0(Run, 1);
	r->done = done;
	r->data = data;
	r->name = g_strdup(argv[0]);
	if (input) {
		char *copy = g_strdup(input);
		r->input = g_bytes_new_with_free_func(copy, strlen(copy), wipe_bytes, copy);
	}
	g_subprocess_communicate_async(p, r->input, NULL, run_finished, r);
}

void run_answers_call(gboolean ok, const char *out, const char *err, gpointer call)
{
	if (ok)
		call_return(call, NULL);
	else {
		/* The last line is the one that says why. */
		const char *nl = strrchr(err, '\n');
		call_fail(call, ERR_FAILED, "%s", nl && nl[1] ? nl + 1 : *err ? err : "The operation failed");
	}
}

static gboolean debounce_fire(gpointer p)
{
	Debounce *d = p;
	d->id = 0;
	d->fn();
	return G_SOURCE_REMOVE;
}

void debounce(Debounce *d, guint ms, void (*fn)(void))
{
	d->fn = fn;
	if (!d->id)
		d->id = g_timeout_add(ms, debounce_fire, d);
}

static void changed(GFileMonitor *m, GFile *f, GFile *g, GFileMonitorEvent e, gpointer user)
{
	debounce(user, 250, ((Debounce *)user)->fn);
}

void watch_path(const char *path, void (*fn)(void))
{
	g_autofree char *p = root_path(path);
	g_autoptr(GFile) f = g_file_new_for_path(p);
	GFileMonitor *m = g_file_monitor(f, G_FILE_MONITOR_WATCH_MOVES, NULL, NULL); /* lives as long as we do */
	if (!m)
		return;
	Debounce *d = g_new0(Debounce, 1);
	d->fn = fn;
	g_signal_connect(m, "changed", G_CALLBACK(changed), d);
}

/* --- validation --- */

static gboolean chars(const char *s, gsize max, const char *first, const char *rest)
{
	gsize n = strlen(s);
	return n && n <= max && strchr(first, *s) && strspn(s, rest) == n;
}

#define LOWER "abcdefghijklmnopqrstuvwxyz"
#define UPPER "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
#define DIGIT "0123456789"

gboolean valid_user_name(const char *s)
{
	return chars(s, 31, LOWER "_", LOWER DIGIT "_-");
}

gboolean valid_package_name(const char *s)
{
	return chars(s, 99, LOWER DIGIT, LOWER DIGIT "+._-");
}

gboolean valid_service_name(const char *s)
{
	return chars(s, 100, LOWER UPPER DIGIT, LOWER UPPER DIGIT "._@-") && !strstr(s, "..");
}

gboolean valid_iface_name(const char *s)
{
	return chars(s, 15, LOWER UPPER DIGIT, LOWER UPPER DIGIT "._-") && !strstr(s, "..");
}

gboolean valid_hostname(const char *s)
{
	gsize n = strlen(s);
	return chars(s, 63, LOWER UPPER DIGIT, LOWER UPPER DIGIT "-") && s[n - 1] != '-';
}

gboolean valid_text(const char *s, gsize max)
{
	if (strlen(s) > max || !g_utf8_validate(s, -1, NULL))
		return FALSE;
	for (; *s; s = g_utf8_next_char(s)) {
		gunichar c = g_utf8_get_char(s);
		if (g_unichar_iscntrl(c) || c == 0x2028 || c == 0x2029)
			return FALSE;
	}
	return TRUE;
}

void dict_add(GVariantBuilder *b, const char *key, GVariant *value)
{
	g_variant_builder_add(b, "{sv}", key, value);
}
