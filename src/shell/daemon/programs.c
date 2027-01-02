/* Programs that the user may start with the rights of the administrator.
 *
 * Others ask polkit, which Andesite does not have: its pkexec runs whatever it is told. Here only the
 * programs of this list can be started so, each from its own package, and only after a password. They
 * get nothing from the caller but the way to the desktop: a connection to the compositor, and for older
 * programs the number of the X server. No arguments, no variables, no files. */
#include "daemon.h"
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define INSTALLED "/var/lib/quarry/installed/"

typedef struct {
	const char *name, *title, *package;
	const char *const files[3]; /* the program itself, which has moved between releases */
	GSubprocess *running;
} Program;

static Program programs[] = {
	{ "gparted", "GParted", "debian-gparted", { "/usr/libexec/gpartedbin", "/usr/bin/gpartedbin" }, NULL },
};

/* The package, and each from the other distribution that it needs, came from a signed archive and not from a file that somebody
 * downloaded. NULL, or the name of the one that did not. */
static char *unsigned_part(const char *package)
{
	g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	g_autoptr(GPtrArray) left = g_ptr_array_new_with_free_func(g_free);
	g_ptr_array_add(left, g_strdup(package));
	while (left->len) {
		char *name = g_ptr_array_steal_index_fast(left, left->len - 1);
		if (!g_hash_table_add(seen, name)) /* which keeps the name, or frees it */
			continue;
		g_autofree char *path = g_strconcat(INSTALLED, name, "/info", NULL), *text = read_text(path);
		if (!text) /* gone, or too long to be right */
			return g_strdup(name);
		g_auto(GStrv) lines = g_strsplit(text, "\n", -1);
		for (char **l = lines; *l; l++) {
			if (!strcmp(*l, "origin = file"))
				return g_strdup(name);
			if (g_str_has_prefix(*l, "depend = debian-")) {
				const char *dep = *l + strlen("depend = ");
				g_ptr_array_add(left, g_strndup(dep, strcspn(dep, "<>=")));
			}
		}
	}
	return NULL;
}

/* The program's file, if nobody but root can have written it. */
static char *file_of(const Program *p)
{
	for (int i = 0; p->files[i]; i++) {
		g_autofree char *path = root_path(p->files[i]);
		struct stat st;
		if (!lstat(path, &st) && S_ISREG(st.st_mode) && !st.st_uid && !(st.st_mode & (S_IWGRP | S_IWOTH)))
			return g_steal_pointer(&path);
	}
	return NULL;
}

static void own_session(gpointer unused)
{
	dup2(STDOUT_FILENO, STDERR_FILENO);
	setsid(); /* it goes on when this daemon is restarted: it may be moving somebody's files */
}

static void on_ended(GObject *o, GAsyncResult *res, gpointer data)
{
	Program *p = data;
	GSubprocess *s = G_SUBPROCESS(o);
	g_subprocess_wait_finish(s, res, NULL);
	g_message("%s has ended (%s %d)", p->name, g_subprocess_get_if_exited(s) ? "status" : "signal",
		  g_subprocess_get_if_exited(s) ? g_subprocess_get_exit_status(s) : g_subprocess_get_term_sig(s));
	g_clear_object(&p->running);
}

static void start(Call *c)
{
	const char *name, *x11;
	gint32 handle;
	Program *p = NULL;
	g_variant_get(c->args, "(&sh&s)", &name, &handle, &x11);
	for (gsize i = 0; i < G_N_ELEMENTS(programs); i++)
		if (!strcmp(name, programs[i].name))
			p = &programs[i];
	if (!p) {
		call_fail(c, ERR_NOT_ALLOWED, "Andesite does not start this program as the administrator");
		return;
	}
	if (!call_admin(c)) /* not before: nobody should type a password for a program that is refused */
		return;
	if (p->running) {
		call_fail(c, ERR_BUSY, "%s is already open", p->title);
		return;
	}
	g_autofree char *file = file_of(p), *from = unsigned_part(p->package);
	if (!file) {
		call_fail(c, ERR_UNAVAILABLE, "%s is not installed", p->title);
		return;
	}
	if (from) {
		call_fail(c, ERR_NOT_ALLOWED, "%s uses the package %s, which nobody has signed", p->title, from);
		return;
	}
	if (*x11 && (*x11 != ':' || strlen(x11) > 6 || !x11[1] || strspn(x11 + 1, "0123456789") != strlen(x11 + 1))) {
		call_fail(c, ERR_INVALID, "Not a display of this computer");
		return;
	}
	GUnixFDList *fds = g_dbus_message_get_unix_fd_list(g_dbus_method_invocation_get_message(c->inv));
	int domain = 0, fd = fds ? g_unix_fd_list_get(fds, handle, NULL) : -1;
	if (fd < 0 || getsockopt(fd, SOL_SOCKET, SO_DOMAIN, &domain, &(socklen_t){ sizeof domain }) || domain != AF_UNIX) {
		if (fd >= 0)
			close(fd);
		call_fail(c, ERR_INVALID, "This needs a connection to the desktop");
		return;
	}
	g_autofree char *set = conf_get("/etc/locale.conf", "LANG"), *lang = g_strconcat("LANG=", set && *set ? set : "C.UTF-8", NULL),
			*display = g_strconcat("DISPLAY=", x11, NULL);
	const char *env[] = { "PATH=/usr/bin", "HOME=/root", "USER=root", "WAYLAND_SOCKET=3", "GDK_BACKEND=wayland,x11", "XDG_CURRENT_DESKTOP=Andesite",
			      "DBUS_SESSION_BUS_ADDRESS=disabled:", lang, *x11 ? display : NULL, NULL };
	g_autoptr(GSubprocessLauncher) l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_NONE);
	g_autoptr(GError) error = NULL;
	g_subprocess_launcher_set_environ(l, (char **)env);
	g_subprocess_launcher_set_cwd(l, "/");
	/* What it says goes to a file and not to this daemon's log: a pipe would break when the daemon is restarted. */
	g_autofree char *run = root_path("/run/andesite"), *log = g_strconcat(run, "/", p->name, ".log", NULL);
	g_mkdir_with_parents(run, 0755);
	g_subprocess_launcher_set_stdout_file_path(l, log);
	g_subprocess_launcher_set_child_setup(l, own_session, NULL, NULL);
	g_subprocess_launcher_take_fd(l, fd, 3);
	p->running = g_subprocess_launcher_spawn(l, &error, file, NULL);
	if (!p->running) {
		call_fail(c, ERR_FAILED, "%s does not start: %s", p->title, error->message);
		return;
	}
	g_message("uid %u started %s as the administrator", c->uid, p->name);
	g_subprocess_wait_async(p->running, NULL, on_ended, p);
	call_return(c, NULL);
}

void programs_init(void)
{
	static const Method m[] = { { "Programs", "Start", FREE, start }, { 0 } };
	methods_add(m);
}
