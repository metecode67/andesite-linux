/* Volumes: what udev knows about block devices, mounted for the person who asks. */
#include "daemon.h"
#include <errno.h>
#include <fcntl.h>
#include <libudev.h>
#include <linux/cdrom.h>
#include <pwd.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#define MEDIA "/run/media"

typedef struct { char *device, *point, *fstype; } Mount;

static void mount_free(Mount *m)
{
	g_free(m->device);
	g_free(m->point);
	g_free(m->fstype);
	g_free(m);
}

static GPtrArray *mounts(void)
{
	GPtrArray *a = g_ptr_array_new_with_free_func((GDestroyNotify)mount_free);
	g_autofree char *t = NULL;
	g_file_get_contents("/proc/self/mountinfo", &t, NULL, NULL);
	g_auto(GStrv) lines = g_strsplit(t ? t : "", "\n", -1);
	for (char **l = lines; *l; l++) {
		/* id parent major:minor root point options [tags] - fstype source superoptions */
		g_auto(GStrv) f = g_strsplit(*l, " ", -1);
		guint n = g_strv_length(f), dash = 6;
		while (dash < n && strcmp(f[dash], "-"))
			dash++;
		if (dash + 2 >= n || *f[dash + 2] != '/')
			continue;
		Mount *m = g_new0(Mount, 1);
		m->point = g_strcompress(f[4]); /* \040 and friends */
		g_autofree char *src = g_strcompress(f[dash + 2]);
		char *real = realpath(src, NULL);
		m->device = g_strdup(real ? real : src);
		m->fstype = g_strdup(f[dash + 1]);
		free(real);
		g_ptr_array_add(a, m);
	}
	return a;
}

static const char *mounted_at(GPtrArray *a, const char *device)
{
	const char *best = NULL;
	for (guint i = 0; i < a->len; i++) {
		Mount *m = g_ptr_array_index(a, i);
		if (!strcmp(m->device, device) && (!best || !strcmp(m->point, "/") || strlen(m->point) < strlen(best)))
			best = m->point;
	}
	return best;
}

static struct udev_device *whole_disk(struct udev_device *dev) /* borrowed */
{
	const char *type = udev_device_get_devtype(dev);
	return type && !strcmp(type, "partition") ? udev_device_get_parent_with_subsystem_devtype(dev, "block", "disk") : dev;
}

/* USB sticks, card readers and discs, but not an internal disk in a hot-plug slot. */
static gboolean is_removable(struct udev_device *dev)
{
	struct udev_device *disk = whole_disk(dev);
	const char *r = disk ? udev_device_get_sysattr_value(disk, "removable") : NULL;
	const char *b = udev_device_get_property_value(dev, "ID_BUS");
	return (r && !strcmp(r, "1")) || (b && !strcmp(b, "usb")) || (disk && strstr(udev_device_get_syspath(disk), "/mmc_host/") && r && *r == '1');
}

static gboolean is_system(GPtrArray *a, struct udev_device *dev)
{
	/* Any part of the disk that holds a system directory */
	static const char *const points[] = { "/", "/usr", "/boot", "/boot/efi", "/home", "/var", "/run/initramfs", "/run/andesite" };
	const char *node = udev_device_get_devnode(dev);
	for (guint i = 0; i < a->len; i++) {
		Mount *m = g_ptr_array_index(a, i);
		if (strcmp(m->device, node))
			continue;
		for (gsize k = 0; k < G_N_ELEMENTS(points); k++)
			if (!strcmp(m->point, points[k]) || (k >= 6 && g_str_has_prefix(m->point, points[k])))
				return TRUE;
	}
	/* Encrypted or logical volumes on top of it, or swap */
	g_autofree char *holders = g_strconcat(udev_device_get_syspath(dev), "/holders", NULL), *swaps = read_text("/proc/swaps");
	g_autofree char *swap = g_strconcat("\n", node, " ", NULL);
	g_autoptr(GDir) h = g_dir_open(holders, 0, NULL);
	if ((h && g_dir_read_name(h)) || (swaps && strstr(swaps, swap)))
		return TRUE;
	const char *type = udev_device_get_property_value(dev, "ID_PART_ENTRY_TYPE");
	return type && !strcmp(type, "c12a7328-f81f-11d2-ba4b-00a0c93ec93b") && !is_removable(dev); /* EFI system partition */
}

static gboolean is_volume(struct udev_device *dev)
{
	const char *usage = udev_device_get_property_value(dev, "ID_FS_USAGE"), *name = udev_device_get_sysname(dev);
	return usage && !strcmp(usage, "filesystem") && udev_device_get_devnode(dev) && !g_str_has_prefix(name, "loop") &&
	       !g_str_has_prefix(name, "ram") && !g_str_has_prefix(name, "zram");
}

static char *label_of(struct udev_device *dev)
{
	const char *enc = udev_device_get_property_value(dev, "ID_FS_LABEL_ENC");
	if (!enc || !*enc)
		return g_strdup("");
	/* udev writes unusual bytes as \xNN */
	GString *s = g_string_new(NULL);
	for (; *enc; enc++)
		if (enc[0] == '\\' && enc[1] == 'x' && g_ascii_isxdigit(enc[2]) && g_ascii_isxdigit(enc[3])) {
			g_string_append_c(s, (char)(g_ascii_xdigit_value(enc[2]) << 4 | g_ascii_xdigit_value(enc[3])));
			enc += 3;
		} else
			g_string_append_c(s, *enc);
	g_autofree char *raw = g_string_free(s, FALSE);
	char *v = g_utf8_make_valid(raw, -1);
	for (char *c = v; *c; c++)
		if (g_ascii_iscntrl(*c))
			*c = ' ';
	return g_strstrip(v);
}

static GVariant *describe(struct udev_device *dev, GPtrArray *a)
{
	const char *node = udev_device_get_devnode(dev), *point = mounted_at(a, node), *sectors = udev_device_get_sysattr_value(dev, "size");
	const char *fs = udev_device_get_property_value(dev, "ID_FS_TYPE");
	struct udev_device *disk = whole_disk(dev);
	g_autofree char *label = label_of(dev);
	GVariantBuilder b;
	guint64 size = sectors ? g_ascii_strtoull(sectors, NULL, 10) * 512 : 0;
	g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
	dict_add(&b, "device", g_variant_new_string(node));
	dict_add(&b, "label", g_variant_new_string(label));
	dict_add(&b, "fstype", g_variant_new_string(fs && g_utf8_validate(fs, -1, NULL) ? fs : ""));
	dict_add(&b, "size", g_variant_new_uint64(size));
	dict_add(&b, "used", g_variant_new_uint64(0)); /* see measure() */
	dict_add(&b, "mount_point", g_variant_new_string(point && g_utf8_validate(point, -1, NULL) ? point : ""));
	dict_add(&b, "removable", g_variant_new_boolean(is_removable(dev)));
	dict_add(&b, "system", g_variant_new_boolean(is_system(a, dev)));
	dict_add(&b, "drive", g_variant_new_string(disk && udev_device_get_devnode(disk) ? udev_device_get_devnode(disk) : node));
	return g_variant_builder_end(&b);
}

static void device_free(gpointer d)
{
	udev_device_unref(d);
}

static GPtrArray *block_devices(void)
{
	GPtrArray *a = g_ptr_array_new_with_free_func(device_free);
	struct udev_enumerate *en = udev && !opt_root ? udev_enumerate_new(udev) : NULL;
	struct udev_list_entry *le;
	if (!en)
		return a;
	udev_enumerate_add_match_subsystem(en, "block");
	udev_enumerate_scan_devices(en);
	udev_list_entry_foreach(le, udev_enumerate_get_list_entry(en)) {
		struct udev_device *d = udev_device_new_from_syspath(udev, udev_list_entry_get_name(le));
		if (d)
			g_ptr_array_add(a, d);
	}
	udev_enumerate_unref(en);
	return a;
}

/* The size and use of mounted file systems. FAT counts its free clusters in the whole
 * table the first time, and a drive that has a problem may answer very late. */
static void measure(GTask *t, gpointer src, gpointer data, GCancellable *cancel)
{
	GVariantBuilder b;
	GVariantIter it;
	GVariant *volume;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	g_variant_iter_init(&it, data);
	while ((volume = g_variant_iter_next_value(&it))) {
		g_autoptr(GVariantDict) d = g_variant_dict_new(volume);
		const char *point = "";
		struct statvfs v;
		g_variant_lookup(volume, "mount_point", "&s", &point);
		if (*point && !statvfs(point, &v)) {
			g_variant_dict_insert(d, "size", "t", (guint64)v.f_blocks * v.f_frsize);
			g_variant_dict_insert(d, "used", "t", (guint64)(v.f_blocks - v.f_bfree) * v.f_frsize);
		}
		g_variant_builder_add_value(&b, g_variant_dict_end(d));
		g_variant_unref(volume);
	}
	g_task_return_pointer(t, g_variant_ref_sink(g_variant_builder_end(&b)), (GDestroyNotify)g_variant_unref);
}

static void measured(GObject *o, GAsyncResult *res, gpointer call)
{
	g_autoptr(GVariant) volumes = g_task_propagate_pointer(G_TASK(res), NULL);
	call_return(call, g_variant_new("(@aa{sv})", volumes));
}

static void list_volumes(Call *c)
{
	g_autoptr(GPtrArray) devs = block_devices(), m = mounts();
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < devs->len; i++)
		if (is_volume(g_ptr_array_index(devs, i)))
			g_variant_builder_add_value(&b, describe(g_ptr_array_index(devs, i), m));
	g_autoptr(GTask) t = g_task_new(NULL, NULL, measured, c);
	g_task_set_task_data(t, g_variant_ref_sink(g_variant_builder_end(&b)), (GDestroyNotify)g_variant_unref);
	g_task_run_in_thread(t, measure);
}

/* The volume with this device node, found by asking udev and not the path. */
static struct udev_device *volume_arg(Call *c, const char *node)
{
	g_autoptr(GPtrArray) devs = block_devices();
	for (guint i = 0; i < devs->len; i++) {
		struct udev_device *d = g_ptr_array_index(devs, i);
		if (!g_strcmp0(udev_device_get_devnode(d), node))
			return udev_device_ref(d);
	}
	call_fail(c, ERR_INVALID, "There is no such drive");
	return NULL;
}

/* A directory below /run/media/USER that only root can rename things in, and only the user can enter. */
static char *make_point(const User *u, const char *label, const char *node, GError **error)
{
	g_autofree char *base = g_path_get_basename(node), *name = g_strndup(label, 60);
	struct stat st;
	g_strdelimit(name, "/\\", '_');
	g_autofree char *safe = g_utf8_make_valid(name, -1);
	g_strstrip(safe);
	if (!*safe || *safe == '.') {
		g_free(safe);
		safe = g_strdup(base);
	}
	if ((mkdir(MEDIA, 0755) && errno != EEXIST) || lstat(MEDIA, &st) || !S_ISDIR(st.st_mode) || st.st_uid)
		goto fail;
	int media = open(MEDIA, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
	int home = -1;
	if (media >= 0) {
		if (!mkdirat(media, u->name, 0750) || errno == EEXIST)
			home = openat(media, u->name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		close(media);
	}
	if (home < 0 || fchown(home, 0, u->gid) || fchmod(home, 0750)) {
		if (home >= 0)
			close(home);
		goto fail;
	}
	for (int i = 1; i < 100; i++) {
		g_autofree char *n = i == 1 ? g_strdup(safe) : g_strdup_printf("%s %d", safe, i);
		if (!mkdirat(home, n, 0755)) {
			close(home);
			return g_strdup_printf(MEDIA "/%s/%s", u->name, n);
		}
		if (errno != EEXIST)
			break;
	}
	close(home);
fail:
	g_set_error(error, G_IO_ERROR, G_IO_ERROR_FAILED, "Cannot make a mount point: %s", g_strerror(errno));
	return NULL;
}

typedef struct { Call *c; char *node, *point, *fs, *opts; int err; } MountJob;

static void mount_thread(GTask *t, gpointer src, gpointer data, GCancellable *cancel)
{
	MountJob *j = data;
	unsigned long flags = MS_NOSUID | MS_NODEV | MS_RELATIME;
	/* The kernel driver is named here, never taken from the medium. */
	static const struct { const char *id, *driver; gboolean ro, owner; } known[] = {
		{ "vfat", "vfat", 0, 1 }, { "exfat", "exfat", 0, 1 }, { "ntfs", "ntfs3", 0, 1 }, { "iso9660", "iso9660", 1, 1 }, { "udf", "udf", 1, 1 },
		{ "ext4", "ext4", 0, 0 }, { "ext3", "ext4", 0, 0 }, { "ext2", "ext4", 0, 0 }, { "btrfs", "btrfs", 0, 0 }, { "xfs", "xfs", 0, 0 },
		{ "f2fs", "f2fs", 0, 0 },
	};
	j->err = ENODEV;
	for (gsize i = 0; i < G_N_ELEMENTS(known); i++) {
		if (strcmp(known[i].id, j->fs))
			continue;
		const char *opts = known[i].owner ? j->opts : NULL;
		j->err = mount(j->node, j->point, known[i].driver, flags | (known[i].ro ? MS_RDONLY : 0), opts) ? errno : 0;
		if (j->err == EROFS || j->err == EACCES) /* write protected */
			j->err = mount(j->node, j->point, known[i].driver, flags | MS_RDONLY, opts) ? errno : 0;
	}
	g_task_return_boolean(t, TRUE);
}

static void mount_done(GObject *o, GAsyncResult *res, gpointer user)
{
	MountJob *j = user;
	if (!j->err) {
		g_message("mounted %s on %s", j->node, j->point);
		call_return(j->c, g_variant_new("(s)", j->point));
	} else {
		rmdir(j->point);
		if (j->err == ENODEV)
			call_fail(j->c, ERR_UNAVAILABLE, "This drive has a file system Andesite cannot read (%s)", j->fs);
		else
			call_fail(j->c, ERR_FAILED, "Cannot open the drive: %s", g_strerror(j->err));
	}
	g_free(j->node);
	g_free(j->point);
	g_free(j->fs);
	g_free(j->opts);
	g_free(j);
}

static void mount_volume(Call *c)
{
	const char *node;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(&s)", &node);
	struct udev_device *dev = volume_arg(c, node);
	if (!dev)
		return;
	g_autoptr(GPtrArray) m = mounts();
	const char *at = mounted_at(m, node), *fs = udev_device_get_property_value(dev, "ID_FS_TYPE");
	g_autoptr(User) u = user_by_uid(c->uid);
	g_autofree char *label = label_of(dev);
	if (!is_volume(dev) || !fs)
		call_fail(c, ERR_INVALID, "There is nothing to open on this drive");
	else if (at)
		call_return(c, g_variant_new("(s)", g_utf8_validate(at, -1, NULL) ? at : ""));
	else if (!u)
		call_fail(c, ERR_NOT_ALLOWED, "You have no account here");
	else if (is_removable(dev) || call_admin(c)) {
		char *point = make_point(u, *label ? label : fs, node, &error);
		if (!point)
			call_fail(c, ERR_FAILED, "%s", error->message);
		else {
			MountJob *j = g_new0(MountJob, 1);
			j->c = c;
			j->node = g_strdup(node);
			j->point = point;
			j->fs = g_strdup(fs);
			j->opts = g_strdup_printf("uid=%u,gid=%u%s", u->uid, u->gid,
						  !strcmp(fs, "vfat") ? ",utf8,fmask=0133,dmask=0022,flush" : !strcmp(fs, "exfat") ? ",fmask=0133,dmask=0022" : "");
			g_autoptr(GTask) t = g_task_new(NULL, NULL, mount_done, j); /* reading a slow disc takes a while */
			g_task_set_task_data(t, j, NULL);
			g_task_run_in_thread(t, mount_thread);
		}
	}
	udev_device_unref(dev);
}

/* May this caller unmount what is mounted there? */
static gboolean may_unmount(Call *c, const char *point)
{
	g_autoptr(User) u = user_by_uid(c->uid);
	g_autofree char *mine = u ? g_strdup_printf(MEDIA "/%s/", u->name) : NULL;
	return (mine && g_str_has_prefix(point, mine)) || c->privileged;
}

typedef struct { Call *c; GPtrArray *points; char *disk, *syspath; gboolean eject, optical; int err; } Unmount;

static void unmount_thread(GTask *t, gpointer src, gpointer data, GCancellable *cancel)
{
	Unmount *u = data;
	for (guint i = 0; i < u->points->len && !u->err; i++) {
		const char *p = g_ptr_array_index(u->points, i);
		if (umount2(p, UMOUNT_NOFOLLOW))
			u->err = errno; /* flushes to the medium, so it can take long */
		else if (g_str_has_prefix(p, MEDIA "/"))
			rmdir(p);
	}
	if (u->eject && !u->err) {
		if (u->optical) {
			int fd = open(u->disk, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
			if (fd < 0 || (ioctl(fd, CDROM_LOCKDOOR, 0), ioctl(fd, CDROMEJECT)))
				u->err = errno;
			if (fd >= 0)
				close(fd);
		} else {
			sync();
			/* Stops the drive and detaches it; it comes back when plugged in again. */
			g_autofree char *del = g_strconcat(u->syspath, "/device/delete", NULL);
			if (g_file_test(del, G_FILE_TEST_EXISTS))
				write_sysfs(del, "1", NULL);
		}
	}
	g_task_return_boolean(t, TRUE);
}

static void unmount_done(GObject *o, GAsyncResult *res, gpointer user)
{
	Unmount *u = user;
	if (!u->err)
		call_return(u->c, NULL);
	else if (u->err == EBUSY)
		call_fail(u->c, ERR_BUSY, "The drive is in use. Close the files on it and try again");
	else
		call_fail(u->c, ERR_FAILED, "Cannot remove the drive: %s", g_strerror(u->err));
	g_ptr_array_unref(u->points);
	g_free(u->disk);
	g_free(u->syspath);
	g_free(u);
}

static void unmount_or_eject(Call *c, gboolean eject)
{
	const char *node;
	g_variant_get(c->args, "(&s)", &node);
	struct udev_device *dev = volume_arg(c, node);
	if (!dev)
		return;
	struct udev_device *disk = whole_disk(dev);
	const char *disknode = disk ? udev_device_get_devnode(disk) : NULL, *cd = udev_device_get_property_value(dev, "ID_CDROM");
	g_autoptr(GPtrArray) m = mounts(), devs = block_devices(), points = g_ptr_array_new_with_free_func(g_free);
	gboolean ok = TRUE, system = FALSE;
	for (guint i = 0; i < devs->len; i++) {
		struct udev_device *d = g_ptr_array_index(devs, i), *dd = whole_disk(d);
		const char *n = udev_device_get_devnode(d);
		if (!n || (eject ? g_strcmp0(dd ? udev_device_get_devnode(dd) : NULL, disknode) : strcmp(n, node)))
			continue;
		system |= is_system(m, d);
		for (guint k = m->len; k-- > 0;) { /* last mounted first */
			Mount *x = g_ptr_array_index(m, k);
			if (strcmp(x->device, n))
				continue;
			ok &= may_unmount(c, x->point);
			g_ptr_array_add(points, g_strdup(x->point));
		}
	}
	if (system)
		call_fail(c, ERR_NOT_ALLOWED, "The system runs from this drive");
	else if (!ok)
		call_fail(c, ERR_AUTH_REQUIRED, "Somebody else opened this drive");
	else if (eject && !is_removable(dev))
		call_fail(c, ERR_NOT_ALLOWED, "This drive is built in");
	else if (!eject && !points->len)
		call_return(c, NULL);
	else {
		Unmount *u = g_new0(Unmount, 1);
		u->c = c;
		u->points = g_steal_pointer(&points);
		u->eject = eject;
		u->optical = cd != NULL;
		u->disk = g_strdup(disknode ? disknode : node);
		u->syspath = g_strdup(udev_device_get_syspath(disk ? disk : dev));
		g_autoptr(GTask) t = g_task_new(NULL, NULL, unmount_done, u);
		g_task_set_task_data(t, u, NULL);
		g_task_run_in_thread(t, unmount_thread);
	}
	udev_device_unref(dev);
}

static void unmount_volume(Call *c)
{
	unmount_or_eject(c, FALSE);
}

static void eject_volume(Call *c)
{
	unmount_or_eject(c, TRUE);
}

static GHashTable *seen; /* device nodes of the volumes that were announced */

void storage_uevent(struct udev_device *dev, const char *action)
{
	const char *node = udev_device_get_devnode(dev);
	if (!node || !seen)
		return;
	gboolean there = strcmp(action, "remove") && is_volume(dev);
	if (there && !g_hash_table_contains(seen, node)) {
		g_autoptr(GPtrArray) m = mounts();
		g_hash_table_add(seen, g_strdup(node));
		emit("Storage", "VolumeAdded", g_variant_new("(@a{sv})", describe(dev, m)));
	} else if (!there && g_hash_table_contains(seen, node)) {
		g_autoptr(GPtrArray) m = mounts();
		g_autofree char *copy = g_strdup(node);
		for (guint i = 0; i < m->len; i++) { /* pulled out without asking: do not leave a dead mount */
			Mount *x = g_ptr_array_index(m, i);
			if (!strcmp(x->device, node) && g_str_has_prefix(x->point, MEDIA "/") && !umount2(x->point, MNT_DETACH | UMOUNT_NOFOLLOW))
				rmdir(x->point);
		}
		g_hash_table_remove(seen, node);
		emit("Storage", "VolumeRemoved", g_variant_new("(s)", copy));
	}
}

void storage_init(void)
{
	static const Method m[] = {
		{ "Storage", "ListVolumes", FREE, list_volumes }, { "Storage", "Mount", FREE, mount_volume },
		{ "Storage", "Unmount", FREE, unmount_volume }, { "Storage", "Eject", FREE, eject_volume }, { 0 }
	};
	g_autoptr(GPtrArray) devs = block_devices();
	methods_add(m);
	seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
	for (guint i = 0; i < devs->len; i++)
		if (is_volume(g_ptr_array_index(devs, i)))
			g_hash_table_add(seen, g_strdup(udev_device_get_devnode(g_ptr_array_index(devs, i))));
}
