#include "daemon.h"
#include "system-dbus.h"
#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

GDBusConnection *bus;
char *opt_root, *opt_bin;

static GMainLoop *loop;
static GHashTable *methods; /* "Iface.Method" -> const Method * */
static GHashTable *props;   /* "Iface.Prop" -> GVariant */
static GHashTable *dirty;   /* iface -> set of changed property names */
static guint dirty_id;
static GPtrArray *ifaces;   /* GDBusInterfaceInfo */

/* --- properties --- */

static const char *short_name(const char *iface)
{
	return g_str_has_prefix(iface, BUS_NAME ".") ? iface + strlen(BUS_NAME ".") : iface;
}

static gboolean flush_props(gpointer unused)
{
	GHashTableIter it;
	gpointer iface, names;
	dirty_id = 0;
	g_hash_table_iter_init(&it, dirty);
	while (g_hash_table_iter_next(&it, &iface, &names)) {
		GVariantBuilder b;
		GHashTableIter jt;
		gpointer name;
		g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
		g_hash_table_iter_init(&jt, names);
		while (g_hash_table_iter_next(&jt, &name, NULL)) {
			g_autofree char *k = g_strconcat(iface, ".", name, NULL);
			g_variant_builder_add(&b, "{sv}", name, g_hash_table_lookup(props, k));
		}
		g_autofree char *full = g_strconcat(BUS_NAME ".", iface, NULL);
		if (bus)
			g_dbus_connection_emit_signal(bus, NULL, OBJECT_PATH, "org.freedesktop.DBus.Properties", "PropertiesChanged",
						      g_variant_new("(sa{sv}as)", full, &b, NULL), NULL);
		else
			g_variant_builder_clear(&b);
	}
	g_hash_table_remove_all(dirty);
	return G_SOURCE_REMOVE;
}

void prop_set(const char *iface, const char *name, GVariant *value)
{
	char *k = g_strconcat(iface, ".", name, NULL);
	GVariant *old = g_hash_table_lookup(props, k);
	g_variant_ref_sink(value);
	if (old && g_variant_equal(old, value)) {
		g_variant_unref(value);
		g_free(k);
		return;
	}
	g_hash_table_replace(props, k, value);
	GHashTable *set = g_hash_table_lookup(dirty, iface);
	if (!set) {
		set = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
		g_hash_table_insert(dirty, g_strdup(iface), set);
	}
	g_hash_table_add(set, g_strdup(name));
	if (!dirty_id)
		dirty_id = g_idle_add(flush_props, NULL);
}

static GVariant *prop_lookup(const char *iface, const char *name)
{
	g_autofree char *k = g_strconcat(iface, ".", name, NULL);
	return g_hash_table_lookup(props, k);
}

gboolean prop_bool(const char *iface, const char *name)
{
	GVariant *v = prop_lookup(iface, name);
	return v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(v);
}

const char *prop_string(const char *iface, const char *name)
{
	GVariant *v = prop_lookup(iface, name);
	return v && g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) ? g_variant_get_string(v, NULL) : "";
}

static GVariant *empty_value(const char *sig)
{
	switch (*sig) {
	case 's': return g_variant_new_string("");
	case 'b': return g_variant_new_boolean(FALSE);
	case 'd': return g_variant_new_double(0);
	case 'u': return g_variant_new_uint32(0);
	case 't': return g_variant_new_uint64(0);
	case 'x': return g_variant_new_int64(0);
	}
	return g_variant_new_array(G_VARIANT_TYPE(sig + 1), NULL, 0);
}

static GVariant *on_get(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *name, GError **e, gpointer u)
{
	GVariant *v = prop_lookup(short_name(iface), name);
	if (v)
		return g_variant_ref(v);
	for (guint i = 0; i < ifaces->len; i++) {
		GDBusInterfaceInfo *info = g_ptr_array_index(ifaces, i);
		GDBusPropertyInfo *p = strcmp(info->name, iface) ? NULL : g_dbus_interface_info_lookup_property(info, name);
		if (p)
			return g_variant_ref_sink(empty_value(p->signature));
	}
	g_set_error(e, G_IO_ERROR, G_IO_ERROR_FAILED, "No property %s", name);
	return NULL;
}

void emit(const char *iface, const char *signal, GVariant *params)
{
	g_autofree char *full = g_strconcat(BUS_NAME ".", iface, NULL);
	if (dirty_id) { /* listeners should find the new properties */
		g_source_remove(dirty_id);
		flush_props(NULL);
	}
	if (params)
		g_variant_ref_sink(params);
	if (bus)
		g_dbus_connection_emit_signal(bus, NULL, OBJECT_PATH, full, signal, params, NULL);
	if (params)
		g_variant_unref(params);
}

/* --- calls --- */

/* Calls that were not answered yet, by uid. Many of them run a program, so one user
 * must not be able to start any number at a time. */
#define MAX_CALLS 64
static GHashTable *pending;

static guint pending_add(uid_t uid, int n)
{
	guint now = GPOINTER_TO_UINT(g_hash_table_lookup(pending, GUINT_TO_POINTER(uid))) + (guint)n;
	if (now)
		g_hash_table_insert(pending, GUINT_TO_POINTER(uid), GUINT_TO_POINTER(now));
	else
		g_hash_table_remove(pending, GUINT_TO_POINTER(uid));
	return now;
}

static void call_free(Call *c)
{
	if (c->counted)
		pending_add(c->uid, -1);
	g_variant_unref(c->args);
	g_free(c);
}

void call_return(Call *c, GVariant *value)
{
	g_dbus_method_invocation_return_value(c->inv, value);
	call_free(c);
}

void call_fail(Call *c, ErrorKind kind, const char *fmt, ...)
{
	static const char *const names[] = { "AuthRequired", "AuthFailed", "NotAllowed", "InvalidArgument", "Busy", "Unavailable", "Failed" };
	g_autofree char *name = g_strconcat("org.andesite.Error.", names[kind], NULL);
	va_list ap;
	va_start(ap, fmt);
	g_autofree char *text = g_strdup_vprintf(fmt, ap);
	va_end(ap);
	g_dbus_method_invocation_return_dbus_error(c->inv, name, text);
	call_free(c);
}

gboolean call_admin(Call *c)
{
	if (c->privileged)
		return TRUE;
	call_fail(c, ERR_AUTH_REQUIRED, "This needs the password of an administrator");
	return FALSE;
}

void methods_add(const Method *m)
{
	for (; m->iface; m++)
		g_hash_table_insert(methods, g_strconcat(m->iface, ".", m->method, NULL), (gpointer)m);
}

/* While the setup assistant runs, there is no administrator yet who could be asked. */
static gboolean setup_may(const char *iface, const char *method)
{
	g_autofree char *flag = root_path("/etc/andesite/first-start");
	if (!g_file_test(flag, G_FILE_TEST_EXISTS))
		return FALSE;
	return !strcmp(iface, "Time") || !strcmp(iface, "Locale") || !strcmp(iface, "Network") || !strcmp(iface, "Host") ||
	       (!strcmp(iface, "Users") && !strcmp(method, "CreateUser"));
}

static void dispatch(Call *c, uid_t uid)
{
	const char *iface = short_name(g_dbus_method_invocation_get_interface_name(c->inv));
	const char *name = g_dbus_method_invocation_get_method_name(c->inv);
	g_autofree char *k = g_strconcat(iface, ".", name, NULL);
	const Method *m = g_hash_table_lookup(methods, k);
	c->uid = uid;
	c->counted = TRUE;
	if (pending_add(uid, 1) > MAX_CALLS && uid) {
		call_fail(c, ERR_BUSY, "Too many requests at once");
		return;
	}
	c->privileged = auth_privileged(c->sender, uid);
	if (!m) {
		call_fail(c, ERR_UNAVAILABLE, "%s is not available", k);
		return;
	}
	if (uid && (uid < 1000 || uid >= 60000)) { /* people, not daemons */
		g_autoptr(User) u = user_by_uid(uid);
		if (!u || strcmp(u->name, "greeter")) {
			call_fail(c, ERR_NOT_ALLOWED, "System accounts may not use this service");
			return;
		}
		c->privileged |= setup_may(iface, name);
	}
	if (m->access == ADMIN && !call_admin(c))
		return;
	m->fn(c);
}

/* Unique names are never reused, so a uid can be remembered as long as the name exists. */
static GHashTable *uids;

static void got_uid(GObject *o, GAsyncResult *res, gpointer user)
{
	Call *c = user;
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) v = g_dbus_connection_call_finish(G_DBUS_CONNECTION(o), res, &error);
	guint32 uid;
	if (!v) {
		call_fail(c, ERR_NOT_ALLOWED, "Cannot identify the caller");
		return;
	}
	g_variant_get(v, "(u)", &uid);
	g_hash_table_insert(uids, g_strdup(c->sender), GUINT_TO_POINTER(uid));
	dispatch(c, uid);
}

static void on_call(GDBusConnection *conn, const char *sender, const char *path, const char *iface, const char *method,
		    GVariant *args, GDBusMethodInvocation *inv, gpointer user)
{
	Call *c = g_new0(Call, 1);
	gpointer uid;
	c->inv = inv;
	c->sender = sender; /* owned by the invocation */
	c->args = g_variant_ref(args);
	if (g_hash_table_lookup_extended(uids, sender, NULL, &uid))
		dispatch(c, GPOINTER_TO_UINT(uid));
	else
		g_dbus_connection_call(conn, "org.freedesktop.DBus", "/", "org.freedesktop.DBus", "GetConnectionUnixUser",
				       g_variant_new("(s)", sender), G_VARIANT_TYPE("(u)"), 0, 5000, NULL, got_uid, c);
}

static void name_gone(GDBusConnection *c, const char *sender, const char *path, const char *iface, const char *signal, GVariant *v, gpointer u)
{
	const char *name, *old, *new;
	g_variant_get(v, "(&s&s&s)", &name, &old, &new);
	if (*name == ':' && !*new) {
		g_hash_table_remove(uids, name);
		auth_forget(name);
	}
}

/* --- main --- */

static gboolean on_signal(gpointer unused)
{
	g_main_loop_quit(loop);
	return G_SOURCE_REMOVE;
}

static void lost_name(GDBusConnection *c, const char *name, gpointer u)
{
	g_printerr("cannot own %s on the bus\n", name);
	exit(1);
}

static void drop(gpointer v)
{
	g_variant_unref(v);
}

int main(int argc, char **argv)
{
	gboolean session = FALSE;
	const GOptionEntry entries[] = {
		{ "session", 0, 0, G_OPTION_ARG_NONE, &session, "Use the session bus (for tests)", NULL },
		{ "root", 0, 0, G_OPTION_ARG_FILENAME, &opt_root, "Work on the files below DIR (for tests)", "DIR" },
		{ "bin", 0, 0, G_OPTION_ARG_FILENAME, &opt_bin, "Look for programs in DIR first (for tests)", "DIR" },
		{ NULL }
	};
	g_autoptr(GOptionContext) oc = g_option_context_new(NULL);
	g_autoptr(GError) error = NULL;
	g_option_context_add_main_entries(oc, entries, NULL);
	if (!g_option_context_parse(oc, &argc, &argv, &error)) {
		g_printerr("%s\n", error->message);
		return 2;
	}
	umask(022);
	signal(SIGPIPE, SIG_IGN);
	loop = g_main_loop_new(NULL, FALSE);
	methods = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	props = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, drop);
	dirty = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, (GDestroyNotify)g_hash_table_unref);
	pending = g_hash_table_new(g_direct_hash, g_direct_equal);
	uids = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);

	bus = g_bus_get_sync(session ? G_BUS_TYPE_SESSION : G_BUS_TYPE_SYSTEM, NULL, &error);
	if (!bus) {
		g_printerr("cannot connect to the bus: %s\n", error->message);
		return 1;
	}
	g_dbus_connection_set_exit_on_close(bus, TRUE);
	g_dbus_connection_signal_subscribe(bus, "org.freedesktop.DBus", "org.freedesktop.DBus", "NameOwnerChanged",
					   "/org/freedesktop/DBus", NULL, 0, name_gone, NULL, NULL);

	auth_init();
	uevent_init();
	host_init();
	power_init();
	services_init();
	network_init();
	users_init();
	packages_init();
	storage_init();
	programs_init();

	ifaces = g_ptr_array_new();
	g_ptr_array_add(ifaces, asd_system1_auth_interface_info());
	g_ptr_array_add(ifaces, asd_system1_host_interface_info());
	g_ptr_array_add(ifaces, asd_system1_time_interface_info());
	g_ptr_array_add(ifaces, asd_system1_locale_interface_info());
	g_ptr_array_add(ifaces, asd_system1_power_interface_info());
	g_ptr_array_add(ifaces, asd_system1_backlight_interface_info());
	g_ptr_array_add(ifaces, asd_system1_network_interface_info());
	g_ptr_array_add(ifaces, asd_system1_users_interface_info());
	g_ptr_array_add(ifaces, asd_system1_packages_interface_info());
	g_ptr_array_add(ifaces, asd_system1_services_interface_info());
	g_ptr_array_add(ifaces, asd_system1_storage_interface_info());
	g_ptr_array_add(ifaces, asd_system1_programs_interface_info());
	static const GDBusInterfaceVTable vtable = { on_call, on_get, NULL, { 0 } };
	for (guint i = 0; i < ifaces->len; i++) {
		GDBusInterfaceInfo *info = g_ptr_array_index(ifaces, i);
		if (!g_dbus_connection_register_object(bus, OBJECT_PATH, info, &vtable, NULL, NULL, &error)) {
			g_printerr("%s: %s\n", info->name, error->message);
			return 1;
		}
		for (int j = 0; info->methods && info->methods[j]; j++) {
			g_autofree char *k = g_strconcat(short_name(info->name), ".", info->methods[j]->name, NULL);
			if (!g_hash_table_contains(methods, k))
				g_warning("%s is in the contract but not implemented", k);
		}
	}
	g_bus_own_name_on_connection(bus, BUS_NAME, G_BUS_NAME_OWNER_FLAGS_DO_NOT_QUEUE, NULL, lost_name, NULL, NULL);
	g_unix_signal_add(SIGTERM, on_signal, NULL);
	g_unix_signal_add(SIGINT, on_signal, NULL);
	g_main_loop_run(loop);
	return 0;
}
