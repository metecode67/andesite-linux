/* Power and Backlight: batteries, suspend, lid and power button, screen brightness.
 * Also the udev monitor that this and storage.c live on. */
#include "daemon.h"
#include <errno.h>
#include <fcntl.h>
#include <libudev.h>
#include <linux/input.h>
#include <math.h>
#include <sys/ioctl.h>
#include <unistd.h>

struct udev *udev;

/* --- batteries --- */

static char *supply_attr(const char *dev, const char *attr)
{
	g_autofree char *p = g_strdup_printf("/sys/class/power_supply/%s/%s", dev, attr);
	return read_text(p);
}

static double supply_num(const char *dev, const char *attr)
{
	g_autofree char *t = supply_attr(dev, attr);
	return t && *t ? g_ascii_strtod(t, NULL) : -1;
}

static gboolean power_tick(gpointer unused);

static void refresh_power(void)
{
	g_autofree char *base = root_path("/sys/class/power_supply");
	g_autoptr(GDir) d = g_dir_open(base, 0, NULL);
	gboolean battery = FALSE, mains = FALSE, online = FALSE, charging = FALSE, discharging = FALSE, full = TRUE;
	double now = 0, max = 0, rate = 0, capacity = -1;
	for (const char *e; d && (e = g_dir_read_name(d));) {
		g_autofree char *type = supply_attr(e, "type"), *scope = supply_attr(e, "scope"), *status = NULL, *present = NULL;
		if (!type || (scope && !strcmp(scope, "Device"))) /* the battery of a mouse is not ours */
			continue;
		if (strcmp(type, "Battery")) {
			mains = TRUE;
			online |= supply_num(e, "online") > 0;
			continue;
		}
		present = supply_attr(e, "present");
		if (present && !strcmp(present, "0"))
			continue;
		battery = TRUE;
		status = supply_attr(e, "status");
		charging |= status && !strcmp(status, "Charging");
		discharging |= status && !strcmp(status, "Discharging");
		full &= status && (!strcmp(status, "Full") || !strcmp(status, "Not charging"));
		double volts = supply_num(e, "voltage_now") / 1e6, n = supply_num(e, "energy_now"), m = supply_num(e, "energy_full"),
		       r = supply_num(e, "power_now");
		if (n < 0) { /* charge in µAh instead of energy in µWh */
			volts = volts > 0 ? volts : 1;
			n = supply_num(e, "charge_now") * volts;
			m = supply_num(e, "charge_full") * volts;
			r = supply_num(e, "current_now") * volts;
		}
		if (n >= 0 && m > 0) {
			now += n;
			max += m;
			rate += fabs(r) > 1 ? fabs(r) : 0;
		}
		if (capacity < 0)
			capacity = supply_num(e, "capacity");
	}
	double percent = max > 0 ? 100 * now / max : capacity >= 0 ? capacity : 0;
	gint64 left = 0;
	if (rate > 0 && max > 0)
		left = (gint64)(3600 * (discharging ? now : charging ? max - now : 0) / rate);
	prop_set("Power", "BatteryPresent", g_variant_new_boolean(battery));
	prop_set("Power", "OnBattery", g_variant_new_boolean(battery && (discharging || (mains && !online))));
	prop_set("Power", "BatteryPercent", g_variant_new_double(battery ? CLAMP(round(percent), 0, 100) : 0));
	prop_set("Power", "BatteryState", g_variant_new_string(!battery ? "unknown" : discharging ? "discharging" : charging ? "charging"
								: full ? "full" : "unknown"));
	prop_set("Power", "SecondsLeft", g_variant_new_int64(left > 0 && left < 172800 ? left / 60 * 60 : 0));

	/* Drivers announce plugging and thresholds, but not every percent. */
	static guint timer;
	if (battery && !timer)
		timer = g_timeout_add_seconds(60, power_tick, NULL);
}

static gboolean power_tick(gpointer unused)
{
	refresh_power();
	return G_SOURCE_CONTINUE;
}

/* --- profiles: the firmware's, or the processor's energy preference --- */

#define PLATFORM "/sys/firmware/acpi/platform_profile"
#define EPP "/sys/devices/system/cpu/cpufreq/policy0/energy_performance_preference"

static const struct { const char *name, *platform[3], *epp; } profiles[] = {
	{ "power-saver", { "low-power", "quiet", "cool" }, "power" },
	{ "balanced", { "balanced" }, "balance_performance" },
	{ "performance", { "performance", "balanced-performance" }, "performance" },
};

static gboolean has_word(const char *list, const char *word)
{
	g_auto(GStrv) w = g_strsplit(list ? list : "", " ", -1);
	return word && g_strv_contains((const char *const *)w, word);
}

static const char *platform_choice(gsize i, const char *choices)
{
	for (gsize j = 0; j < 3; j++)
		if (has_word(choices, profiles[i].platform[j]))
			return profiles[i].platform[j];
	return NULL;
}

static void refresh_profile(void)
{
	g_autofree char *choices = read_text(PLATFORM "_choices"), *cur = read_text(choices ? PLATFORM : EPP);
	GVariantBuilder b;
	const char *now = "";
	g_variant_builder_init(&b, G_VARIANT_TYPE_STRING_ARRAY);
	for (gsize i = 0; cur && i < G_N_ELEMENTS(profiles); i++) {
		const char *raw = choices ? platform_choice(i, choices) : profiles[i].epp;
		if (!raw)
			continue;
		g_variant_builder_add(&b, "s", profiles[i].name);
		if (!strcmp(raw, cur) || (!choices && i == 1 && !strcmp(cur, "default")))
			now = profiles[i].name;
	}
	prop_set("Power", "Profiles", g_variant_builder_end(&b));
	prop_set("Power", "Profile", g_variant_new_string(now));
}

static void set_profile(Call *c)
{
	const char *p;
	g_variant_get(c->args, "(&s)", &p);
	g_autofree char *choices = read_text(PLATFORM "_choices");
	for (gsize i = 0; i < G_N_ELEMENTS(profiles); i++) {
		g_autoptr(GError) error = NULL;
		if (strcmp(p, profiles[i].name))
			continue;
		const char *raw = choices ? platform_choice(i, choices) : profiles[i].epp;
		gboolean ok = FALSE;
		if (raw && choices)
			ok = write_sysfs(PLATFORM, raw, &error);
		else if (raw) {
			g_autofree char *base = root_path("/sys/devices/system/cpu/cpufreq");
			g_autoptr(GDir) d = g_dir_open(base, 0, NULL);
			for (const char *e; d && (e = g_dir_read_name(d));) {
				g_autofree char *f = g_strdup_printf("/sys/devices/system/cpu/cpufreq/%s/energy_performance_preference", e);
				ok |= g_str_has_prefix(e, "policy") && write_sysfs(f, raw, NULL);
			}
		}
		if (!ok) {
			call_fail(c, ERR_UNAVAILABLE, "This computer has no such power mode");
			return;
		}
		refresh_profile();
		call_return(c, NULL);
		return;
	}
	call_fail(c, ERR_INVALID, "Not a power mode");
}

/* --- sleep and power off --- */

static gboolean sleeping;

static gboolean can_suspend(void)
{
	g_autofree char *s = read_text("/sys/power/state");
	return has_word(s, "mem");
}

static void sleep_thread(GTask *t, gpointer src, gpointer data, GCancellable *cancel)
{
	g_autoptr(GError) error = NULL;
	if (write_sysfs("/sys/power/state", "mem", &error)) /* returns after waking up */
		g_task_return_boolean(t, TRUE);
	else
		g_task_return_error(t, g_steal_pointer(&error));
}

static void slept(GObject *o, GAsyncResult *res, gpointer call)
{
	g_autoptr(GError) error = NULL;
	gboolean ok = g_task_propagate_boolean(G_TASK(res), &error);
	sleeping = FALSE;
	emit("Power", "Resumed", NULL);
	refresh_power();
	if (!ok)
		g_warning("suspend: %s", error->message);
	if (call && ok)
		call_return(call, NULL);
	else if (call)
		call_fail(call, ERR_FAILED, "The computer could not go to sleep");
}

static gboolean sleep_now(gpointer call)
{
	g_autoptr(GTask) t = g_task_new(NULL, NULL, slept, call);
	g_task_run_in_thread(t, sleep_thread);
	return G_SOURCE_REMOVE;
}

static gboolean start_sleep(Call *c)
{
	if (sleeping || !can_suspend())
		return FALSE;
	sleeping = TRUE;
	emit("Power", "AboutToSleep", NULL);
	g_timeout_add(1000, sleep_now, c); /* time to lock the screen */
	return TRUE;
}

static void do_suspend(Call *c)
{
	if (sleeping)
		call_fail(c, ERR_BUSY, "Already going to sleep");
	else if (!start_sleep(c))
		call_fail(c, ERR_UNAVAILABLE, "This computer cannot sleep");
}

static void do_poweroff(Call *c)
{
	g_message("uid %u powers off", c->uid);
	RUN(NULL, run_answers_call, c, "poweroff");
}

static void do_reboot(Call *c)
{
	g_message("uid %u reboots", c->uid);
	RUN(NULL, run_answers_call, c, "reboot");
}

/* --- lid and power button --- */

static gboolean external_display(void)
{
	g_autofree char *base = root_path("/sys/class/drm");
	g_autoptr(GDir) d = g_dir_open(base, 0, NULL);
	for (const char *e; d && (e = g_dir_read_name(d));) {
		if (!strchr(e, '-') || strstr(e, "eDP") || strstr(e, "LVDS") || strstr(e, "DSI") || strstr(e, "Writeback"))
			continue;
		g_autofree char *p = g_strdup_printf("/sys/class/drm/%s/status", e), *s = read_text(p);
		if (s && !strcmp(s, "connected"))
			return TRUE;
	}
	return FALSE;
}

/* In a session the compositor sees the key and does what the person chose in Settings. */
static gboolean session_running(void)
{
	g_autoptr(GDir) d = g_dir_open("/run/user", 0, NULL);
	for (const char *e; d && (e = g_dir_read_name(d));) {
		g_autofree char *p = g_build_filename("/run/user", e, "andesite/labwc", NULL);
		if (g_file_test(p, G_FILE_TEST_IS_DIR))
			return TRUE;
	}
	return FALSE;
}

static gboolean input_event(gint fd, GIOCondition cond, gpointer node)
{
	struct input_event ev[16];
	ssize_t n = read(fd, ev, sizeof ev);
	if (n < 0 && (errno == EINTR || errno == EAGAIN))
		return G_SOURCE_CONTINUE;
	if (n <= 0) {
		close(fd);
		return G_SOURCE_REMOVE;
	}
	for (gsize i = 0; i < (gsize)n / sizeof *ev; i++) {
		if (ev[i].type == EV_SW && ev[i].code == SW_LID) {
			gboolean closed = ev[i].value != 0;
			prop_set("Power", "LidClosed", g_variant_new_boolean(closed));
			if (closed && !external_display())
				start_sleep(NULL);
		} else if (ev[i].type == EV_KEY && ev[i].value == 1 && !session_running()) {
			if (ev[i].code == KEY_POWER) {
				g_message("power button");
				RUN(NULL, NULL, NULL, "poweroff");
			} else if (ev[i].code == KEY_SLEEP || ev[i].code == KEY_SUSPEND)
				start_sleep(NULL);
		}
	}
	return G_SOURCE_CONTINUE;
}

static void add_input(struct udev_device *dev)
{
	const char *node = udev_device_get_devnode(dev);
	unsigned long sw[SW_CNT / (8 * sizeof(long)) + 1] = { 0 };
	if (!node || !strstr(node, "/event") || !udev_device_has_tag(dev, "power-switch"))
		return;
	int fd = open(node, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		return;
	if (ioctl(fd, EVIOCGSW(sizeof sw), sw) >= 0 && (sw[SW_LID / (8 * sizeof(long))] >> (SW_LID % (8 * sizeof(long))) & 1))
		prop_set("Power", "LidClosed", g_variant_new_boolean(TRUE));
	g_unix_fd_add(fd, G_IO_IN | G_IO_HUP | G_IO_ERR, input_event, NULL);
}

/* --- backlight --- */

static char *backlight; /* directory below /sys/class/backlight */

static void refresh_backlight(void)
{
	static const char *const order[] = { "firmware", "platform", "raw" };
	g_autofree char *base = root_path("/sys/class/backlight");
	g_autoptr(GDir) d = g_dir_open(base, 0, NULL);
	int best = -1;
	g_clear_pointer(&backlight, g_free);
	for (const char *e; d && (e = g_dir_read_name(d));) {
		g_autofree char *p = g_strdup_printf("/sys/class/backlight/%s/type", e), *type = read_text(p);
		for (int i = 0; i < 3; i++)
			if (type && !strcmp(type, order[i]) && (best < 0 || i < best)) {
				best = i;
				g_free(backlight);
				backlight = g_strdup_printf("/sys/class/backlight/%s", e);
			}
	}
	double v = 0;
	if (backlight) {
		g_autofree char *a = g_strconcat(backlight, "/brightness", NULL), *m = g_strconcat(backlight, "/max_brightness", NULL);
		gint64 max = read_int(m, 0);
		v = max > 0 ? (double)read_int(a, 0) / (double)max : 0;
	}
	prop_set("Backlight", "Available", g_variant_new_boolean(backlight != NULL));
	prop_set("Backlight", "Brightness", g_variant_new_double(v));
}

static void set_brightness(Call *c)
{
	double v;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(d)", &v);
	if (!isfinite(v)) {
		call_fail(c, ERR_INVALID, "Not a brightness");
		return;
	}
	if (!backlight) {
		call_fail(c, ERR_UNAVAILABLE, "The brightness of this screen cannot be changed");
		return;
	}
	g_autofree char *a = g_strconcat(backlight, "/brightness", NULL), *m = g_strconcat(backlight, "/max_brightness", NULL);
	gint64 max = read_int(m, 0), n = llround(CLAMP(v, 0, 1) * (double)max);
	g_autofree char *t = g_strdup_printf("%" G_GINT64_FORMAT, MAX(n, MAX(1, max / 100))); /* never quite dark */
	if (!write_sysfs(a, t, &error)) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	refresh_backlight();
	call_return(c, NULL);
}

/* --- udev --- */

static gboolean on_uevent(gint fd, GIOCondition cond, gpointer mon)
{
	static Debounce power_soon;
	struct udev_device *dev;
	while ((dev = udev_monitor_receive_device(mon))) {
		const char *sub = udev_device_get_subsystem(dev), *action = udev_device_get_action(dev);
		if (!g_strcmp0(sub, "power_supply"))
			debounce(&power_soon, 100, refresh_power);
		else if (!g_strcmp0(sub, "backlight"))
			refresh_backlight();
		else if (!g_strcmp0(sub, "block"))
			storage_uevent(dev, action ? action : "");
		else if (!g_strcmp0(sub, "input") && !g_strcmp0(action, "add"))
			add_input(dev);
		udev_device_unref(dev);
	}
	return G_SOURCE_CONTINUE;
}

void uevent_init(void)
{
	static const char *const subs[] = { "power_supply", "backlight", "block", "input" };
	udev = udev_new();
	if (!udev || opt_root) /* tests must not act on the machine they run on */
		return;
	struct udev_monitor *mon = udev_monitor_new_from_netlink(udev, "udev");
	if (!mon) {
		g_warning("no udev events: %m");
		return;
	}
	for (gsize i = 0; i < G_N_ELEMENTS(subs); i++)
		udev_monitor_filter_add_match_subsystem_devtype(mon, subs[i], NULL);
	udev_monitor_enable_receiving(mon);
	g_unix_fd_add(udev_monitor_get_fd(mon), G_IO_IN, on_uevent, mon);

	struct udev_enumerate *en = udev_enumerate_new(udev);
	struct udev_list_entry *le;
	udev_enumerate_add_match_subsystem(en, "input");
	udev_enumerate_scan_devices(en);
	udev_list_entry_foreach(le, udev_enumerate_get_list_entry(en)) {
		struct udev_device *dev = udev_device_new_from_syspath(udev, udev_list_entry_get_name(le));
		if (dev)
			add_input(dev);
		udev_device_unref(dev);
	}
	udev_enumerate_unref(en);
}

void power_init(void)
{
	static const Method m[] = {
		{ "Power", "PowerOff", FREE, do_poweroff }, { "Power", "Reboot", FREE, do_reboot }, { "Power", "Suspend", FREE, do_suspend },
		{ "Power", "SetProfile", FREE, set_profile }, { "Backlight", "SetBrightness", FREE, set_brightness }, { 0 }
	};
	methods_add(m);
	prop_set("Power", "CanSuspend", g_variant_new_boolean(can_suspend()));
	refresh_power();
	refresh_profile();
	refresh_backlight();
}
