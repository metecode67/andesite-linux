/* andesited: the system service behind the desktop. See docs/shell.md.
 *
 * It runs as root and every local user can send it messages. So: callers are
 * identified by the bus, programs are run with argument vectors and secrets go
 * through pipes, every string is validated before it is used, and state is
 * published only through properties and signals. */
#pragma once
#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <glib-unix.h>
#include <glib/gstdio.h>
#include <string.h>
#include <sys/types.h>

#define BUS_NAME "org.andesite.System1"
#define OBJECT_PATH "/org/andesite/System1"

/* --- calls (main.c) --- */

typedef struct {
	GDBusMethodInvocation *inv;
	const char *sender;
	uid_t uid;
	gboolean privileged; /* root, unlocked, or wheel on the live system */
	GVariant *args;
	gboolean counted;
} Call;

typedef enum { ERR_AUTH_REQUIRED, ERR_AUTH_FAILED, ERR_NOT_ALLOWED, ERR_INVALID, ERR_BUSY, ERR_UNAVAILABLE, ERR_FAILED } ErrorKind;

/* Each finishes the call and frees it. */
void call_return(Call *c, GVariant *value); /* a tuple, or NULL */
void call_fail(Call *c, ErrorKind kind, const char *fmt, ...) G_GNUC_PRINTF(3, 4);
/* TRUE if the caller may do administrative things; otherwise the call has been failed. */
gboolean call_admin(Call *c);

typedef enum { FREE, ADMIN } Access;
typedef struct {
	const char *iface, *method; /* iface without "org.andesite.System1." */
	Access access;
	void (*fn)(Call *c);
} Method;
void methods_add(const Method *methods); /* ends with a NULL iface */

void prop_set(const char *iface, const char *name, GVariant *value);
gboolean prop_bool(const char *iface, const char *name);
const char *prop_string(const char *iface, const char *name);
void emit(const char *iface, const char *signal, GVariant *params);

extern GDBusConnection *bus;
extern char *opt_root, *opt_bin; /* tests: a scratch root, and a directory with stand-ins for programs */

/* --- util.c --- */

char *root_path(const char *path); /* below the scratch root, if there is one */
char *read_text(const char *path); /* trimmed; NULL when unreadable; at most 1 MiB */
gint64 read_int(const char *path, gint64 fallback);
gboolean write_atomic(const char *path, const void *data, gsize len, mode_t mode, GError **error);
gboolean write_sysfs(const char *path, const char *value, GError **error);
/* KEY=value files: read one key; set one and keep everything else (NULL removes it). */
char *conf_get(const char *path, const char *key);
gboolean conf_set(const char *path, const char *key, const char *value, GError **error);

typedef void (*RunDone)(gboolean ok, const char *out, const char *err, gpointer data);
/* Run a program from /usr/bin. `input` goes to its standard input and is wiped. */
void run(const char *const *argv, const char *input, RunDone done, gpointer data);
#define RUN(input, done, data, ...) run((const char *const[]){ __VA_ARGS__, NULL }, input, done, data)
char *program(const char *name);
/* A RunDone that answers the Call given as data. */
void run_answers_call(gboolean ok, const char *out, const char *err, gpointer call);

/* Call fn(data) once, `ms` after the last of a burst of calls. */
typedef struct { guint id; void (*fn)(void); } Debounce;
void debounce(Debounce *d, guint ms, void (*fn)(void));
/* Call fn when something in the directory (or the file) changes. */
void watch_path(const char *path, void (*fn)(void));

gboolean valid_user_name(const char *s);
gboolean valid_text(const char *s, gsize max); /* printable UTF-8 without control characters */
gboolean valid_package_name(const char *s);
gboolean valid_service_name(const char *s);
gboolean valid_iface_name(const char *s);
gboolean valid_hostname(const char *s);
void dict_add(GVariantBuilder *b, const char *key, GVariant *value);
void wipe(char *s);

/* --- one per subject --- */

void auth_init(void);
gboolean auth_privileged(const char *sender, uid_t uid);
void auth_forget(const char *sender);
typedef enum { PW_OK, PW_BAD, PW_WAIT } PasswordResult;
typedef void (*AuthDone)(PasswordResult r, guint wait, gpointer data); /* wait: on PW_WAIT, the seconds left */
/* Checks against shadow and counts failures. The password has to stay until `done` is called. */
void auth_check(uid_t by, const char *user, const char *password, AuthDone done, gpointer data);

typedef struct { char *name, *full_name, *home, *shell; uid_t uid; gid_t gid; } User;
void user_free(User *u);
G_DEFINE_AUTOPTR_CLEANUP_FUNC(User, user_free)
User *user_by_name(const char *name);
User *user_by_uid(uid_t uid);
gboolean user_in_group(const char *user, const char *group);

void host_init(void);
void power_init(void);
void network_init(void);
void users_init(void);
void packages_init(void);
void services_init(void);
void storage_init(void);
void programs_init(void);

gboolean is_live(void);
void network_online(void);          /* packages.c: time for a due check */
gboolean service_enabled(const char *name); /* services.c */
void uevent_init(void);             /* power.c: udev events for power and storage */
struct udev;
struct udev_device;
extern struct udev *udev;
void storage_uevent(struct udev_device *dev, const char *action);
