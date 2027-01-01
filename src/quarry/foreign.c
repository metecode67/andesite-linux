/* What a package from another distribution may do.
 *
 * Its helper made it from a foreign one, without rights, after checking where that came from.
 * This is the second lock: whatever the helper was given, and whatever it did with it, such a
 * package only adds files to the places where programs live. It runs nothing during the
 * installation, gets no raised rights, and stays out of every directory from which the system
 * itself takes orders. */
#include "quarry.h"
#include <string.h>

static const char *const places[] = { "usr", "etc", "opt" };

/* Read by something that runs as root, or that decides who may do what. Without a slash at the
 * end also every name that begins like this. */
static const char *const closed[] = {
	"etc/andesite", "etc/apparmor", "etc/audit", "etc/bash", "etc/binfmt.d", "etc/cron", "etc/crypttab", "etc/dbus-1", "etc/default",
	"etc/dinit.d", "etc/doas", "etc/environment", "etc/fstab", "etc/group", "etc/gshadow", "etc/host", "etc/init", "etc/iwd", "etc/ld",
	"etc/login", "etc/logrotate", "etc/mkinitramfs", "etc/modprobe.d", "etc/modules", "etc/network", "etc/nftables", "etc/nsswitch",
	"etc/pam", "etc/passwd", "etc/polkit-1", "etc/profile", "etc/quarry", "etc/rc", "etc/resolv", "etc/security", "etc/shadow",
	"etc/shells", "etc/skel", "etc/ssh", "etc/ssl/", "etc/sub", "etc/sudo", "etc/sysctl", "etc/syslog", "etc/systemd", "etc/tmpfiles.d",
	"etc/udev", "etc/xdg/autostart", "etc/zsh",
	"usr/lib/andesite", "usr/lib/binfmt.d", "usr/lib/dinit.d", "usr/lib/environment.d", "usr/lib/firmware", "usr/lib/init",
	"usr/lib/ld-musl", "usr/lib/modprobe.d", "usr/lib/modules", "usr/lib/pam", "usr/lib/quarry", "usr/lib/security",
	"usr/lib/sysctl.d", "usr/lib/systemd", "usr/lib/sysusers.d", "usr/lib/tmpfiles.d", "usr/lib/udev", "usr/local",
	"usr/share/andesite", "usr/share/bash-completion/bash_completion", "usr/share/dbus-1/system", "usr/share/mkinitramfs",
	"usr/share/polkit-1", "usr/share/quarry", "usr/share/wayland-sessions", "usr/share/xsessions",
};

static bool below(const char *path, const char *dir)
{
	size_t n = strlen(dir);
	return !strncmp(path, dir, n) && (!path[n] || path[n] == '/');
}

void foreign_check(const pkg *p)
{
	const char *who = p->repo->foreign;
	size_t n = strlen(who);
	if (p->install)
		die("%s: a package from %s cannot have an install script", p->name, who);
	const list *claims[] = { &p->provide, &p->conflict, &p->replace };
	for (size_t i = 0; i < sizeof claims / sizeof *claims; i++)
		for (size_t j = 0; j < claims[i]->n; j++)
			if (strncmp(claims[i]->v[j], who, n) || claims[i]->v[j][n] != '-')
				die("%s: a package from %s cannot take the place of %s", p->name, who, claims[i]->v[j]);
	for (size_t i = 0; i < p->files->n; i++) {
		const entry *e = &p->files->e[i];
		bool ok = false;
		for (size_t j = 0; j < sizeof places / sizeof *places; j++)
			ok |= below(e->path, places[j]);
		if (!ok)
			die("%s: a package from %s cannot have /%s", p->name, who, e->path);
		for (size_t j = 0; j < sizeof closed / sizeof *closed; j++)
			if (!strncmp(e->path, closed[j], strlen(closed[j])))
				die("%s: a package from %s cannot have /%s, where the system looks for its own", p->name, who, e->path);
		/* musl's loader looks for libraries here; those of another C library have a place of their own */
		if (!strncmp(e->path, "usr/lib/lib", 11) && !strchr(e->path + 11, '/') && strstr(e->path, ".so"))
			die("%s: a package from %s cannot have /%s, a library among Andesite's own", p->name, who, e->path);
		if (e->type == 'd' ? e->mode != 0755 : e->type == 'f' && (e->mode & ~0755u))
			die("%s: a package from %s cannot give /%s the mode %04o", p->name, who, e->path, (unsigned)e->mode);
	}
}
