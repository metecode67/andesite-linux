/* Packages, through quarry. The daemon keeps what "quarry list" says in memory
 * and runs one changing operation at a time, each as a Job object. */
#include "daemon.h"
#include "system-dbus.h"
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#define CONF "/etc/andesite/updates.conf"
#define STATE "/var/lib/andesite/packages.conf"
#define UPLOADS "/var/cache/andesite/uploads"
#define APP_ICONS "/usr/share/andesite/app-icons"
#define DAY 86400

typedef struct {
	char *name, *version, *installed, *available, *update, *summary, *url, *license;
	guint64 size, csize;
	gboolean explicit_;
	GPtrArray *depend, *provide, *command, *app;
} Pkg;

static GPtrArray *pkgs;      /* sorted as quarry prints them */
static GHashTable *by_name;
static gboolean loading, load_again;
static gboolean outside; /* this load is only to see whether somebody else has changed anything */
static Debounce load_soon;
static void load(void);

/* --- jobs --- */

typedef struct {
	guint id, reg;
	char *path, *kind, *state, *message;
	char **names;     /* for people */
	GPtrArray *argv;  /* quarry's arguments */
	char *upload;     /* a private copy of a package file, to be deleted */
	double percent;
	gboolean cancellable, cancelled, automatic;
	GSubprocess *proc;
	GString *errors;
	char *error;      /* the last "error: " reason, even after 64 KiB of output */
	int open;         /* streams and process still to finish */
	GCancellable *reading;
	guint drain;
	gboolean ok;
} Job;

static GQueue queue = G_QUEUE_INIT; /* the head is running */
static guint next_id = 1;

static void job_changed(Job *j)
{
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
	dict_add(&b, "State", g_variant_new_string(j->state));
	dict_add(&b, "Percent", g_variant_new_double(j->percent));
	dict_add(&b, "Message", g_variant_new_string(j->message));
	g_dbus_connection_emit_signal(bus, NULL, j->path, "org.freedesktop.DBus.Properties", "PropertiesChanged",
				      g_variant_new("(sa{sv}as)", BUS_NAME ".Job", &b, NULL), NULL);
}

static void job_set(Job *j, const char *state, double percent, const char *message)
{
	g_free(j->state);
	j->state = g_strdup(state);
	j->percent = percent;
	if (message) {
		g_free(j->message);
		j->message = g_utf8_make_valid(message, -1);
	}
	job_changed(j);
}

static gboolean job_forget(gpointer user)
{
	Job *j = user;
	g_dbus_connection_unregister_object(bus, j->reg);
	g_free(j->path);
	g_free(j->kind);
	g_free(j->state);
	g_free(j->message);
	g_strfreev(j->names);
	g_ptr_array_unref(j->argv);
	g_free(j->upload);
	g_clear_object(&j->proc);
	g_clear_object(&j->reading);
	g_string_free(j->errors, TRUE);
	g_free(j->error);
	g_free(j);
	return G_SOURCE_REMOVE;
}

static void queue_next(void);

static void job_end(Job *j, const char *state, const char *message)
{
	gboolean ok = !strcmp(state, "done");
	job_set(j, state, ok ? 100 : j->percent, message);
	g_dbus_connection_emit_signal(bus, NULL, j->path, BUS_NAME ".Job", "Finished", g_variant_new("(bs)", ok, j->message), NULL);
	g_message("%s: %s%s%s", j->kind, state, ok ? "" : ": ", ok ? "" : j->message);
	if (j->upload)
		unlink(j->upload);
	g_queue_remove(&queue, j);
	g_timeout_add_seconds(30, job_forget, j);
}

/* What was replaced under the running system. */
static void check_reboot(void)
{
	struct utsname u;
	g_autofree char *flag = root_path("/run/andesite/reboot-needed"), *mods = NULL;
	if (opt_root || uname(&u))
		mods = NULL;
	else
		mods = g_strdup_printf("/usr/lib/modules/%s/modules.dep", u.release);
	prop_set("Packages", "RebootNeeded", g_variant_new_boolean(g_file_test(flag, G_FILE_TEST_EXISTS) ||
								   (mods && !g_file_test(mods, G_FILE_TEST_EXISTS) && !is_live())));
}

static void note_reboot(Job *j)
{
	static const char *const deep[] = { "linux", "musl", "dinit", "eudev", "dbus", "andesite-init", "seatd", "glib", NULL };
	for (guint i = 0; i < pkgs->len && !strcmp(j->kind, "upgrade"); i++) {
		Pkg *p = g_ptr_array_index(pkgs, i);
		/* The list is still the one from before the upgrade. */
		if (p->update && g_strv_contains(deep, p->name) && (!j->names[0] || g_strv_contains((const char *const *)j->names, p->name))) {
			write_atomic("/run/andesite/reboot-needed", "\n", 1, 0644, NULL);
			break;
		}
	}
	check_reboot();
}

static void job_part_done(Job *j)
{
	if (--j->open)
		return;
	g_clear_handle_id(&j->drain, g_source_remove);
	const char *err = j->errors->str;
	if (j->ok) {
		note_reboot(j);
		if (!strcmp(j->kind, "refresh")) {
			g_autofree char *now = g_strdup_printf("%" G_GINT64_FORMAT, g_get_real_time() / G_USEC_PER_SEC);
			conf_set(STATE, "last_check", now, NULL);
			prop_set("Packages", "LastCheck", g_variant_new_int64(g_get_real_time() / G_USEC_PER_SEC));
		}
		job_end(j, "done", !strcmp(j->kind, "refresh") ? "Checked for updates" : "Finished");
	} else if (j->cancelled)
		job_end(j, "cancelled", "Cancelled");
	else {
		/* "error: " starts the reason; lines before it are details. */
		const char *last = j->error ? j->error : err;
		if (!j->error)
			for (const char *p = last; (p = strstr(p, "error: ")); p += 7)
				last = p + 7;
		g_autofree char *line = g_strndup(last, strcspn(last, "\n"));
		job_end(j, "failed", *line ? line : "The operation failed");
	}
	load();
	queue_next();
}

static void read_progress(GObject *o, GAsyncResult *res, gpointer user)
{
	Job *j = user;
	g_autoptr(GDataInputStream) in = G_DATA_INPUT_STREAM(o);
	g_autofree char *line = g_data_input_stream_read_line_finish(in, res, NULL, NULL);
	if (!line) {
		job_part_done(j);
		return;
	}
	g_auto(GStrv) f = g_strsplit(line, "\t", 4);
	if (g_strv_length(f) == 4 && !strcmp(f[0], "progress") && !j->cancelled) {
		j->cancellable = *f[2] == '1';
		job_set(j, "running", CLAMP(g_ascii_strtod(f[1], NULL), 0, 100), f[3]);
	}
	g_data_input_stream_read_line_async(g_object_ref(in), G_PRIORITY_DEFAULT, j->reading, read_progress, j);
}

static void read_errors(GObject *o, GAsyncResult *res, gpointer user)
{
	Job *j = user;
	g_autoptr(GDataInputStream) in = G_DATA_INPUT_STREAM(o);
	g_autofree char *line = g_data_input_stream_read_line_finish(in, res, NULL, NULL);
	if (!line) {
		job_part_done(j);
		return;
	}
	if (j->errors->len < 65536)
		g_string_append_printf(j->errors, "%s\n", line);
	const char *reason = NULL;
	for (const char *p = line; (p = strstr(p, "error: ")); p += 7)
		reason = p + 7;
	if (reason) {
		g_free(j->error);
		j->error = g_strndup(reason, 65536);
	}
	g_message("quarry: %s", line);
	g_data_input_stream_read_line_async(g_object_ref(in), G_PRIORITY_DEFAULT, j->reading, read_errors, j);
}

static gboolean stop_reading(gpointer user)
{
	Job *j = user;
	j->drain = 0;
	g_cancellable_cancel(j->reading);
	return G_SOURCE_REMOVE;
}

static void exited(GObject *o, GAsyncResult *res, gpointer user)
{
	Job *j = user;
	j->ok = g_subprocess_wait_check_finish(G_SUBPROCESS(o), res, NULL);
	/* A process that an install script left behind may keep the streams open for ever. */
	if (j->open > 1)
		j->drain = g_timeout_add_seconds(2, stop_reading, j);
	job_part_done(j);
}

static void queue_next(void)
{
	Job *j = g_queue_peek_head(&queue);
	prop_set("Packages", "Busy", g_variant_new_boolean(j != NULL));
	if (!j || strcmp(j->state, "waiting"))
		return;
	/* quarry-debian gets its first list only when somebody asks for it */
	const char *env[] = { "PATH=/usr/bin", "HOME=/root", "LC_ALL=C.UTF-8", j->automatic ? "QUARRY_AUTOMATIC=1" : NULL, NULL };
	g_autoptr(GSubprocessLauncher) l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_PIPE);
	g_autoptr(GError) error = NULL;
	g_subprocess_launcher_set_environ(l, (char **)env);
	j->proc = g_subprocess_launcher_spawnv(l, (const char *const *)j->argv->pdata, &error);
	if (!j->proc) {
		job_end(j, "failed", error->message);
		queue_next();
		return;
	}
	j->cancellable = TRUE;
	job_set(j, "running", -1, !strcmp(j->kind, "refresh") ? "Checking for updates" : "Preparing");
	j->open = 3;
	j->reading = g_cancellable_new();
	g_data_input_stream_read_line_async(g_data_input_stream_new(g_subprocess_get_stdout_pipe(j->proc)), 0, j->reading, read_progress, j);
	g_data_input_stream_read_line_async(g_data_input_stream_new(g_subprocess_get_stderr_pipe(j->proc)), 0, j->reading, read_errors, j);
	g_subprocess_wait_check_async(j->proc, NULL, exited, j);
}

static gboolean queue_idle(gpointer unused)
{
	queue_next();
	return G_SOURCE_REMOVE;
}

/* A job object is not in the method table: it answers for itself. */
static void job_call(GDBusConnection *b, const char *sender, const char *path, const char *iface, const char *method, GVariant *args,
		     GDBusMethodInvocation *inv, gpointer user);

static void job_uid(GObject *o, GAsyncResult *res, gpointer user)
{
	GDBusMethodInvocation *inv = user;
	g_autoptr(GVariant) v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), res, NULL);
	guint32 uid = 0;
	Job *j = NULL;
	if (v)
		g_variant_get(v, "(u)", &uid);
	for (GList *l = queue.head; l; l = l->next)
		if (!strcmp(((Job *)l->data)->path, g_dbus_method_invocation_get_object_path(inv)))
			j = l->data;
	if (!v || !auth_privileged(g_dbus_method_invocation_get_sender(inv), uid)) {
		g_dbus_method_invocation_return_dbus_error(inv, "org.andesite.Error.AuthRequired", "This needs the password of an administrator");
		return;
	}
	if (!j || j->cancelled) {
		g_dbus_method_invocation_return_value(inv, NULL); /* over already */
		return;
	}
	if (!strcmp(j->state, "waiting")) {
		job_end(j, "cancelled", "Cancelled");
		queue_next();
	} else if (j->cancellable) {
		j->cancelled = TRUE;
		job_set(j, "running", j->percent, "Cancelling");
		g_subprocess_send_signal(j->proc, SIGINT);
	} else {
		g_dbus_method_invocation_return_dbus_error(inv, "org.andesite.Error.Busy", "Files are being changed; this cannot be stopped now");
		return;
	}
	g_dbus_method_invocation_return_value(inv, NULL);
}

static void job_call(GDBusConnection *b, const char *sender, const char *path, const char *iface, const char *method, GVariant *args,
		     GDBusMethodInvocation *inv, gpointer user)
{
	g_dbus_connection_call(b, "org.freedesktop.DBus", "/", "org.freedesktop.DBus", "GetConnectionUnixUser", g_variant_new("(s)", sender),
			       G_VARIANT_TYPE("(u)"), 0, 5000, NULL, job_uid, inv);
}

static GVariant *job_get(GDBusConnection *b, const char *sender, const char *path, const char *iface, const char *name, GError **e, gpointer user)
{
	Job *j = user;
	if (!strcmp(name, "Kind"))
		return g_variant_new_string(j->kind);
	if (!strcmp(name, "Packages"))
		return g_variant_new_strv((const char *const *)j->names, -1);
	if (!strcmp(name, "State"))
		return g_variant_new_string(j->state);
	if (!strcmp(name, "Percent"))
		return g_variant_new_double(j->percent);
	return g_variant_new_string(j->message);
}

/* `args` ends with NULL and holds what follows quarry's own options. */
static Job *job_new(const char *kind, const char *command, const char *const *args, const char *const *names)
{
	static const GDBusInterfaceVTable vt = { job_call, job_get, NULL, { 0 } };
	Job *j = g_new0(Job, 1);
	j->id = next_id++;
	j->path = g_strdup_printf(OBJECT_PATH "/job/%u", j->id);
	j->kind = g_strdup(kind);
	j->state = g_strdup("waiting");
	j->message = g_strdup("Waiting");
	j->percent = -1;
	j->names = g_strdupv((char **)names);
	j->errors = g_string_new(NULL);
	j->argv = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(j->argv, program("quarry"));
	if (opt_root) {
		g_ptr_array_add(j->argv, g_strdup("--root"));
		g_ptr_array_add(j->argv, g_strdup(opt_root));
	}
	g_ptr_array_add(j->argv, g_strdup("--porcelain"));
	g_ptr_array_add(j->argv, g_strdup("--yes"));
	if (!strcmp(command, "upgrade"))
		g_ptr_array_add(j->argv, g_strdup("--no-refresh")); /* install what was shown */
	if (!strcmp(command, "remove"))
		g_ptr_array_add(j->argv, g_strdup("--autoremove"));
	g_ptr_array_add(j->argv, g_strdup(command));
	g_ptr_array_add(j->argv, g_strdup("--"));
	for (; *args; args++)
		g_ptr_array_add(j->argv, g_strdup(*args));
	g_ptr_array_add(j->argv, NULL);
	j->reg = g_dbus_connection_register_object(bus, j->path, asd_system1_job_interface_info(), &vt, j, NULL, NULL);
	g_queue_push_tail(&queue, j);
	g_idle_add(queue_idle, NULL); /* after the caller has the object path */
	return j;
}

/* --- the package list --- */

static void pkg_free(Pkg *p)
{
	g_free(p->name);
	g_free(p->version);
	g_free(p->installed);
	g_free(p->available);
	g_free(p->update);
	g_free(p->summary);
	g_free(p->url);
	g_free(p->license);
	g_ptr_array_unref(p->depend);
	g_ptr_array_unref(p->provide);
	g_ptr_array_unref(p->command);
	g_ptr_array_unref(p->app);
	g_free(p);
}

static Pkg *pkg_new(void)
{
	Pkg *p = g_new0(Pkg, 1);
	p->depend = g_ptr_array_new_with_free_func(g_free);
	p->provide = g_ptr_array_new_with_free_func(g_free);
	p->command = g_ptr_array_new_with_free_func(g_free);
	p->app = g_ptr_array_new_with_free_func(g_free);
	return p;
}

static void parse_list(const char *out)
{
	g_auto(GStrv) lines = g_strsplit(out, "\n", -1);
	Pkg *p = NULL;
	guint updates = 0;
	g_hash_table_remove_all(by_name);
	g_ptr_array_set_size(pkgs, 0);
	for (char **l = lines; *l; l++) {
		char *v = strstr(*l, " = ");
		if (!v) {
			p = NULL;
			continue;
		}
		*v = 0;
		v += 3;
		const char *k = *l;
		if (!p) {
			if (strcmp(k, "name"))
				continue;
			p = pkg_new();
			p->name = g_strdup(v);
			g_ptr_array_add(pkgs, p);
			g_hash_table_insert(by_name, p->name, p);
		} else if (!strcmp(k, "version")) p->version = g_strdup(v);
		else if (!strcmp(k, "installed")) p->installed = g_strdup(v);
		else if (!strcmp(k, "available")) p->available = g_strdup(v);
		else if (!strcmp(k, "update")) p->update = g_strdup(v), updates++;
		else if (!strcmp(k, "summary")) p->summary = g_strdup(v);
		else if (!strcmp(k, "url")) p->url = g_strdup(v);
		else if (!strcmp(k, "license")) p->license = g_strdup(v);
		else if (!strcmp(k, "size")) p->size = g_ascii_strtoull(v, NULL, 10);
		else if (!strcmp(k, "csize")) p->csize = g_ascii_strtoull(v, NULL, 10);
		else if (!strcmp(k, "reason")) p->explicit_ = !strcmp(v, "explicit");
		else if (!strcmp(k, "depend")) g_ptr_array_add(p->depend, g_strdup(v));
		else if (!strcmp(k, "provide")) g_ptr_array_add(p->provide, g_strdup(v));
		else if (!strcmp(k, "command")) g_ptr_array_add(p->command, g_strdup(v));
		else if (!strcmp(k, "app")) g_ptr_array_add(p->app, g_strdup(v));
	}
	prop_set("Packages", "Updates", g_variant_new_uint32(updates));
}

static void maybe_auto(void);

static void loaded(gboolean ok, const char *out, const char *err, gpointer unused)
{
	static char *before;
	loading = FALSE;
	if (ok) {
		g_autofree char *sum = g_compute_checksum_for_string(G_CHECKSUM_SHA256, out, -1);
		if (!outside || g_strcmp0(sum, before)) {
			parse_list(out);
			emit("Packages", "Changed", NULL);
		}
		g_free(before);
		before = g_steal_pointer(&sum);
		maybe_auto();
	}
	outside = FALSE;
	if (load_again) {
		load_again = FALSE;
		load();
	}
}

static void load(void)
{
	if (loading) {
		load_again = TRUE;
		return;
	}
	loading = TRUE;
	if (opt_root)
		RUN(NULL, loaded, NULL, "quarry", "--root", opt_root, "--porcelain", "list");
	else
		RUN(NULL, loaded, NULL, "quarry", "--porcelain", "list");
}

static void load_outside(void)
{
	outside |= !loading;
	load();
}

static void outside_change(void) /* quarry on the command line, or the last files of our own job */
{
	if (g_queue_is_empty(&queue))
		debounce(&load_soon, 1000, load_outside);
}

/* "foo>=1.2" -> foo; free it */
static char *dep_name(const char *dep)
{
	return g_strndup(dep, strcspn(dep, "<>="));
}

static gboolean provides(const Pkg *p, const char *name)
{
	if (!strcmp(p->name, name))
		return TRUE;
	for (guint i = 0; i < p->provide->len; i++) {
		g_autofree char *n = dep_name(g_ptr_array_index(p->provide, i));
		if (!strcmp(n, name))
			return TRUE;
	}
	return FALSE;
}

/* --- queries --- */

static GVariant *str(const char *s)
{
	return s && g_utf8_validate(s, -1, NULL) ? g_variant_new_string(s) : g_variant_new_string("");
}

static void common(GVariantBuilder *b, const Pkg *p)
{
	dict_add(b, "name", str(p->name));
	dict_add(b, "version", str(p->installed ? p->installed : p->version));
	dict_add(b, "summary", str(p->summary));
	dict_add(b, "installed", g_variant_new_boolean(p->installed != NULL));
	dict_add(b, "update", str(p->update));
	dict_add(b, "size", g_variant_new_uint64(p->installed ? p->size : p->csize));
}

static GVariant *app_icon(const Pkg *p, const char *id, const char *icon)
{
	if (!p->installed && g_str_has_suffix(id, ".desktop") && !strchr(id, '/')) {
		static const char *const ext[] = { "svg", "png" };
		for (gsize i = 0; i < 2; i++) {
			g_autofree char *f = g_strdup_printf(APP_ICONS "/%.*s.%s", (int)strlen(id) - 8, id, ext[i]), *full = root_path(f);
			if (g_file_test(full, G_FILE_TEST_IS_REGULAR))
				return g_variant_new_string(full);
		}
	}
	return str(icon);
}

static void list_apps(Call *c)
{
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < pkgs->len; i++) {
		Pkg *p = g_ptr_array_index(pkgs, i);
		for (guint k = 0; k < p->app->len; k++) {
			g_auto(GStrv) f = g_strsplit(g_ptr_array_index(p->app, k), "\t", 5); /* id, name, summary, categories, icon */
			if (g_strv_length(f) != 5)
				continue;
			g_auto(GStrv) cats = g_strsplit(f[3], ";", -1);
			g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
			dict_add(&b, "package", str(p->name));
			dict_add(&b, "id", str(f[0]));
			dict_add(&b, "name", str(f[1]));
			dict_add(&b, "summary", str(*f[2] ? f[2] : p->summary));
			dict_add(&b, "categories", g_utf8_validate(f[3], -1, NULL) && *f[3] ? g_variant_new_strv((const char *const *)cats, -1)
											   : g_variant_new_strv(NULL, 0));
			dict_add(&b, "icon", app_icon(p, f[0], f[4]));
			dict_add(&b, "version", str(p->installed ? p->installed : p->version));
			dict_add(&b, "installed", g_variant_new_boolean(p->installed != NULL));
			dict_add(&b, "size", g_variant_new_uint64(p->installed ? p->size : p->csize));
			g_variant_builder_close(&b);
		}
	}
	call_return(c, g_variant_new("(aa{sv})", &b));
}

static gboolean contains(const char *hay, const char *needle_folded)
{
	g_autofree char *h = hay ? g_utf8_casefold(hay, -1) : NULL;
	return h && strstr(h, needle_folded);
}

static void search(Call *c)
{
	const char *text;
	g_variant_get(c->args, "(&s)", &text);
	if (strlen(text) > 200) {
		call_fail(c, ERR_INVALID, "The search text is too long");
		return;
	}
	g_autofree char *folded = g_utf8_casefold(text, -1);
	g_auto(GStrv) words = g_strsplit_set(folded, " \t", -1);
	GVariantBuilder b;
	guint n = 0;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	/* The name itself, then names that start with the text, then the rest. */
	for (int pass = 0; pass < 3; pass++)
		for (guint i = 0; i < pkgs->len && n < 200; i++) {
			Pkg *p = g_ptr_array_index(pkgs, i);
			gboolean all = TRUE;
			int rank = !strcmp(p->name, folded) ? 0 : g_str_has_prefix(p->name, folded) ? 1 : 2;
			if (rank != pass)
				continue;
			for (char **w = words; all && *w; w++) {
				gboolean hit = !**w || contains(p->name, *w) || contains(p->summary, *w);
				for (guint k = 0; !hit && k < p->app->len; k++)
					hit = contains(g_ptr_array_index(p->app, k), *w);
				all = hit;
			}
			if (!all)
				continue;
			n++;
			g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
			common(&b, p);
			g_variant_builder_close(&b);
		}
	call_return(c, g_variant_new("(aa{sv})", &b));
}

static void list_installed(Call *c)
{
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < pkgs->len; i++) {
		Pkg *p = g_ptr_array_index(pkgs, i);
		if (!p->installed)
			continue;
		g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
		common(&b, p);
		dict_add(&b, "explicit", g_variant_new_boolean(p->explicit_));
		g_variant_builder_close(&b);
	}
	call_return(c, g_variant_new("(aa{sv})", &b));
}

static void list_updates(Call *c)
{
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < pkgs->len; i++) {
		Pkg *p = g_ptr_array_index(pkgs, i);
		if (!p->update)
			continue;
		g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
		dict_add(&b, "name", str(p->name));
		dict_add(&b, "installed", str(p->installed));
		dict_add(&b, "version", str(p->update));
		dict_add(&b, "summary", str(p->summary));
		dict_add(&b, "size", g_variant_new_uint64(p->csize));
		g_variant_builder_close(&b);
	}
	call_return(c, g_variant_new("(aa{sv})", &b));
}

typedef struct { Call *c; char *name; } Named;

static void got_files(gboolean ok, const char *out, const char *err, gpointer user)
{
	Named *n = user;
	Call *c = n->c;
	g_autofree char *name = n->name;
	Pkg *p = g_hash_table_lookup(by_name, name);
	GVariantBuilder b, files, by;
	g_free(n);
	if (!p) {
		call_fail(c, ERR_INVALID, "There is no package %s", name);
		return;
	}
	g_variant_builder_init(&files, G_VARIANT_TYPE_STRING_ARRAY);
	g_auto(GStrv) lines = g_strsplit(ok ? out : "", "\n", -1);
	guint count = 0;
	for (char **l = lines; *l && count < 5000; l++)
		if (**l && !g_str_has_suffix(*l, "/")) {
			g_variant_builder_add(&files, "s", *l);
			count++;
		}
	g_variant_builder_init(&by, G_VARIANT_TYPE_STRING_ARRAY);
	for (guint i = 0; i < pkgs->len; i++) {
		Pkg *q = g_ptr_array_index(pkgs, i);
		for (guint k = 0; q->installed && k < q->depend->len; k++) {
			g_autofree char *d = dep_name(g_ptr_array_index(q->depend, k));
			if (provides(p, d)) {
				g_variant_builder_add(&by, "s", q->name);
				break;
			}
		}
	}
	g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
	common(&b, p);
	dict_add(&b, "url", str(p->url));
	dict_add(&b, "license", str(p->license));
	dict_add(&b, "depends", g_variant_new_strv((const char *const *)p->depend->pdata, p->depend->len));
	dict_add(&b, "required_by", g_variant_builder_end(&by));
	dict_add(&b, "installed_size", g_variant_new_uint64(p->size));
	dict_add(&b, "explicit", g_variant_new_boolean(p->installed && p->explicit_));
	dict_add(&b, "files", g_variant_builder_end(&files));
	call_return(c, g_variant_new("(a{sv})", &b));
}

static void details(Call *c)
{
	const char *name;
	g_variant_get(c->args, "(&s)", &name);
	Pkg *p = valid_package_name(name) ? g_hash_table_lookup(by_name, name) : NULL;
	if (!p) {
		call_fail(c, ERR_INVALID, "There is no such package");
		return;
	}
	Named *n = g_new0(Named, 1);
	n->c = c;
	n->name = g_strdup(name);
	if (!p->installed)
		got_files(FALSE, "", "", n);
	else if (opt_root)
		RUN(NULL, got_files, n, "quarry", "--root", opt_root, "files", "--", name);
	else
		RUN(NULL, got_files, n, "quarry", "files", "--", name);
}

static void got_owner(gboolean ok, const char *out, const char *err, gpointer call)
{
	/* "/usr/bin/foo: package 1.0-1" */
	const char *nl = strchr(out, '\n');
	g_autofree char *line = g_strndup(out, nl ? (gsize)(nl - out) : strlen(out));
	char *sp = strrchr(line, ' '), *name = NULL;
	if (ok && sp) {
		*sp = 0;
		name = strrchr(line, ' ');
	}
	call_return(call, g_variant_new("(s)", name && valid_package_name(name + 1) ? name + 1 : ""));
}

static void owner_of(Call *c)
{
	const char *path;
	g_variant_get(c->args, "(&s)", &path);
	if (*path != '/' || strlen(path) >= 4096) {
		call_fail(c, ERR_INVALID, "Not an absolute path");
		return;
	}
	if (opt_root)
		RUN(NULL, got_owner, c, "quarry", "--root", opt_root, "owner", "--", path);
	else
		RUN(NULL, got_owner, c, "quarry", "owner", "--", path);
}

static void provider_of(Call *c)
{
	const char *cmd;
	GVariantBuilder b;
	g_variant_get(c->args, "(&s)", &cmd);
	g_variant_builder_init(&b, G_VARIANT_TYPE_STRING_ARRAY);
	for (guint i = 0; i < pkgs->len; i++) {
		Pkg *p = g_ptr_array_index(pkgs, i);
		if (p->available && g_ptr_array_find_with_equal_func(p->command, cmd, g_str_equal, NULL))
			g_variant_builder_add(&b, "s", p->name);
	}
	call_return(c, g_variant_new("(as)", &b));
}

/* --- changes --- */

static void return_job(Call *c, Job *j)
{
	g_message("uid %u: %s job %u", c->uid, j->kind, j->id);
	call_return(c, g_variant_new("(o)", j->path));
}

/* One that somebody asked for does more than the daily one (see queue_next), so it never becomes that, and
 * comes after it when that runs already. */
static Job *refresh_job(gboolean automatic)
{
	static const char *const none[] = { NULL };
	for (GList *l = queue.head; l; l = l->next)
		if (!strcmp(((Job *)l->data)->kind, "refresh")) {
			Job *j = l->data;
			if (!automatic && !strcmp(j->state, "waiting"))
				j->automatic = FALSE;
			if (automatic || !j->automatic)
				return j;
		}
	Job *j = job_new("refresh", "sync", none, none);
	j->automatic = automatic;
	return j;
}

static void refresh(Call *c)
{
	return_job(c, refresh_job(FALSE));
}

/* A package file belongs to the caller, who could swap it at any time. So take a private copy,
 * from a descriptor of a file the caller is allowed to read. */
static char *take_upload(uid_t uid, const char *path, guint number, GError **error)
{
	g_autofree char *dir = root_path(UPLOADS);
	struct stat st;
	int in = open(path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC), out = -1;
	char *copy = NULL;
	if (in < 0 || fstat(in, &st)) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot open the package file: %s", g_strerror(errno));
	} else if (!S_ISREG(st.st_mode) || (st.st_uid != uid && !(st.st_mode & S_IROTH) && uid)) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "This is not a package file of yours");
	} else if (st.st_size > 2ll << 30) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "The package file is too large");
	} else {
		g_mkdir_with_parents(dir, 0700);
		/* quarry goes by the end of the name */
		copy = g_strdup_printf("%s/%u.%s", dir, number, g_str_has_suffix(path, ".deb") ? "deb" : "qpk");
		unlink(copy);
		out = open(copy, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
		ssize_t n = -1;
		gint64 total = 0;
		char *buf = g_malloc(1 << 20);
		while (out >= 0) {
			do
				n = read(in, buf, 1 << 20);
			while (n < 0 && errno == EINTR);
			if (n <= 0 || (total += n) > 2ll << 30)
				break;
			for (ssize_t off = 0; off < n;) {
				ssize_t w = write(out, buf + off, (size_t)(n - off));
				if (w < 0 && errno == EINTR)
					continue;
				if (w <= 0) {
					if (!w) errno = EIO;
					n = -1;
					break;
				}
				off += w;
			}
			if (n < 0)
				break;
		}
		g_free(buf);
		if (n != 0) {
			g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot copy the package file: %s", g_strerror(errno));
			unlink(copy);
			g_clear_pointer(&copy, g_free);
		}
	}
	if (in >= 0)
		close(in);
	if (out >= 0)
		close(out);
	return copy;
}

typedef struct { uid_t uid; char *path; guint number; } Upload;

static void upload_free(gpointer p)
{
	g_free(((Upload *)p)->path);
	g_free(p);
}

static void upload_thread(GTask *t, gpointer src, gpointer data, GCancellable *cancel)
{
	Upload *u = data;
	g_autoptr(GError) error = NULL;
	char *copy = take_upload(u->uid, u->path, u->number, &error);
	if (copy)
		g_task_return_pointer(t, copy, g_free);
	else
		g_task_return_error(t, g_steal_pointer(&error));
}

static void uploaded(GObject *o, GAsyncResult *res, gpointer user)
{
	Call *c = user;
	g_autofree const char **names = NULL;
	g_autoptr(GError) error = NULL;
	char *copy = g_task_propagate_pointer(G_TASK(res), &error);
	if (!copy) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	g_variant_get(c->args, "(^a&s)", &names);
	g_autofree char *base = g_path_get_basename(names[0]);
	const char *args[] = { copy, NULL }, *shown[] = { base, NULL };
	Job *j = job_new("install", "install", args, shown);
	j->upload = copy;
	return_job(c, j);
}

static gboolean names_ok(Call *c, const char *const *names, gboolean may_be_empty)
{
	guint n = g_strv_length((char **)names);
	if (n > 500 || (!n && !may_be_empty)) {
		call_fail(c, ERR_INVALID, n ? "Too many packages" : "No package was named");
		return FALSE;
	}
	for (guint i = 0; i < n; i++)
		if (!valid_package_name(names[i])) {
			call_fail(c, ERR_INVALID, "Not the name of a package");
			return FALSE;
		}
	return TRUE;
}

static gboolean is_installed(const char *name)
{
	Pkg *p = g_hash_table_lookup(by_name, name);
	return p && p->installed;
}

static void install(Call *c)
{
	static guint uploads;
	g_autofree const char **names = NULL;
	g_variant_get(c->args, "(^a&s)", &names);
	if (names[0] && !names[1] && names[0][0] == '/') {
		Upload *u = g_new0(Upload, 1);
		u->uid = c->uid;
		u->path = g_strdup(names[0]);
		u->number = ++uploads;
		g_autoptr(GTask) t = g_task_new(NULL, NULL, uploaded, c); /* up to 2 GiB, perhaps from a slow stick */
		g_task_set_task_data(t, u, upload_free);
		g_task_run_in_thread(t, upload_thread);
		return;
	}
	if (!names_ok(c, names, FALSE))
		return;
	for (int i = 0; names[i]; i++)
		/* quarry's helper makes packages of another distribution only when they are wanted */
		if (!g_hash_table_contains(by_name, names[i]) && !(g_str_has_prefix(names[i], "debian-") && is_installed("quarry-debian"))) {
			call_fail(c, ERR_INVALID, "There is no package %s", names[i]);
			return;
		}
	return_job(c, job_new("install", "install", names, names));
}

static void do_remove(Call *c)
{
	/* The system would not start, or could not be repaired, without these. */
	static const char *const keep[] = { "base", "andesite-base", "andesite-init", "musl", "quarry", "dinit", "bash", "coreutils", "linux",
					    "andesite-shell", "andesited", "dbus", NULL };
	g_autofree const char **names = NULL;
	g_variant_get(c->args, "(^a&s)", &names);
	if (!names_ok(c, names, FALSE))
		return;
	for (int i = 0; names[i]; i++) {
		Pkg *p = g_hash_table_lookup(by_name, names[i]);
		if (!p || !p->installed) {
			call_fail(c, ERR_INVALID, "%s is not installed", names[i]);
			return;
		}
		if (g_strv_contains(keep, names[i])) {
			call_fail(c, ERR_NOT_ALLOWED, "The system needs %s", names[i]);
			return;
		}
	}
	return_job(c, job_new("remove", "remove", names, names));
}

static void upgrade(Call *c)
{
	g_autofree const char **names = NULL;
	g_variant_get(c->args, "(^a&s)", &names);
	if (names_ok(c, names, TRUE))
		return_job(c, job_new("upgrade", "upgrade", names, names));
}

/* --- automatic checks --- */

static gboolean auto_pending; /* a refresh we started; install afterwards if wished */

static gboolean due(void)
{
	g_autofree char *t = conf_get(STATE, "last_check");
	gint64 last = t ? g_ascii_strtoll(t, NULL, 10) : 0, now = g_get_real_time() / G_USEC_PER_SEC;
	return now - last >= DAY || last > now + DAY;
}

static gboolean auto_check(gpointer unused)
{
	if (prop_bool("Packages", "AutoCheck") && !is_live() && due() && !strcmp(prop_string("Network", "State"), "online")) {
		refresh_job(TRUE);
		auto_pending = TRUE;
	}
	return G_SOURCE_CONTINUE;
}

static gboolean auto_check_once(gpointer unused)
{
	auto_check(NULL);
	return G_SOURCE_REMOVE;
}

void network_online(void)
{
	static guint id;
	if (!opt_root && !id)
		id = g_timeout_add_seconds(60, auto_check_once, NULL); /* let the login finish first */
}

static void maybe_auto(void)
{
	static const char *const none[] = { NULL };
	if (!auto_pending || !g_queue_is_empty(&queue))
		return;
	auto_pending = FALSE;
	for (guint i = 0; prop_bool("Packages", "AutoInstall") && i < pkgs->len; i++)
		if (((Pkg *)g_ptr_array_index(pkgs, i))->update) {
			job_new("upgrade", "upgrade", none, none)->automatic = TRUE;
			break;
		}
}

static void set_option(Call *c, const char *key, const char *prop)
{
	gboolean on;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(b)", &on);
	if (!conf_set(CONF, key, on ? "yes" : "no", &error)) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	prop_set("Packages", prop, g_variant_new_boolean(on));
	call_return(c, NULL);
}

static void set_auto_check(Call *c)
{
	set_option(c, "auto_check", "AutoCheck");
}

static void set_auto_install(Call *c)
{
	set_option(c, "auto_install", "AutoInstall");
}

void packages_init(void)
{
	static const Method m[] = {
		{ "Packages", "Refresh", FREE, refresh }, { "Packages", "ListApps", FREE, list_apps }, { "Packages", "Search", FREE, search },
		{ "Packages", "Details", FREE, details }, { "Packages", "ListInstalled", FREE, list_installed },
		{ "Packages", "ListUpdates", FREE, list_updates }, { "Packages", "OwnerOf", FREE, owner_of },
		{ "Packages", "ProviderOf", FREE, provider_of }, { "Packages", "Install", ADMIN, install },
		{ "Packages", "Remove", ADMIN, do_remove }, { "Packages", "Upgrade", ADMIN, upgrade },
		{ "Packages", "SetAutoCheck", ADMIN, set_auto_check }, { "Packages", "SetAutoInstall", ADMIN, set_auto_install }, { 0 }
	};
	g_autofree char *check = conf_get(CONF, "auto_check"), *inst = conf_get(CONF, "auto_install"), *last = conf_get(STATE, "last_check");
	methods_add(m);
	pkgs = g_ptr_array_new_with_free_func((GDestroyNotify)pkg_free);
	by_name = g_hash_table_new(g_str_hash, g_str_equal);
	prop_set("Packages", "AutoCheck", g_variant_new_boolean(!check || !strcmp(check, "yes")));
	prop_set("Packages", "AutoInstall", g_variant_new_boolean(inst && !strcmp(inst, "yes")));
	prop_set("Packages", "LastCheck", g_variant_new_int64(last ? g_ascii_strtoll(last, NULL, 10) : 0));
	check_reboot();
	watch_path("/var/lib/quarry/installed", outside_change);
	watch_path("/var/lib/quarry/repos", outside_change);
	if (!opt_root)
		g_timeout_add_seconds(3600, auto_check, NULL);
	load();
}
