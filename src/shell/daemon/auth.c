/* Who may do what. Passwords are checked against shadow; a correct one from an
 * administrator lets one bus connection make privileged calls for a while. */
#include "daemon.h"
#include <crypt.h>
#include <grp.h>
#include <pwd.h>
#include <shadow.h>
#include <stdio.h>

#define UNLOCK_SECONDS 300

static GHashTable *unlocked; /* unique bus name -> gint64 * expiry (monotonic) */
static GHashTable *failures; /* "uid:user" -> Failure */

typedef struct { guint count; gint64 until; } Failure;

gboolean is_live(void)
{
	g_autofree char *p = root_path("/etc/andesite/live");
	return g_file_test(p, G_FILE_TEST_EXISTS);
}

void user_free(User *u)
{
	g_free(u->name);
	g_free(u->full_name);
	g_free(u->home);
	g_free(u->shell);
	g_free(u);
}

static User *find_user(const char *name, uid_t uid)
{
	g_autofree char *path = root_path("/etc/passwd");
	FILE *f = fopen(path, "re");
	User *u = NULL;
	for (struct passwd *p; f && !u && (p = fgetpwent(f));) {
		if (name ? strcmp(p->pw_name, name) : p->pw_uid != uid)
			continue;
		u = g_new0(User, 1);
		u->name = g_strdup(p->pw_name);
		u->full_name = g_strndup(p->pw_gecos, strcspn(p->pw_gecos, ","));
		u->home = g_strdup(p->pw_dir);
		u->shell = g_strdup(p->pw_shell);
		u->uid = p->pw_uid;
		u->gid = p->pw_gid;
	}
	if (f)
		fclose(f);
	return u;
}

User *user_by_name(const char *name)
{
	return find_user(name, 0);
}

User *user_by_uid(uid_t uid)
{
	return find_user(NULL, uid);
}

gboolean user_in_group(const char *user, const char *group)
{
	g_autofree char *path = root_path("/etc/group");
	FILE *f = fopen(path, "re");
	gboolean found = FALSE;
	for (struct group *g; f && !found && (g = fgetgrent(f));)
		if (!strcmp(g->gr_name, group))
			for (char **m = g->gr_mem; *m; m++)
				found |= !strcmp(*m, user);
	if (f)
		fclose(f);
	return found;
}

static char *shadow_hash(const char *user)
{
	g_autofree char *path = root_path("/etc/shadow");
	FILE *f = fopen(path, "re");
	char *hash = NULL;
	for (struct spwd *s; f && !hash && (s = fgetspent(f));)
		if (!strcmp(s->sp_namp, user))
			hash = g_strdup(s->sp_pwdp);
	if (f)
		fclose(f);
	return hash;
}

/* Hashing a password is slow on purpose, so it is done in a thread and nobody else has to
 * wait. Each caller gets only one at a time: otherwise any number of guesses could start
 * before the first failure is counted. */
typedef struct { uid_t by; char *user, *hash; const char *password; gboolean ok; AuthDone done; gpointer data; } Check;

static GQueue checks = G_QUEUE_INIT; /* the first one of each caller is running */

static gboolean password_matches(const char *hash, const char *password)
{
	gboolean ok = FALSE;
	if (strlen(password) > 512)
		return FALSE;
	if (hash && !*hash)
		return !*password;
	if (hash && *hash == '$') {
		struct crypt_data *cd = g_new0(struct crypt_data, 1);
		const char *r = crypt_r(password, hash, cd);
		if (r && strlen(r) == strlen(hash)) {
			guint8 diff = 0;
			for (gsize i = 0; hash[i]; i++)
				diff |= (guint8)(r[i] ^ hash[i]);
			ok = !diff;
		}
		explicit_bzero(cd, sizeof *cd);
		g_free(cd);
	}
	return ok;
}

static Check *check_of(uid_t by)
{
	for (GList *l = checks.head; l; l = l->next)
		if (((Check *)l->data)->by == by)
			return l->data;
	return NULL;
}

static void check_start(Check *k);

static gboolean check_next(gpointer k)
{
	check_start(k);
	return G_SOURCE_REMOVE;
}

static void check_end(Check *k, PasswordResult r, guint wait)
{
	g_queue_remove(&checks, k);
	Check *next = check_of(k->by);
	k->done(r, wait, k->data);
	wipe(k->hash);
	g_free(k->hash);
	g_free(k->user);
	g_free(k);
	if (next) /* not from here: a long queue of refused ones would nest as deep */
		g_idle_add(check_next, next);
}

static void check_thread(GTask *t, gpointer src, gpointer data, GCancellable *cancel)
{
	Check *k = data;
	k->ok = password_matches(k->hash, k->password);
	g_task_return_boolean(t, TRUE);
}

static void check_done(GObject *o, GAsyncResult *res, gpointer user)
{
	Check *k = user;
	g_autofree char *key = g_strdup_printf("%u:%s", k->by, k->user);
	Failure *f = g_hash_table_lookup(failures, key);
	if (k->ok) {
		g_hash_table_remove(failures, key);
		check_end(k, PW_OK, 0);
		return;
	}
	if (!k->hash) { /* no such account; a caller could invent names without end */
		check_end(k, PW_BAD, 0);
		return;
	}
	if (!f) {
		f = g_new0(Failure, 1);
		g_hash_table_insert(failures, g_steal_pointer(&key), f);
	}
	f->count++;
	/* Three free tries, then 2, 4, 8 ... 60 seconds. */
	f->until = f->count < 3 ? 0 : g_get_monotonic_time() / G_USEC_PER_SEC + MIN(60, 1 << MIN(f->count - 2, 6));
	g_message("wrong password for %s from uid %u (%u in a row)", k->user, k->by, f->count);
	check_end(k, PW_BAD, 0);
}

static void check_start(Check *k)
{
	g_autofree char *key = g_strdup_printf("%u:%s", k->by, k->user);
	const Failure *f = g_hash_table_lookup(failures, key);
	gint64 now = g_get_monotonic_time() / G_USEC_PER_SEC;
	if (f && f->until > now) {
		check_end(k, PW_WAIT, (guint)(f->until - now));
		return;
	}
	k->hash = shadow_hash(k->user);
	g_autoptr(GTask) t = g_task_new(NULL, NULL, check_done, k);
	g_task_set_task_data(t, k, NULL);
	g_task_run_in_thread(t, check_thread);
}

void auth_check(uid_t by, const char *user, const char *password, AuthDone done, gpointer data)
{
	gboolean first = !check_of(by);
	Check *k = g_new0(Check, 1);
	k->by = by;
	k->user = g_strdup(user);
	k->password = password;
	k->done = done;
	k->data = data;
	g_queue_push_tail(&checks, k);
	if (first)
		check_start(k);
}

gboolean auth_privileged(const char *sender, uid_t uid)
{
	gint64 *until = g_hash_table_lookup(unlocked, sender);
	if (uid == 0)
		return TRUE;
	if (until) {
		if (*until > g_get_monotonic_time())
			return TRUE;
		g_hash_table_remove(unlocked, sender);
	}
	if (is_live()) {
		g_autoptr(User) u = user_by_uid(uid);
		return u && user_in_group(u->name, "wheel");
	}
	return FALSE;
}

void auth_forget(const char *sender)
{
	g_hash_table_remove(unlocked, sender);
}

/* Failures are answered late, so that guessing is slow even before the lockout. */
static gboolean late_failure(gpointer call)
{
	call_fail(call, ERR_AUTH_FAILED, "That password is not right");
	return G_SOURCE_REMOVE;
}

static gboolean late_false(gpointer call)
{
	call_return(call, g_variant_new("(b)", FALSE));
	return G_SOURCE_REMOVE;
}

static void too_many(Call *c, guint wait)
{
	call_fail(c, ERR_BUSY, "Too many wrong passwords. Try again in %u seconds", wait);
}

typedef struct { Call *c; char *target, *admin; } Unlock;

static void unlock_free(Unlock *u)
{
	g_free(u->target);
	g_free(u->admin);
	g_free(u);
}

static void unlock_target(GObject *o, GAsyncResult *res, gpointer user)
{
	Unlock *u = user;
	Call *c = u->c;
	g_autoptr(GVariant) v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), res, NULL);
	guint32 uid = 0;
	if (v)
		g_variant_get(v, "(u)", &uid);
	if (!v || uid != c->uid)
		call_fail(c, ERR_NOT_ALLOWED, "That program is not yours");
	else {
		gint64 *until = g_new(gint64, 1);
		*until = g_get_monotonic_time() + UNLOCK_SECONDS * G_USEC_PER_SEC;
		g_hash_table_insert(unlocked, g_strdup(u->target), until);
		g_message("uid %u unlocked %s as %s", uid, u->target, u->admin);
		call_return(c, g_variant_new("(u)", UNLOCK_SECONDS));
	}
	unlock_free(u);
}

static void unlock_checked(PasswordResult r, guint wait, gpointer user)
{
	Unlock *u = user;
	if (r == PW_WAIT)
		too_many(u->c, wait);
	else if (r == PW_BAD)
		g_timeout_add(1000, late_failure, u->c);
	else if (strcmp(u->admin, "root") && !user_in_group(u->admin, "wheel"))
		call_fail(u->c, ERR_NOT_ALLOWED, "%s is not an administrator", u->admin);
	else {
		g_dbus_connection_call(bus, "org.freedesktop.DBus", "/", "org.freedesktop.DBus", "GetConnectionUnixUser",
				       g_variant_new("(s)", u->target), G_VARIANT_TYPE("(u)"), 0, 5000, NULL, unlock_target, u);
		return;
	}
	unlock_free(u);
}

static void unlock_for(Call *c)
{
	const char *target, *admin, *password;
	g_variant_get(c->args, "(&s&s&s)", &target, &admin, &password);
	g_autoptr(User) own = user_by_uid(c->uid);
	if (*target != ':' || !g_dbus_is_unique_name(target)) {
		call_fail(c, ERR_INVALID, "Not a unique bus name");
		return;
	}
	if (!*admin)
		admin = own ? own->name : "";
	if (!valid_user_name(admin)) {
		call_fail(c, ERR_INVALID, "Not a user name");
		return;
	}
	Unlock *u = g_new0(Unlock, 1);
	u->c = c;
	u->target = g_strdup(target);
	u->admin = g_strdup(admin);
	auth_check(c->uid, admin, password, unlock_checked, u);
}

static void password_checked(PasswordResult r, guint wait, gpointer call)
{
	switch (r) {
	case PW_WAIT: too_many(call, wait); break;
	case PW_BAD: g_timeout_add(1000, late_false, call); break;
	case PW_OK: call_return(call, g_variant_new("(b)", TRUE)); break;
	}
}

static void check_password(Call *c)
{
	const char *password;
	g_variant_get(c->args, "(&s)", &password);
	g_autoptr(User) u = user_by_uid(c->uid);
	if (!u) {
		call_fail(c, ERR_FAILED, "You have no account here");
		return;
	}
	g_autofree char *hash = shadow_hash(u->name);
	gboolean none = hash && !*hash;
	wipe(hash);
	if (none)
		call_return(c, g_variant_new("(b)", TRUE));
	else
		auth_check(c->uid, u->name, password, password_checked, c);
}

static void is_unlocked(Call *c)
{
	call_return(c, g_variant_new("(b)", c->privileged));
}

static void lock(Call *c)
{
	auth_forget(c->sender);
	call_return(c, NULL);
}

void auth_init(void)
{
	static const Method m[] = {
		{ "Auth", "UnlockFor", FREE, unlock_for }, { "Auth", "CheckPassword", FREE, check_password },
		{ "Auth", "IsUnlocked", FREE, is_unlocked }, { "Auth", "Lock", FREE, lock }, { 0 }
	};
	unlocked = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	failures = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	methods_add(m);
}
