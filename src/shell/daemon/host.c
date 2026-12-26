/* Host, Time and Locale: what the machine is called, what it is, and its defaults. */
#include "daemon.h"
#include <stdio.h>
#include <sys/stat.h>
#include <sys/timex.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>

static void string_prop(const char *iface, const char *name, const char *v)
{
	g_autofree char *s = g_utf8_make_valid(v ? v : "", -1);
	prop_set(iface, name, g_variant_new_string(s));
}

/* --- Host --- */

static char *cpu_name(void)
{
	g_autofree char *t = read_text("/proc/cpuinfo");
	char *p = t ? strstr(t, "model name") : NULL, *v = p ? strchr(p, ':') : NULL;
	if (!v)
		return g_strdup("");
	v = g_strstrip(g_strndup(v + 1, strcspn(v + 1, "\n")));
	char *at = strstr(v, " @");
	if (at)
		*at = 0;
	g_auto(GStrv) a = g_strsplit(v, "(R)", -1);
	g_autofree char *b = g_strjoinv("", a);
	g_auto(GStrv) d = g_strsplit(b, "(TM)", -1);
	g_free(v);
	return g_strjoinv("", d);
}

/* Look "vvvv dddd" up in the PCI ID list. */
static char *pci_name(const char *vendor, const char *device)
{
	static const char *const lists[] = { "/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids" };
	FILE *f = NULL;
	char *line = NULL, *vname = NULL, *dname = NULL;
	size_t cap = 0;
	for (gsize i = 0; i < G_N_ELEMENTS(lists) && !f; i++) {
		g_autofree char *p = root_path(lists[i]);
		f = fopen(p, "re");
	}
	while (f && !dname && getline(&line, &cap, f) > 0) {
		g_strchomp(line);
		if (!vname && !g_ascii_strncasecmp(line, vendor, 4) && line[4] == ' ')
			vname = g_strdup(line + 6);
		else if (vname && *line && *line != '\t' && *line != '#')
			break;
		else if (vname && line[0] == '\t' && line[1] != '\t' && !g_ascii_strncasecmp(line + 1, device, 4))
			dname = g_strdup(line + 7);
	}
	free(line);
	if (f)
		fclose(f);
	char *open = dname ? strchr(dname, '[') : NULL; /* "Navi 31 [Radeon RX 7900 XT]": people know the name in brackets */
	char *close = open ? strchr(open, ']') : NULL;
	char *full = NULL;
	if (vname) {
		char *vo = strrchr(vname, '['), *vc = vo ? strchr(vo, ']') : NULL;
		if (vc)
			*vc = 0;
		const char *v = vc ? vo + 1 : vname;
		full = dname ? g_strdup_printf("%s %.*s", v, close ? (int)(close - open - 1) : (int)strlen(dname), close ? open + 1 : dname)
			     : g_strdup(v);
	}
	g_free(vname);
	g_free(dname);
	return full;
}

static char *gpu_names(void)
{
	g_autofree char *base = root_path("/sys/class/drm");
	g_autoptr(GDir) d = g_dir_open(base, 0, NULL);
	g_autoptr(GPtrArray) names = g_ptr_array_new_with_free_func(g_free);
	for (const char *e; d && (e = g_dir_read_name(d));) {
		if (!g_str_has_prefix(e, "card") || strchr(e, '-'))
			continue;
		g_autofree char *vp = g_strdup_printf("/sys/class/drm/%s/device/vendor", e);
		g_autofree char *dp = g_strdup_printf("/sys/class/drm/%s/device/device", e);
		g_autofree char *v = read_text(vp), *dev = read_text(dp), *n = NULL;
		if (v && dev && strlen(v) == 6 && strlen(dev) == 6)
			n = pci_name(v + 2, dev + 2);
		if (n && !g_ptr_array_find_with_equal_func(names, n, g_str_equal, NULL))
			g_ptr_array_add(names, g_steal_pointer(&n));
	}
	g_ptr_array_add(names, NULL);
	return g_strjoinv(", ", (char **)names->pdata);
}

static void refresh_hostname(void)
{
	g_autofree char *h = read_text("/etc/hostname");
	if (!h || !*h) {
		g_free(h);
		h = g_strdup(g_get_host_name());
	}
	string_prop("Host", "Hostname", h);
}

static gboolean junk(const char *s)
{
	return !s || !*s || strstr(s, "filled by") || !strcmp(s, "Default string") || !strcmp(s, "System Product Name");
}

static void host_facts(void)
{
	struct utsname u;
	g_autofree char *name = conf_get("/etc/os-release", "NAME"), *ver = conf_get("/etc/os-release", "VERSION_ID");
	g_autofree char *vendor = read_text("/sys/class/dmi/id/sys_vendor"), *product = read_text("/sys/class/dmi/id/product_name");
	g_autofree char *cpu = cpu_name(), *gpu = gpu_names(), *mem = read_text("/proc/meminfo"), *efi = root_path("/sys/firmware/efi");
	g_autofree char *model = junk(product) ? g_strdup("") : junk(vendor) ? g_strdup(product) : g_strdup_printf("%s %s", vendor, product);
	string_prop("Host", "OsName", name ? name : "Andesite Linux");
	string_prop("Host", "OsVersion", ver);
	if (!uname(&u))
		string_prop("Host", "Kernel", u.release);
	string_prop("Host", "Model", model);
	string_prop("Host", "Cpu", cpu);
	string_prop("Host", "Gpu", gpu);
	const char *t = mem ? strstr(mem, "MemTotal:") : NULL;
	prop_set("Host", "MemoryTotal", g_variant_new_uint64(t ? g_ascii_strtoull(t + 9, NULL, 10) * 1024 : 0));
	string_prop("Host", "Firmware", g_file_test(efi, G_FILE_TEST_IS_DIR) ? "UEFI" : "BIOS");
	prop_set("Host", "Live", g_variant_new_boolean(is_live()));
}

static void set_hostname(Call *c)
{
	const char *h;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(&s)", &h);
	if (!valid_hostname(h)) {
		call_fail(c, ERR_INVALID, "A computer name has letters, digits and dashes, 63 at most");
		return;
	}
	g_autofree char *line = g_strconcat(h, "\n", NULL);
	if (!write_atomic("/etc/hostname", line, strlen(line), 0644, &error)) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	if (!opt_root && sethostname(h, strlen(h)))
		g_warning("sethostname: %m");
	refresh_hostname();
	call_return(c, NULL);
}

/* --- Time --- */

static guint sync_id;

static gboolean check_synchronized(gpointer unused)
{
	struct timex tx = { 0 };
	gboolean ok = adjtimex(&tx) >= 0 && !(tx.status & STA_UNSYNC);
	prop_set("Time", "Synchronized", g_variant_new_boolean(ok));
	if (!ok && prop_bool("Time", "Ntp"))
		return G_SOURCE_CONTINUE;
	sync_id = 0;
	return G_SOURCE_REMOVE;
}

static void refresh_time(void)
{
	g_autofree char *p = root_path("/etc/localtime"), *link = g_file_read_link(p, NULL);
	const char *z = link ? strstr(link, "/zoneinfo/") : NULL;
	string_prop("Time", "Timezone", z ? z + strlen("/zoneinfo/") : "UTC");
	prop_set("Time", "Ntp", g_variant_new_boolean(service_enabled("chronyd")));
	/* The kernel does not announce this, so look until it is true. */
	if (!sync_id && check_synchronized(NULL))
		sync_id = g_timeout_add_seconds(20, check_synchronized, NULL);
}

static void set_timezone(Call *c)
{
	const char *z;
	struct stat st;
	g_variant_get(c->args, "(&s)", &z);
	g_autofree char *rel = g_strconcat("/usr/share/zoneinfo/", z, NULL), *file = root_path(rel), *link = root_path("/etc/localtime");
	g_autofree char *tmp = g_strconcat(link, ".andesited~", NULL), *target = g_strconcat("..", rel, NULL);
	char magic[4] = "";
	FILE *f = NULL;
	gboolean ok = *z && strlen(z) < 64 && strspn(z, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789/_+-") == strlen(z) &&
		      *z != '/' && !stat(file, &st) && S_ISREG(st.st_mode) && (f = fopen(file, "re")) && fread(magic, 4, 1, f) == 1 &&
		      !memcmp(magic, "TZif", 4);
	if (f)
		fclose(f);
	if (!ok) {
		call_fail(c, ERR_INVALID, "There is no such time zone");
		return;
	}
	unlink(tmp);
	if (symlink(target, tmp) || rename(tmp, link)) {
		call_fail(c, ERR_FAILED, "Cannot change the time zone: %m");
		return;
	}
	refresh_time();
	call_return(c, NULL);
}

static void ntp_changed(gboolean ok, const char *out, const char *err, gpointer call)
{
	refresh_time();
	run_answers_call(ok, out, err, call);
}

static void set_ntp(Call *c)
{
	gboolean on;
	g_variant_get(c->args, "(b)", &on);
	RUN(NULL, ntp_changed, c, "service", on ? "enable" : "disable", "--now", "chronyd");
}

static void set_time(Call *c)
{
	gint64 t;
	g_variant_get(c->args, "(x)", &t);
	if (prop_bool("Time", "Ntp")) {
		call_fail(c, ERR_FAILED, "The clock is set automatically. Turn that off first");
		return;
	}
	if (t < 1767225600 || t > 4102444800) { /* 2026 to 2100 */
		call_fail(c, ERR_INVALID, "That time is out of range");
		return;
	}
	struct timespec ts = { .tv_sec = t };
	if (!opt_root && clock_settime(CLOCK_REALTIME, &ts)) {
		call_fail(c, ERR_FAILED, "Cannot set the clock: %m");
		return;
	}
	RUN(NULL, run_answers_call, c, "hwclock", "--systohc");
}

/* --- Locale --- */

static void refresh_locale(void)
{
	g_autofree char *lang = conf_get("/etc/locale.conf", "LANG");
	g_autofree char *layout = conf_get("/etc/vconsole.conf", "XKBLAYOUT"), *variant = conf_get("/etc/vconsole.conf", "XKBVARIANT");
	string_prop("Locale", "Language", lang && *lang ? lang : "C.UTF-8");
	string_prop("Locale", "KeyboardLayout", layout && *layout ? layout : "us");
	string_prop("Locale", "KeyboardVariant", variant);
}

static void set_language(Call *c)
{
	const char *l;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(&s)", &l);
	if (!g_regex_match_simple("^(C|POSIX|[a-z]{2,3}(_[A-Z]{2})?)(\\.UTF-8)?(@[a-z]{1,12})?$", l, G_REGEX_DOLLAR_ENDONLY, 0)) {
		call_fail(c, ERR_INVALID, "Not a language, such as de_DE.UTF-8");
		return;
	}
	if (!conf_set("/etc/locale.conf", "LANG", l, &error)) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	refresh_locale();
	call_return(c, NULL);
}

/* The console map that goes with an XKB layout, where the names differ or the map is a variant. */
static char *console_keymap(const char *layout, const char *variant)
{
	static const struct { const char *layout, *variant, *map; } maps[] = {
		{ "us", "", "us" }, { "us", "dvorak", "dvorak" }, { "us", "colemak", "colemak" }, { "gb", "", "uk" },
		{ "de", "", "de-latin1" }, { "de", "nodeadkeys", "de-latin1-nodeadkeys" }, { "de", "neo", "neo" },
		{ "at", "", "de-latin1" }, { "fr", "", "fr-latin1" }, { "fr", "bepo", "fr-bepo" }, { "ch", "", "de_CH-latin1" },
		{ "ch", "fr", "fr_CH-latin1" }, { "be", "", "be-latin1" }, { "es", "", "es" }, { "latam", "", "la-latin1" },
		{ "it", "", "it" }, { "pt", "", "pt-latin1" }, { "br", "", "br-abnt2" }, { "se", "", "sv-latin1" },
		{ "no", "", "no-latin1" }, { "dk", "", "dk-latin1" }, { "fi", "", "fi" }, { "is", "", "is-latin1" },
		{ "nl", "", "nl2" }, { "pl", "", "pl2" }, { "cz", "", "cz-lat2" }, { "cz", "qwerty", "cz-qwertz" }, { "sk", "", "sk-qwertz" },
		{ "hu", "", "hu" }, { "ro", "", "ro" }, { "hr", "", "croat" }, { "si", "", "slovene" }, { "rs", "", "sr-latin" },
		{ "tr", "", "trq" }, { "tr", "f", "trf" }, { "ru", "", "ruwin_alt-UTF-8" }, { "ua", "", "ua-utf" }, { "by", "", "by" },
		{ "bg", "", "bg_bds-utf8" }, { "gr", "", "gr" }, { "il", "", "il" }, { "jp", "", "jp106" }, { "ca", "", "cf" },
		{ "ee", "", "et" }, { "lt", "", "lt" }, { "lv", "", "lv" }, { "mk", "", "mk-utf" },
	};
	g_autofree char *first = g_strndup(layout, strcspn(layout, ","));
	g_autofree char *var = g_strndup(variant, strcspn(variant, ","));
	const char *best = NULL;
	for (gsize i = 0; i < G_N_ELEMENTS(maps); i++)
		if (!strcmp(maps[i].layout, first) && (!strcmp(maps[i].variant, var) || (!*maps[i].variant && !best)))
			best = maps[i].map;
	return g_strdup(best ? best : "us");
}

static void set_keyboard(Call *c)
{
	const char *layout, *variant;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(&s&s)", &layout, &variant);
	if (!g_regex_match_simple("^[a-z]{2,8}(,[a-z]{2,8}){0,3}$", layout, G_REGEX_DOLLAR_ENDONLY, 0) ||
	    !g_regex_match_simple("^[A-Za-z0-9_,-]{0,60}$", variant, G_REGEX_DOLLAR_ENDONLY, 0)) {
		call_fail(c, ERR_INVALID, "Not a keyboard layout");
		return;
	}
	g_autofree char *map = console_keymap(layout, variant);
	if (!conf_set("/etc/vconsole.conf", "XKBLAYOUT", layout, &error) || !conf_set("/etc/vconsole.conf", "XKBVARIANT", variant, &error) ||
	    !conf_set("/etc/vconsole.conf", "KEYMAP", map, &error)) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	refresh_locale();
	RUN(NULL, NULL, NULL, "dinitctl", "restart", "--ignore-unstarted", "vconsole");
	call_return(c, NULL);
}

static void etc_changed(void)
{
	refresh_hostname();
	refresh_time();
	refresh_locale();
}

void host_init(void)
{
	static const Method m[] = {
		{ "Host", "SetHostname", ADMIN, set_hostname }, { "Time", "SetTimezone", ADMIN, set_timezone },
		{ "Time", "SetNtp", ADMIN, set_ntp }, { "Time", "SetTime", ADMIN, set_time },
		{ "Locale", "SetLanguage", ADMIN, set_language }, { "Locale", "SetKeyboard", ADMIN, set_keyboard }, { 0 }
	};
	methods_add(m);
	host_facts();
	etc_changed();
	watch_path("/etc", etc_changed);
	watch_path("/etc/dinit.d/boot.d", refresh_time);
}
