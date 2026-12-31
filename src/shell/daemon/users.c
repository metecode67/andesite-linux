/* User accounts, with the tools of shadow. */
#include "daemon.h"
#include <crypt.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <stdio.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#define ICONS "/var/lib/andesite/icons"
#define AUTOLOGIN "/etc/andesite/autologin"

static gboolean is_person(const User *u)
{
	return u->uid >= 1000 && u->uid < 60000;
}

/* /etc/passwd fields: at most one ':' away from another account. */
static gboolean valid_full_name(const char *s)
{
	return valid_text(s, 100) && !strpbrk(s, ":,=\"\\/<>&");
}

static gboolean valid_password(const char *s)
{
	return *s && strlen(s) <= 256 && g_utf8_validate(s, -1, NULL) && !strpbrk(s, "\n\r");
}

static GPtrArray *people(void)
{
	GPtrArray *a = g_ptr_array_new_with_free_func((GDestroyNotify)user_free);
	g_autofree char *path = root_path("/etc/passwd");
	FILE *f = fopen(path, "re");
	for (struct passwd *p; f && (p = fgetpwent(f));) {
		User *u = g_new0(User, 1);
		u->name = g_strdup(p->pw_name);
		u->full_name = g_strndup(p->pw_gecos, strcspn(p->pw_gecos, ","));
		u->home = g_strdup(p->pw_dir);
		u->shell = g_strdup(p->pw_shell);
		u->uid = p->pw_uid;
		u->gid = p->pw_gid;
		if (is_person(u))
			g_ptr_array_add(a, u);
		else
			user_free(u);
	}
	if (f)
		fclose(f);
	return a;
}

static char *shadow_line(const char *user)
{
	g_autofree char *t = read_text("/etc/shadow");
	g_auto(GStrv) lines = g_strsplit(t ? t : "", "\n", -1);
	gsize n = strlen(user);
	char *found = NULL;
	for (char **l = lines; *l; l++) {
		if (!strncmp(*l, user, n) && (*l)[n] == ':')
			found = g_strdup(*l + n + 1);
		wipe(*l);
	}
	wipe(t);
	return found;
}

static void list_users(Call *c)
{
	g_autoptr(GPtrArray) a = people();
	g_autofree char *autologin = read_text(AUTOLOGIN);
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < a->len; i++) {
		User *u = g_ptr_array_index(a, i);
		g_autofree char *icon = g_strdup_printf(ICONS "/%s.png", u->name), *file = root_path(icon), *sh = shadow_line(u->name);
		g_autofree char *full = g_utf8_make_valid(u->full_name, -1);
		g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
		dict_add(&b, "name", g_variant_new_string(u->name));
		dict_add(&b, "full_name", g_variant_new_string(full));
		dict_add(&b, "uid", g_variant_new_uint32(u->uid));
		dict_add(&b, "admin", g_variant_new_boolean(user_in_group(u->name, "wheel")));
		dict_add(&b, "icon", g_variant_new_string(g_file_test(file, G_FILE_TEST_IS_REGULAR) ? file : ""));
		dict_add(&b, "autologin", g_variant_new_boolean(!g_strcmp0(autologin, u->name)));
		dict_add(&b, "has_password", g_variant_new_boolean(sh && *sh != ':'));
		g_variant_builder_close(&b);
		wipe(sh);
	}
	call_return(c, g_variant_new("(aa{sv})", &b));
}

static void changed(void)
{
	emit("Users", "UsersChanged", NULL);
}

static void done(gboolean ok, const char *out, const char *err, gpointer call)
{
	changed();
	run_answers_call(ok, out, err, call);
}

/* The account a method is about; NULL when the call has been failed. */
static User *person_arg(Call *c, const char *name)
{
	g_autoptr(User) u = valid_user_name(name) ? user_by_name(name) : NULL;
	if (!u || !is_person(u)) {
		call_fail(c, ERR_INVALID, "There is no such user");
		return NULL;
	}
	return g_steal_pointer(&u);
}

static gboolean own_or_admin(Call *c, const User *u)
{
	return u->uid == c->uid || call_admin(c);
}

static guint leaving; /* administrators that a running program is taking away */

/* Would there be no administrator left without one more of them? */
static gboolean last_admin(void)
{
	g_autoptr(GPtrArray) a = people();
	guint n = 0;
	for (guint i = 0; i < a->len; i++)
		n += user_in_group(((User *)g_ptr_array_index(a, i))->name, "wheel");
	return n <= 1 + leaving;
}

static void admin_left(gboolean ok, const char *out, const char *err, gpointer call)
{
	leaving--;
	done(ok, out, err, call);
}

/* The same lock as shadow's own tools: a hard link to /etc/shadow.lock holding our PID. */
static char *shadow_lock(void)
{
	char *lock = root_path("/etc/shadow.lock");
	g_autofree char *mine = g_strdup_printf("%s.%d", lock, getpid()), *pid = g_strdup_printf("%d", getpid());
	for (int tries = 0; tries < 20; tries++) {
		unlink(mine);
		int fd = open(mine, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (fd >= 0) {
			gboolean ok = write(fd, pid, strlen(pid) + 1) > 0;
			close(fd);
			ok = ok && !link(mine, lock);
			unlink(mine);
			if (ok)
				return lock;
			g_autofree char *who = NULL;
			int owner = g_file_get_contents(lock, &who, NULL, NULL) ? atoi(who) : 0;
			if (owner == getpid() || (owner > 0 && kill(owner, 0) && errno == ESRCH))
				unlink(lock); /* its owner is gone; we are here only once, so our own PID is one from before a restart */
		}
		g_usleep(50000);
	}
	g_free(lock);
	return NULL;
}

/* Edits shadow directly so that neither the password nor its hash is ever in an argument list. */
static gboolean store_password(const char *user, const char *password, GError **error)
{
	static const char set[] = "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
	guint8 rnd[16];
	char salt[64] = "$6$rounds=50000$";
	gsize at = strlen(salt);
	if (getrandom(rnd, sizeof rnd, 0) != sizeof rnd) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "No random numbers");
		return FALSE;
	}
	for (gsize i = 0; i < sizeof rnd; i++)
		salt[at++] = set[rnd[i] & 63];
	salt[at] = 0;
	struct crypt_data *cd = g_new0(struct crypt_data, 1);
	const char *h = crypt_r(password, salt, cd);
	g_autofree char *hash = h && *h == '$' ? g_strdup(h) : NULL;
	explicit_bzero(cd, sizeof *cd);
	g_free(cd);
	g_autofree char *lock = hash ? shadow_lock() : NULL;
	if (!lock) {
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, hash ? "The password file is in use" : "Cannot hash the password");
		return FALSE;
	}
	g_autofree char *t = read_text("/etc/shadow"), *full = root_path("/etc/shadow");
	g_auto(GStrv) lines = g_strsplit(t ? t : "", "\n", -1);
	GString *s = g_string_new(NULL);
	gsize n = strlen(user);
	gboolean found = FALSE;
	struct stat st;
	for (char **l = lines; *l; l++) {
		if (!strncmp(*l, user, n) && (*l)[n] == ':') {
			g_auto(GStrv) f = g_strsplit(*l, ":", 9);
			if (g_strv_length(f) == 9 && !found) {
				/* name:hash:last change:min:max:warn:inactive:expire:flag */
				g_string_append_printf(s, "%s:%s:%ld:%s:%s:%s:%s:%s:%s\n", f[0], hash, (long)(time(NULL) / 86400), f[3], f[4], f[5],
						       f[6], f[7], f[8]);
				found = TRUE;
				continue;
			}
		}
		if (**l)
			g_string_append_printf(s, "%s\n", *l);
	}
	gboolean ok = found && !stat(full, &st) && write_atomic("/etc/shadow", s->str, s->len, st.st_mode & 07777, error);
	if (ok && chown(full, st.st_uid, st.st_gid))
		g_warning("chown %s: %m", full);
	if (!found)
		g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "This user has no entry in the password file");
	unlink(lock);
	wipe(s->str);
	g_string_free(s, TRUE);
	wipe(t);
	return ok;
}

/* Hashing, waiting for the lock and writing to the disk take long enough for others to
 * notice. One thread does it, so that two never want the lock under the same PID. */
typedef struct { char *user, *password; } NewPassword;

static void new_password_free(gpointer p)
{
	NewPassword *n = p;
	wipe(n->password);
	g_free(n->password);
	g_free(n->user);
	g_free(n);
}

static void store_thread(gpointer task, gpointer unused)
{
	g_autoptr(GTask) t = task;
	NewPassword *n = g_task_get_task_data(t);
	g_autoptr(GError) error = NULL;
	if (store_password(n->user, n->password, &error))
		g_task_return_boolean(t, TRUE);
	else if (error)
		g_task_return_error(t, g_steal_pointer(&error));
	else
		g_task_return_new_error(t, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot store the password");
}

static void store_password_async(const char *user, const char *password, GAsyncReadyCallback done_cb, gpointer data)
{
	static GThreadPool *pool;
	if (!pool)
		pool = g_thread_pool_new(store_thread, NULL, 1, FALSE, NULL);
	NewPassword *n = g_new0(NewPassword, 1);
	n->user = g_strdup(user);
	n->password = g_strdup(password);
	GTask *t = g_task_new(NULL, NULL, done_cb, data);
	g_task_set_task_data(t, n, new_password_free);
	g_thread_pool_push(pool, t, NULL);
}

typedef struct { Call *c; char *name, *password; } Creation;
/* Main-thread only. Keep the reservation through the child and password write. */
static GHashTable *creating;

static void creation_free(Creation *n)
{
	g_hash_table_remove(creating, n->name);
	if (!g_hash_table_size(creating))
		g_clear_pointer(&creating, g_hash_table_unref);
	wipe(n->password);
	g_free(n->password);
	g_free(n->name);
	g_free(n);
}

static void creation_stored(GObject *o, GAsyncResult *res, gpointer user)
{
	Creation *n = user;
	g_autoptr(GError) error = NULL;
	gboolean ok = g_task_propagate_boolean(G_TASK(res), &error);
	changed();
	run_answers_call(ok, "", ok ? "" : error->message, n->c);
	creation_free(n);
}

static void created(gboolean ok, const char *out, const char *err, gpointer user)
{
	Creation *n = user;
	if (ok && *n->password) {
		store_password_async(n->name, n->password, creation_stored, n);
		return;
	}
	changed();
	run_answers_call(ok, "", err, n->c);
	creation_free(n);
}

/* Only the first field identifies an account or group. Scan the target's local
 * files off the bus thread, without retaining the potentially long member lists. */
static int name_in_db(const char *db, const char *name)
{
	g_autofree char *path = root_path(db);
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
	if (fd < 0)
		return -1;
	struct stat st;
	FILE *f = !fstat(fd, &st) && S_ISREG(st.st_mode) ? fdopen(fd, "r") : NULL;
	if (!f) {
		close(fd);
		return -1;
	}
	const char *p = name;
	int ch;
	while ((ch = getc_unlocked(f)) != EOF) {
		if (ch == '\n')
			p = name;
		else if (p) {
			if (!*p && ch == ':')
				break;
			p = *p && *p == ch ? p + 1 : NULL;
		}
	}
	int found = ch != EOF ? 1 : ferror(f) ? -1 : 0;
	fclose(f);
	return found;
}

static void check_new_name(GTask *task, gpointer source, gpointer data, GCancellable *cancel)
{
	const char *name = data;
	static const struct { const char *path, *kind; } dbs[] = {
		{ "/etc/passwd", "user" }, { "/etc/group", "group" }
	};
	for (guint i = 0; i < G_N_ELEMENTS(dbs); i++) {
		int found = name_in_db(dbs[i].path, name);
		if (found > 0) {
			g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_EXISTS, "There is already a %s %s", dbs[i].kind, name);
			return;
		}
		if (found < 0) {
			g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot read %s", dbs[i].path);
			return;
		}
	}
	g_task_return_boolean(task, TRUE);
}

static void create_checked(GObject *source, GAsyncResult *res, gpointer data)
{
	Creation *n = data;
	g_autoptr(GError) error = NULL;
	if (!g_task_propagate_boolean(G_TASK(res), &error)) {
		call_fail(n->c, g_error_matches(error, G_IO_ERROR, G_IO_ERROR_EXISTS) ? ERR_INVALID : ERR_FAILED, "%s", error->message);
		creation_free(n);
		return;
	}
	const char *full;
	gboolean admin;
	g_variant_get_child(n->c->args, 1, "&s", &full);
	g_variant_get_child(n->c->args, 2, "b", &admin);
	const char *groups = admin ? "wheel,audio,video,input,render,seat,users" : "audio,video,input,render,seat,users";
	if (opt_root)
		RUN(NULL, created, n, "useradd", "-P", opt_root, "-m", "-c", full, "-G", groups, "--", n->name);
	else
		RUN(NULL, created, n, "useradd", "-m", "-s", "/usr/bin/bash", "-c", full, "-G", groups, "--", n->name);
}

static void create_user(Call *c)
{
	const char *name, *full, *password;
	gboolean admin;
	g_variant_get(c->args, "(&s&sb&s)", &name, &full, &admin, &password);
	if (!valid_user_name(name)) {
		call_fail(c, ERR_INVALID, "A user name starts with a small letter or _ and has small letters, digits, - and _");
		return;
	}
	if (!valid_full_name(full)) {
		call_fail(c, ERR_INVALID, "The full name has characters that are not allowed");
		return;
	}
	if (!valid_password(password)) {
		call_fail(c, ERR_INVALID, *password ? "The password has characters that are not allowed" : "The password is empty");
		return;
	}
	if (!creating)
		creating = g_hash_table_new(g_str_hash, g_str_equal);
	if (g_hash_table_contains(creating, name)) {
		call_fail(c, ERR_BUSY, "User %s is already being created", name);
		return;
	}
	Creation *n = g_new0(Creation, 1);
	n->c = c;
	n->name = g_strdup(name);
	n->password = g_strdup(password);
	g_hash_table_add(creating, n->name);
	g_autoptr(GTask) task = g_task_new(NULL, NULL, create_checked, n);
	g_task_set_task_data(task, n->name, NULL); /* owned by the pending creation */
	g_task_run_in_thread(task, check_new_name);
}

static gboolean has_processes(uid_t uid)
{
	DIR *d = opendir("/proc");
	gboolean found = FALSE;
	struct stat st;
	for (struct dirent *e; d && !found && (e = readdir(d));)
		found = g_ascii_isdigit(*e->d_name) && !fstatat(dirfd(d), e->d_name, &st, 0) && st.st_uid == uid;
	if (d)
		closedir(d);
	return found;
}

typedef struct { Call *c; char *name; gboolean admin; } DeleteJob;

static void deleted(gboolean ok, const char *out, const char *err, gpointer user)
{
	DeleteJob *j = user;
	leaving -= j->admin;
	if (ok) {
		g_autofree char *autologin = read_text(AUTOLOGIN), *icon = g_strdup_printf(ICONS "/%s.png", j->name), *file = root_path(icon);
		if (!g_strcmp0(autologin, j->name)) {
			g_autofree char *a = root_path(AUTOLOGIN);
			unlink(a);
		}
		unlink(file);
	}
	done(ok, out, err, j->c);
	g_free(j->name);
	g_free(j);
}

static void delete_user(Call *c)
{
	const char *name;
	gboolean home;
	g_variant_get(c->args, "(&sb)", &name, &home);
	g_autoptr(User) u = person_arg(c, name);
	if (!u)
		return;
	gboolean admin = user_in_group(name, "wheel");
	if (admin && last_admin()) {
		call_fail(c, ERR_NOT_ALLOWED, "This is the only administrator");
		return;
	}
	if (!opt_root && has_processes(u->uid)) {
		call_fail(c, ERR_BUSY, "%s is logged in", name);
		return;
	}
	DeleteJob *j = g_new0(DeleteJob, 1);
	j->c = c;
	j->name = g_strdup(name);
	j->admin = admin;
	g_autoptr(GPtrArray) av = g_ptr_array_new();
	g_ptr_array_add(av, (gpointer) "userdel");
	if (opt_root) {
		g_ptr_array_add(av, (gpointer) "-P");
		g_ptr_array_add(av, opt_root);
	}
	if (home)
		g_ptr_array_add(av, (gpointer) "-r");
	g_ptr_array_add(av, (gpointer) "--");
	g_ptr_array_add(av, (gpointer)name);
	g_ptr_array_add(av, NULL);
	leaving += admin;
	run((const char *const *)av->pdata, NULL, deleted, j);
}

static void password_stored(GObject *o, GAsyncResult *res, gpointer user)
{
	Call *c = user;
	const char *name;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(&s&s&s)", &name, NULL, NULL);
	if (!g_task_propagate_boolean(G_TASK(res), &error)) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	g_message("uid %u changed the password of %s", c->uid, name);
	changed();
	call_return(c, NULL);
}

static void store_new(Call *c)
{
	const char *name, *new;
	g_variant_get(c->args, "(&s&s&s)", &name, NULL, &new);
	if (!valid_password(new))
		call_fail(c, ERR_INVALID, *new ? "The new password has characters that are not allowed" : "The new password is empty");
	else
		store_password_async(name, new, password_stored, c);
}

static void old_checked(PasswordResult r, guint wait, gpointer call)
{
	switch (r) {
	case PW_WAIT: call_fail(call, ERR_BUSY, "Too many wrong passwords. Try again in %u seconds", wait); break;
	case PW_BAD: call_fail(call, ERR_AUTH_FAILED, "The old password is not right"); break;
	case PW_OK: store_new(call); break;
	}
}

static void set_password(Call *c)
{
	const char *name, *old;
	g_variant_get(c->args, "(&s&s&s)", &name, &old, NULL);
	g_autoptr(User) u = person_arg(c, name);
	if (!u)
		return;
	/* Your own account: the old password is the permission, even when unlocked. */
	if (u->uid == c->uid)
		auth_check(c->uid, name, old, old_checked, c);
	else if (call_admin(c))
		store_new(c);
}

static void set_full_name(Call *c)
{
	const char *name, *full;
	g_variant_get(c->args, "(&s&s)", &name, &full);
	g_autoptr(User) u = person_arg(c, name);
	if (!u || !own_or_admin(c, u))
		return;
	if (!valid_full_name(full))
		call_fail(c, ERR_INVALID, "The full name has characters that are not allowed");
	else if (opt_root)
		RUN(NULL, done, c, "usermod", "-P", opt_root, "-c", full, "--", name);
	else
		RUN(NULL, done, c, "usermod", "-c", full, "--", name);
}

static void set_admin(Call *c)
{
	const char *name;
	gboolean admin;
	g_variant_get(c->args, "(&sb)", &name, &admin);
	g_autoptr(User) u = person_arg(c, name);
	if (!u)
		return;
	gboolean is = user_in_group(name, "wheel");
	if (is == admin) {
		call_return(c, NULL);
		return;
	}
	if (!admin && last_admin()) {
		call_fail(c, ERR_NOT_ALLOWED, "This is the only administrator");
		return;
	}
	RunDone then = admin ? done : admin_left;
	leaving += !admin;
	if (opt_root)
		RUN(NULL, then, c, "gpasswd", "-Q", opt_root, admin ? "-a" : "-d", name, "wheel");
	else
		RUN(NULL, then, c, "gpasswd", admin ? "-a" : "-d", name, "wheel");
}

static void set_icon(Call *c)
{
	const char *name;
	g_autoptr(GVariant) png = NULL;
	g_autoptr(GError) error = NULL;
	gsize n;
	g_variant_get(c->args, "(&s@ay)", &name, &png);
	const guint8 *d = g_variant_get_fixed_array(png, &n, 1);
	g_autoptr(User) u = person_arg(c, name);
	if (!u || !own_or_admin(c, u))
		return;
	g_autofree char *path = g_strdup_printf(ICONS "/%s.png", name);
	if (n == 0) {
		g_autofree char *file = root_path(path);
		unlink(file);
	} else {
		/* Signature, then the IHDR chunk with width and height: everything that shows it decodes it. */
		static const guint8 sig[16] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0, 0, 0, 13, 'I', 'H', 'D', 'R' };
		guint32 w = n >= 33 ? (guint32)d[16] << 24 | (guint32)d[17] << 16 | (guint32)d[18] << 8 | d[19] : 0;
		guint32 h = n >= 33 ? (guint32)d[20] << 24 | (guint32)d[21] << 16 | (guint32)d[22] << 8 | d[23] : 0;
		if (n > 1 << 20 || n < 33 || memcmp(d, sig, sizeof sig) || !w || !h || w > 2048 || h > 2048) {
			call_fail(c, ERR_INVALID, "The picture must be a PNG of at most 1 MiB and 2048 pixels");
			return;
		}
		if (!write_atomic(path, d, n, 0644, &error)) {
			call_fail(c, ERR_FAILED, "%s", error->message);
			return;
		}
	}
	changed();
	call_return(c, NULL);
}

static void set_autologin(Call *c)
{
	const char *name;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(&s)", &name);
	if (!*name) {
		g_autofree char *file = root_path(AUTOLOGIN);
		if (unlink(file) && errno != ENOENT) {
			call_fail(c, ERR_FAILED, "Cannot turn automatic login off: %m");
			return;
		}
	} else {
		g_autoptr(User) u = person_arg(c, name);
		if (!u)
			return;
		g_autofree char *line = g_strconcat(name, "\n", NULL);
		if (!write_atomic(AUTOLOGIN, line, strlen(line), 0644, &error)) {
			call_fail(c, ERR_FAILED, "%s", error->message);
			return;
		}
	}
	changed();
	call_return(c, NULL);
}

void users_init(void)
{
	static const Method m[] = {
		{ "Users", "ListUsers", FREE, list_users }, { "Users", "CreateUser", ADMIN, create_user },
		{ "Users", "DeleteUser", ADMIN, delete_user }, { "Users", "SetPassword", FREE, set_password },
		{ "Users", "SetFullName", FREE, set_full_name }, { "Users", "SetAdmin", ADMIN, set_admin },
		{ "Users", "SetIcon", FREE, set_icon }, { "Users", "SetAutologin", ADMIN, set_autologin }, { 0 }
	};
	methods_add(m);
	watch_path("/etc/passwd", changed);
	watch_path("/etc/group", changed);
}
