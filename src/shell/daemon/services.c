/* Services, through dinit. */
#include "daemon.h"
#include <unistd.h>

static const char *const dirs[] = { "/etc/dinit.d", "/usr/local/lib/dinit.d", "/usr/lib/dinit.d" };

/* Stopping these takes the desktop, or this daemon, with them. */
static const char *const protected[] = { "dbus", "udevd", "andesited", "seatd", "greeter", "syslogd", NULL };

typedef struct { char *name, *file, *description; gboolean boot_part, template; } Service;

static void service_free(Service *s)
{
	if (!s)
		return;
	g_free(s->name);
	g_free(s->file);
	g_free(s->description);
	g_free(s);
}
G_DEFINE_AUTOPTR_CLEANUP_FUNC(Service, service_free)

static Service *service_load(const char *name)
{
	g_autofree char *base = g_strndup(name, strcspn(name, "@"));
	const char *arg = strchr(name, '@');
	for (gsize i = 0; i < G_N_ELEMENTS(dirs); i++) {
		g_autofree char *file = g_build_filename(dirs[i], name, NULL), *full = root_path(file);
		if (!g_file_test(full, G_FILE_TEST_IS_REGULAR) && arg) {
			g_free(file);
			g_free(full);
			file = g_build_filename(dirs[i], base, NULL);
			full = root_path(file);
		}
		if (!g_file_test(full, G_FILE_TEST_IS_REGULAR))
			continue;
		g_autofree char *text = read_text(file);
		g_auto(GStrv) lines = g_strsplit(text ? text : "", "\n", -1);
		Service *s = g_new0(Service, 1);
		s->name = g_strdup(name);
		s->file = g_steal_pointer(&file);
		s->boot_part = text && strstr(text, "# part of the boot sequence");
		s->template = text && strstr(text, "$1") && !arg;
		for (char **l = lines; *l; l++)
			if (g_str_has_prefix(*l, "description")) {
				char *v = *l + strcspn(*l, "=:");
				if (*v) {
					g_auto(GStrv) parts = g_strsplit(g_strstrip(v + 1), "$1", -1);
					g_autofree char *d = g_strjoinv(arg ? arg + 1 : "", parts);
					s->description = g_utf8_make_valid(d, -1);
				}
				break;
			}
		return s;
	}
	return NULL;
}

/* The links in /etc/dinit.d/<target>.d say what starts at boot. */
static GHashTable *enabled_set(void)
{
	GHashTable *set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autofree char *etc = root_path("/etc/dinit.d");
	g_autoptr(GDir) d = g_dir_open(etc, 0, NULL);
	for (const char *e; d && (e = g_dir_read_name(d));) {
		g_autofree char *sub = g_build_filename(etc, e, NULL);
		g_autoptr(GDir) s = g_str_has_suffix(e, ".d") ? g_dir_open(sub, 0, NULL) : NULL;
		for (const char *n; s && (n = g_dir_read_name(s));)
			g_hash_table_add(set, g_strdup(n));
	}
	return set;
}

gboolean service_enabled(const char *name)
{
	g_autoptr(GHashTable) set = enabled_set();
	return g_hash_table_contains(set, name);
}

/* dinitctl puts the active mark in brackets for an explicit start:
 * "[[+]     ] sshd (pid: 12)" as well as "[{+}     ] sshd (pid: 12)". */
static GHashTable *parse_states(const char *out)
{
	GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_auto(GStrv) lines = g_strsplit(out, "\n", -1);
	for (char **l = lines; *l; l++) {
		char *end = strrchr(*l, ']');
		if (**l != '[' || !end || end[1] != ' ')
			continue;
		*end = 0;
		char *name = end + 2;
		name[strcspn(name, " ")] = 0;
		const char *st = strchr(*l, 'X') ? "failed" : strchr(*l, '+') ? "running" : "stopped";
		g_hash_table_insert(h, g_strdup(name), (gpointer)st);
	}
	return h;
}

static int by_string(gconstpointer a, gconstpointer b)
{
	return strcmp(*(char *const *)a, *(char *const *)b);
}

static void listed(gboolean ok, const char *out, const char *err, gpointer user)
{
	Call *c = user;
	g_autoptr(GHashTable) states = parse_states(out), on = enabled_set(), names = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	GHashTableIter it;
	gpointer k;
	for (gsize i = 0; i < G_N_ELEMENTS(dirs); i++) {
		g_autofree char *p = root_path(dirs[i]);
		g_autoptr(GDir) d = g_dir_open(p, 0, NULL);
		for (const char *e; d && (e = g_dir_read_name(d));) {
			g_autofree char *f = g_build_filename(p, e, NULL);
			if (valid_service_name(e) && g_file_test(f, G_FILE_TEST_IS_REGULAR))
				g_hash_table_add(names, g_strdup(e));
		}
	}
	g_hash_table_iter_init(&it, on);
	while (g_hash_table_iter_next(&it, &k, NULL))
		if (valid_service_name(k))
			g_hash_table_add(names, g_strdup(k));
	/* A template instance started on demand, such as a serial login,
	 * has neither a file under its own name nor a link in a boot directory. */
	g_hash_table_iter_init(&it, states);
	while (g_hash_table_iter_next(&it, &k, NULL))
		if (strchr(k, '@') && valid_service_name(k))
			g_hash_table_add(names, g_strdup(k));
	g_autoptr(GPtrArray) sorted = g_ptr_array_new();
	g_hash_table_iter_init(&it, names);
	while (g_hash_table_iter_next(&it, &k, NULL))
		g_ptr_array_add(sorted, k);
	g_ptr_array_sort(sorted, by_string);

	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < sorted->len; i++) {
		const char *name = g_ptr_array_index(sorted, i);
		g_autoptr(Service) s = service_load(name);
		if (!s || s->template || (s->boot_part && !g_hash_table_contains(on, name)))
			continue;
		const char *st = g_hash_table_lookup(states, name);
		g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
		dict_add(&b, "name", g_variant_new_string(name));
		dict_add(&b, "description", g_variant_new_string(s->description ? s->description : ""));
		dict_add(&b, "state", g_variant_new_string(st ? st : "stopped"));
		dict_add(&b, "enabled", g_variant_new_boolean(g_hash_table_contains(on, name)));
		dict_add(&b, "protected", g_variant_new_boolean(s->boot_part || g_strv_contains(protected, name)));
		g_variant_builder_close(&b);
	}
	call_return(c, g_variant_new("(aa{sv})", &b));
}

static void list_services(Call *c)
{
	RUN(NULL, listed, c, "dinitctl", "list");
}

/* The service named by the first argument, or NULL when the call has been failed. */
static Service *service_arg(Call *c, const char *name, gboolean changing)
{
	g_autoptr(Service) s = valid_service_name(name) ? service_load(name) : NULL;
	if (!s || s->template) {
		call_fail(c, ERR_INVALID, "There is no such service");
		return NULL;
	}
	if (changing && (s->boot_part || g_strv_contains(protected, name))) {
		call_fail(c, ERR_NOT_ALLOWED, "The system needs this service");
		return NULL;
	}
	return g_steal_pointer(&s);
}

static void changed_now(void)
{
	emit("Services", "ServicesChanged", NULL);
}

static void acted(gboolean ok, const char *out, const char *err, gpointer call)
{
	changed_now();
	run_answers_call(ok, out, err, call);
}

static void start(Call *c)
{
	const char *name;
	g_variant_get(c->args, "(&s)", &name);
	g_autoptr(Service) s = service_arg(c, name, FALSE);
	if (s)
		RUN(NULL, acted, c, "dinitctl", "start", s->name);
}

static void stop(Call *c)
{
	const char *name;
	g_variant_get(c->args, "(&s)", &name);
	g_autoptr(Service) s = service_arg(c, name, TRUE);
	if (s)
		RUN(NULL, acted, c, "dinitctl", "stop", s->name);
}

static void set_enabled(Call *c)
{
	const char *name;
	gboolean on;
	g_variant_get(c->args, "(&sb)", &name, &on);
	g_autoptr(Service) s = service_arg(c, name, !on);
	if (s)
		RUN(NULL, acted, c, "service", on ? "enable" : "disable", s->name);
}

static void got_logs(gboolean ok, const char *out, const char *err, gpointer call)
{
	if (!ok) {
		const char *nl = strrchr(err, '\n');
		call_fail(call, ERR_FAILED, "%s", nl && nl[1] ? nl + 1 : *err ? err : "The operation failed");
		return;
	}
	gsize n = strlen(out), max = 256 * 1024;
	const char *from = n > max ? out + n - max : out;
	while (n > max && *from && *from++ != '\n') /* whole lines only */
		;
	call_return(call, g_variant_new("(s)", from));
}

static void logs(Call *c)
{
	const char *name;
	g_variant_get(c->args, "(&s)", &name);
	g_autoptr(Service) s = service_arg(c, name, FALSE);
	if (s)
		RUN(NULL, got_logs, c, "service", "logs", s->name);
}

/* dinit-monitor runs a command for each change of the services it is told about. */
static void watch_states(void);
static GSubprocess *monitor;
static gboolean relisted; /* it was ended because of a new list of services */
static guint retry_id, retry = 30;

static gboolean watch_again(gpointer unused)
{
	retry_id = 0;
	watch_states();
	return G_SOURCE_REMOVE;
}

static void monitor_line(GObject *o, GAsyncResult *res, gpointer user)
{
	static Debounce soon;
	g_autoptr(GDataInputStream) in = G_DATA_INPUT_STREAM(o);
	g_autofree char *line = g_data_input_stream_read_line_finish(in, res, NULL, NULL);
	if (!line) {
		g_clear_object(&monitor);
		if (relisted)
			watch_states();
		else {
			retry_id = g_timeout_add_seconds(retry, watch_again, NULL);
			retry = MIN(2 * retry, 3600); /* one service that cannot be loaded ends it every time */
		}
		return;
	}
	retry = 30;
	debounce(&soon, 300, changed_now);
	g_data_input_stream_read_line_async(g_object_ref(in), G_PRIORITY_DEFAULT, NULL, monitor_line, NULL);
}

static void watch_states(void)
{
	g_autoptr(GHashTable) on = enabled_set();
	g_autoptr(GPtrArray) av = g_ptr_array_new_with_free_func(g_free);
	GHashTableIter it;
	gpointer k;
	if (monitor)
		return;
	relisted = FALSE;
	g_ptr_array_add(av, program("dinit-monitor"));
	g_ptr_array_add(av, g_strdup("--command"));
	g_ptr_array_add(av, g_strdup("/usr/bin/echo %n"));
	g_hash_table_iter_init(&it, on);
	while (g_hash_table_iter_next(&it, &k, NULL)) {
		g_autoptr(Service) s = valid_service_name(k) ? service_load(k) : NULL;
		if (s) /* not a link that a removed package left behind */
			g_ptr_array_add(av, g_strdup(k));
	}
	if (av->len == 3)
		return;
	g_ptr_array_add(av, NULL);
	monitor = g_subprocess_newv((const char *const *)av->pdata, G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL);
	if (monitor) {
		GDataInputStream *in = g_data_input_stream_new(g_subprocess_get_stdout_pipe(monitor));
		g_data_input_stream_read_line_async(in, G_PRIORITY_DEFAULT, NULL, monitor_line, NULL);
	}
}

static void links_changed(void)
{
	changed_now();
	retry = 30;
	g_clear_handle_id(&retry_id, g_source_remove);
	relisted = monitor != NULL;
	if (monitor) /* start over with the new list of services */
		g_subprocess_force_exit(monitor);
	else
		watch_states();
}

void services_init(void)
{
	static const Method m[] = {
		{ "Services", "ListServices", FREE, list_services }, { "Services", "Start", ADMIN, start }, { "Services", "Stop", ADMIN, stop },
		{ "Services", "SetEnabled", ADMIN, set_enabled }, { "Services", "Logs", ADMIN, logs }, { 0 }
	};
	methods_add(m);
	watch_path("/etc/dinit.d/boot.d", links_changed);
	watch_path("/etc/dinit.d/login.d", links_changed);
	watch_path("/etc/dinit.d/network.d", links_changed);
	watch_path("/usr/lib/dinit.d", links_changed);
	watch_states();
}
