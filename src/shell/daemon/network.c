/* Network: links from the kernel (rtnetlink tells when to look), Wi-Fi from iwd,
 * addresses from dhcpcd. */
#include "daemon.h"
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <net/if.h>
#include <netdb.h>
#include <net/if_arp.h>
#include <sys/socket.h>
#include <unistd.h>

#define IWD "net.connman.iwd"
#define DHCPCD_CONF "/etc/dhcpcd.conf"
#define STATE "/var/lib/andesite/network.conf"
#define AGENT_PATH OBJECT_PATH "/agent"

static GDBusObjectManager *iwd;
static Debounce soon;
static void refresh(void);

/* --- links --- */

typedef struct { char *name, *type, *mac, *gateway; gboolean up, carrier; GPtrArray *addresses; } Link;

static void link_free(Link *l)
{
	g_free(l->name);
	g_free(l->type);
	g_free(l->mac);
	g_free(l->gateway);
	g_ptr_array_unref(l->addresses);
	g_free(l);
}

static char *net_attr(const char *dev, const char *attr)
{
	g_autofree char *p = g_strdup_printf("/sys/class/net/%s/%s", dev, attr);
	return read_text(p);
}

/* Interfaces a person knows as such: no loopback, bridges, containers or tunnels. */
static const char *link_type(const char *dev)
{
	g_autofree char *phy = root_path(""), *type = net_attr(dev, "type");
	g_autofree char *wifi = g_strdup_printf("%s/sys/class/net/%s/phy80211", phy, dev);
	g_autofree char *wireless = g_strdup_printf("%s/sys/class/net/%s/wireless", phy, dev);
	g_autofree char *device = g_strdup_printf("%s/sys/class/net/%s/device", phy, dev);
	if (g_strcmp0(type, "1")) /* ARPHRD_ETHER */
		return NULL;
	if (g_file_test(wifi, G_FILE_TEST_EXISTS) || g_file_test(wireless, G_FILE_TEST_EXISTS))
		return "wifi";
	return g_file_test(device, G_FILE_TEST_EXISTS) ? "ethernet" : NULL;
}

static GHashTable *gateways(void)
{
	GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
	g_autofree char *v4 = read_text("/proc/net/route"), *v6 = read_text("/proc/net/ipv6_route");
	g_auto(GStrv) a = g_strsplit(v4 ? v4 : "", "\n", -1), b = g_strsplit(v6 ? v6 : "", "\n", -1);
	char dev[32], hex[40], text[INET6_ADDRSTRLEN];
	unsigned dst, gw, flags;
	for (char **l = b; *l; l++) { /* dst len src len gateway metric ref use flags dev */
		unsigned plen;
		struct in6_addr in6;
		if (sscanf(*l, "%*32s %2x %*32s %*x %32s %*x %*x %*x %8x %31s", &plen, hex, &flags, dev) != 4 || plen || !(flags & 2))
			continue;
		for (int i = 0; i < 16; i++)
			in6.s6_addr[i] = (guint8)(g_ascii_xdigit_value(hex[2 * i]) << 4 | g_ascii_xdigit_value(hex[2 * i + 1]));
		g_hash_table_insert(h, g_strdup(dev), g_strdup(inet_ntop(AF_INET6, &in6, text, sizeof text)));
	}
	for (char **l = a; *l; l++)
		if (sscanf(*l, "%31s %8x %8x %8x", dev, &dst, &gw, &flags) == 4 && !dst && (flags & 1)) {
			struct in_addr in = { .s_addr = gw };
			g_hash_table_insert(h, g_strdup(dev), g_strdup(gw ? inet_ntop(AF_INET, &in, text, sizeof text) : ""));
		}
	return h;
}

static GPtrArray *links(void)
{
	GPtrArray *a = g_ptr_array_new_with_free_func((GDestroyNotify)link_free);
	g_autofree char *base = root_path("/sys/class/net");
	g_autoptr(GDir) d = g_dir_open(base, 0, NULL);
	g_autoptr(GHashTable) gw = gateways();
	struct ifaddrs *ifa = NULL;
	if (!opt_root && getifaddrs(&ifa))
		ifa = NULL;
	for (const char *e; d && (e = g_dir_read_name(d));) {
		const char *type = link_type(e);
		if (!type)
			continue;
		Link *l = g_new0(Link, 1);
		g_autofree char *carrier = net_attr(e, "carrier"), *flags = net_attr(e, "flags");
		l->name = g_strdup(e);
		l->type = g_strdup(type);
		l->mac = net_attr(e, "address");
		l->gateway = g_strdup(g_hash_table_lookup(gw, e));
		l->up = flags && (g_ascii_strtoull(flags, NULL, 16) & IFF_UP);
		l->carrier = !g_strcmp0(carrier, "1");
		l->addresses = g_ptr_array_new_with_free_func(g_free);
		for (struct ifaddrs *i = ifa; i; i = i->ifa_next) {
			char text[INET6_ADDRSTRLEN];
			if (strcmp(i->ifa_name, e) || !i->ifa_addr || !i->ifa_netmask)
				continue;
			const guint8 *mask;
			gsize n;
			if (i->ifa_addr->sa_family == AF_INET) {
				inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, text, sizeof text);
				mask = (guint8 *)&((struct sockaddr_in *)i->ifa_netmask)->sin_addr;
				n = 4;
			} else if (i->ifa_addr->sa_family == AF_INET6) {
				struct in6_addr *in6 = &((struct sockaddr_in6 *)i->ifa_addr)->sin6_addr;
				if (IN6_IS_ADDR_LINKLOCAL(in6))
					continue;
				inet_ntop(AF_INET6, in6, text, sizeof text);
				mask = (guint8 *)&((struct sockaddr_in6 *)i->ifa_netmask)->sin6_addr;
				n = 16;
			} else
				continue;
			int bits = 0;
			for (gsize k = 0; k < n; k++)
				bits += __builtin_popcount(mask[k]);
			g_ptr_array_add(l->addresses, g_strdup_printf("%s/%d", text, bits));
		}
		g_ptr_array_add(a, l);
	}
	if (ifa)
		freeifaddrs(ifa);
	return a;
}

/* --- iwd --- */

static GDBusProxy *iwd_find(const char *iface)
{
	GDBusProxy *found = NULL;
	if (!iwd)
		return NULL;
	GList *objs = g_dbus_object_manager_get_objects(iwd);
	for (GList *o = objs; o; o = o->next) {
		GDBusInterface *i = g_dbus_object_get_interface(o->data, iface);
		if (i && !found)
			found = G_DBUS_PROXY(i);
		else
			g_clear_object(&i);
	}
	g_list_free_full(objs, g_object_unref);
	return found;
}

static char *proxy_string(GDBusProxy *p, const char *prop)
{
	g_autoptr(GVariant) v = p ? g_dbus_proxy_get_cached_property(p, prop) : NULL;
	return v && (g_variant_is_of_type(v, G_VARIANT_TYPE_STRING) || g_variant_is_of_type(v, G_VARIANT_TYPE_OBJECT_PATH))
		? g_variant_dup_string(v, NULL) : NULL;
}

static gboolean proxy_bool(GDBusProxy *p, const char *prop)
{
	g_autoptr(GVariant) v = p ? g_dbus_proxy_get_cached_property(p, prop) : NULL;
	return v && g_variant_is_of_type(v, G_VARIANT_TYPE_BOOLEAN) && g_variant_get_boolean(v);
}

static GDBusProxy *iwd_at(const char *path, const char *iface)
{
	GDBusInterface *i = iwd ? g_dbus_object_manager_get_interface(iwd, path, iface) : NULL;
	return i ? G_DBUS_PROXY(i) : NULL;
}

typedef struct { char *path; guint strength; } Net;
static GArray *nets; /* what the last scan found, strongest first */

static guint strength_of(gint16 centi_dbm)
{
	/* -50 dBm and better is full, -90 nothing */
	return (guint)CLAMP((centi_dbm / 100 + 90) * 100 / 40, 1, 100);
}

static void clear_net(gpointer n)
{
	g_free(((Net *)n)->path);
}

static void got_networks(GObject *o, GAsyncResult *res, gpointer unused)
{
	g_autoptr(GVariant) v = g_dbus_proxy_call_finish(G_DBUS_PROXY(o), res, NULL);
	g_array_set_size(nets, 0);
	if (v) {
		g_autoptr(GVariantIter) it = NULL;
		const char *path;
		gint16 s;
		g_variant_get(v, "(a(on))", &it);
		while (g_variant_iter_next(it, "(&on)", &path, &s)) {
			Net n = { g_strdup(path), strength_of(s) };
			g_array_append_val(nets, n);
		}
	}
	refresh();
	emit("Network", "WifiChanged", NULL);
}

static void fetch_networks(void)
{
	g_autoptr(GDBusProxy) st = iwd_find(IWD ".Station");
	if (st)
		g_dbus_proxy_call(st, "GetOrderedNetworks", NULL, 0, 5000, NULL, got_networks, NULL);
	else {
		g_array_set_size(nets, 0);
		refresh();
		emit("Network", "WifiChanged", NULL);
	}
}

static Debounce nets_soon;

/* The preference survives a restart; the radio's own state does not. */
static void apply_wifi_preference(void)
{
	g_autofree char *want = conf_get(STATE, "wifi");
	g_autoptr(GDBusProxy) dev = iwd_find(IWD ".Device");
	if (dev && !g_strcmp0(want, "off") && proxy_bool(dev, "Powered"))
		g_dbus_proxy_call(dev, "org.freedesktop.DBus.Properties.Set",
				  g_variant_new("(ssv)", IWD ".Device", "Powered", g_variant_new_boolean(FALSE)), 0, 5000, NULL, NULL, NULL);
}

static void iwd_props(GDBusObjectManagerClient *m, GDBusObjectProxy *o, GDBusProxy *p, GVariant *changed, char **inv, gpointer u)
{
	const char *iface = g_dbus_proxy_get_interface_name(p);
	if (!strcmp(iface, IWD ".Station") || !strcmp(iface, IWD ".KnownNetwork") || !strcmp(iface, IWD ".Device"))
		debounce(&nets_soon, 100, fetch_networks);
}

static void iwd_objects(GDBusObjectManager *m, GDBusObject *o, gpointer u)
{
	apply_wifi_preference();
	debounce(&nets_soon, 200, fetch_networks);
}

/* iwd asks an agent for the passphrase of a network that is being connected to. */
static struct { Call *call; char *path, *passphrase; } connecting;

static void agent_call(GDBusConnection *b, const char *sender, const char *path, const char *iface, const char *method,
		       GVariant *args, GDBusMethodInvocation *inv, gpointer u)
{
	const char *net;
	g_autofree char *owner = iwd ? g_dbus_object_manager_client_get_name_owner(G_DBUS_OBJECT_MANAGER_CLIENT(iwd)) : NULL;
	if (g_strcmp0(sender, owner)) { /* nobody but iwd gets a passphrase */
		g_dbus_method_invocation_return_dbus_error(inv, IWD ".Agent.Error.Canceled", "Not for you");
		return;
	}
	if (strcmp(method, "RequestPassphrase")) {
		if (!strcmp(method, "Release") || !strcmp(method, "Cancel"))
			g_dbus_method_invocation_return_value(inv, NULL);
		else
			g_dbus_method_invocation_return_dbus_error(inv, IWD ".Agent.Error.Canceled", "Not supported");
		return;
	}
	g_variant_get(args, "(&o)", &net);
	/* A hidden network has no object path until iwd creates one for the connection. */
	gboolean match = !connecting.path || !g_strcmp0(net, connecting.path);
	if (connecting.call && connecting.passphrase && *connecting.passphrase && match)
		g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", connecting.passphrase));
	else
		g_dbus_method_invocation_return_dbus_error(inv, IWD ".Agent.Error.Canceled", "No passphrase");
}

static void register_agent(void)
{
	static guint id;
	static const char xml[] =
		"<node><interface name='" IWD ".Agent'><method name='Release'/>"
		"<method name='RequestPassphrase'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
		"<method name='RequestPrivateKeyPassphrase'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
		"<method name='RequestUserNameAndPassword'><arg type='o' direction='in'/><arg type='s' direction='out'/><arg type='s' direction='out'/></method>"
		"<method name='RequestUserPassword'><arg type='o' direction='in'/><arg type='s' direction='in'/><arg type='s' direction='out'/></method>"
		"<method name='Cancel'><arg type='s' direction='in'/></method></interface></node>";
	static const GDBusInterfaceVTable vt = { agent_call, NULL, NULL, { 0 } };
	if (!id) {
		GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(xml, NULL);
		id = g_dbus_connection_register_object(bus, AGENT_PATH, info->interfaces[0], &vt, NULL, NULL, NULL);
	}
	g_dbus_connection_call(bus, IWD, "/net/connman/iwd", IWD ".AgentManager", "RegisterAgent", g_variant_new("(o)", AGENT_PATH), NULL, 0,
			       5000, NULL, NULL, NULL);
}

static void iwd_owner(GObject *m, GParamSpec *ps, gpointer u)
{
	g_autofree char *owner = g_dbus_object_manager_client_get_name_owner(G_DBUS_OBJECT_MANAGER_CLIENT(m));
	if (owner)
		register_agent();
	iwd_objects(NULL, NULL, NULL);
}

static void iwd_ready(GObject *o, GAsyncResult *res, gpointer u)
{
	g_autoptr(GError) error = NULL;
	iwd = g_dbus_object_manager_client_new_finish(res, &error);
	if (!iwd) {
		g_warning("iwd: %s", error->message);
		return;
	}
	g_signal_connect(iwd, "interface-proxy-properties-changed", G_CALLBACK(iwd_props), NULL);
	g_signal_connect(iwd, "object-added", G_CALLBACK(iwd_objects), NULL);
	g_signal_connect(iwd, "object-removed", G_CALLBACK(iwd_objects), NULL);
	g_signal_connect(iwd, "notify::name-owner", G_CALLBACK(iwd_owner), NULL);
	iwd_owner(G_OBJECT(iwd), NULL, NULL);
}

/* --- the summary --- */

static void refresh(void)
{
	g_autoptr(GPtrArray) a = links();
	g_autoptr(GDBusProxy) st = iwd_find(IWD ".Station"), dev = iwd_find(IWD ".Device");
	g_autofree char *stst = proxy_string(st, "State"), *netpath = proxy_string(st, "ConnectedNetwork"), *ssid = NULL;
	const Link *best = NULL;
	gboolean connecting_now = stst && (!strcmp(stst, "connecting") || !strcmp(stst, "roaming")), address = FALSE, carrier = FALSE, wifi = dev != NULL;
	for (guint i = 0; i < a->len; i++) {
		const Link *l = g_ptr_array_index(a, i);
		wifi |= !strcmp(l->type, "wifi");
		carrier |= l->carrier;
		address |= l->addresses->len > 0;
		if (l->gateway && (!best || !strcmp(l->type, "ethernet")))
			best = l;
	}
	guint strength = 0;
	if (netpath && stst && !strcmp(stst, "connected")) {
		g_autoptr(GDBusProxy) n = iwd_at(netpath, IWD ".Network");
		ssid = proxy_string(n, "Name");
		for (guint i = 0; i < nets->len; i++)
			if (!strcmp(g_array_index(nets, Net, i).path, netpath))
				strength = g_array_index(nets, Net, i).strength;
	}
	gboolean online = best != NULL;
	prop_set("Network", "State", g_variant_new_string(online ? "online" : address ? "limited" : connecting_now || carrier ? "connecting" : "offline"));
	prop_set("Network", "PrimaryType", g_variant_new_string(best ? best->type : ssid ? "wifi" : ""));
	prop_set("Network", "HasWifi", g_variant_new_boolean(wifi));
	prop_set("Network", "WifiEnabled", g_variant_new_boolean(proxy_bool(dev, "Powered")));
	prop_set("Network", "Ssid", g_variant_new_string(ssid ? ssid : ""));
	prop_set("Network", "Strength", g_variant_new_uint32(strength));
	static gboolean was;
	if (online && !was)
		network_online();
	was = online;
}

static GVariant *device_list(void);

static void links_changed(void)
{
	/* The kernel also tells of every router advertisement that only prolongs what there is. */
	static GVariant *told;
	GVariant *now = g_variant_ref_sink(device_list());
	refresh();
	if (told && g_variant_equal(told, now)) {
		g_variant_unref(now);
		return;
	}
	g_clear_pointer(&told, g_variant_unref);
	told = now;
	emit("Network", "DevicesChanged", NULL);
}

static gboolean on_netlink(gint fd, GIOCondition cond, gpointer u)
{
	char buf[16384];
	/* What changed does not matter, only that something did. */
	while (recv(fd, buf, sizeof buf, MSG_DONTWAIT) > 0 || errno == ENOBUFS)
		errno = 0;
	debounce(&soon, 200, links_changed);
	return G_SOURCE_CONTINUE;
}

/* --- static addresses: a marked block in dhcpcd.conf --- */

#define MARK "# andesited: "

/* dhcpcd.conf without the block of a device; the settings of that block are returned through the pointers. */
static char *conf_without(const char *dev, char **address, char **gateway, char **dns)
{
	g_autofree char *t = read_text(DHCPCD_CONF), *begin = g_strconcat(MARK, dev, NULL);
	g_auto(GStrv) lines = g_strsplit(t ? t : "", "\n", -1);
	GString *s = g_string_new(NULL);
	gboolean in = FALSE;
	for (char **l = lines; *l; l++) {
		if (!strcmp(*l, begin)) {
			in = TRUE;
			continue;
		}
		if (in && !strcmp(*l, MARK "end")) {
			in = FALSE;
			continue;
		}
		if (!in) {
			if (l[1] || **l)
				g_string_append_printf(s, "%s\n", *l);
		} else if (g_str_has_prefix(*l, "static ip_address=") && address)
			*address = g_strdup(*l + strlen("static ip_address="));
		else if (g_str_has_prefix(*l, "static routers=") && gateway)
			*gateway = g_strdup(*l + strlen("static routers="));
		else if (g_str_has_prefix(*l, "static domain_name_servers=") && dns) {
			g_free(*dns);
			*dns = g_strdup(*l + strlen("static domain_name_servers="));
		}
	}
	return g_string_free(s, FALSE);
}

static gboolean is_ipv4(const char *s)
{
	struct in_addr in;
	return inet_pton(AF_INET, s, &in) == 1;
}

static gboolean is_ip(const char *s)
{
	struct in6_addr in;
	return is_ipv4(s) || inet_pton(AF_INET6, s, &in) == 1;
}

static gboolean is_cidr(const char *s)
{
	g_auto(GStrv) p = g_strsplit(s, "/", 2);
	guint64 bits;
	return p[0] && p[1] && is_ipv4(p[0]) && g_ascii_string_to_unsigned(p[1], 10, 1, 32, &bits, NULL);
}

static void set_addressing(Call *c)
{
	const char *dev, *address = "", *gateway = "";
	g_autoptr(GVariant) conf = NULL;
	g_autofree const char **dns = NULL;
	g_autoptr(GError) error = NULL;
	gboolean dhcp = TRUE;
	g_variant_get(c->args, "(&s@a{sv})", &dev, &conf);
	g_variant_lookup(conf, "dhcp", "b", &dhcp);
	g_variant_lookup(conf, "address", "&s", &address);
	g_variant_lookup(conf, "gateway", "&s", &gateway);
	g_variant_lookup(conf, "dns", "^a&s", &dns);
	if (!valid_iface_name(dev) || !link_type(dev)) {
		call_fail(c, ERR_INVALID, "There is no such network device");
		return;
	}
	if (!dhcp && !is_cidr(address)) {
		call_fail(c, ERR_INVALID, "The address must look like 192.168.1.20/24");
		return;
	}
	if (*gateway && !is_ipv4(gateway)) {
		call_fail(c, ERR_INVALID, "The gateway is not an IPv4 address");
		return;
	}
	if (dns && g_strv_length((char **)dns) > 4) {
		call_fail(c, ERR_INVALID, "Too many name servers");
		return;
	}
	for (int i = 0; dns && dns[i]; i++)
		if (!is_ip(dns[i])) {
			call_fail(c, ERR_INVALID, "%s is not the address of a name server", g_utf8_validate(dns[i], -1, NULL) ? dns[i] : "That");
			return;
		}
	g_autofree char *rest = conf_without(dev, NULL, NULL, NULL);
	GString *s = g_string_new(rest);
	gboolean has_dns = dns && dns[0];
	if (!dhcp || has_dns) {
		g_string_append_printf(s, MARK "%s\ninterface %s\n", dev, dev);
		if (!dhcp) {
			g_string_append_printf(s, "static ip_address=%s\n", address);
			if (*gateway)
				g_string_append_printf(s, "static routers=%s\n", gateway);
		}
		if (has_dns) {
			g_autofree char *list = g_strjoinv(" ", (char **)dns);
			g_string_append_printf(s, "static domain_name_servers=%s\n", list);
		}
		g_string_append(s, MARK "end\n");
	}
	gboolean ok = write_atomic(DHCPCD_CONF, s->str, s->len, 0644, &error);
	g_string_free(s, TRUE);
	if (!ok) {
		call_fail(c, ERR_FAILED, "%s", error->message);
		return;
	}
	/* Reads the configuration again and applies it to this device. */
	RUN(NULL, run_answers_call, c, "dhcpcd", "--rebind", dev);
}

/* --- methods --- */

static GVariant *name_servers(void)
{
	g_autofree char *t = read_text("/etc/resolv.conf");
	g_auto(GStrv) lines = g_strsplit(t ? t : "", "\n", -1);
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE_STRING_ARRAY);
	for (char **l = lines; *l; l++) {
		char ns[64];
		if (sscanf(*l, "nameserver %63s", ns) == 1 && is_ip(ns))
			g_variant_builder_add(&b, "s", ns);
	}
	return g_variant_ref_sink(g_variant_builder_end(&b));
}

static GVariant *device_list(void)
{
	g_autoptr(GPtrArray) a = links();
	g_autoptr(GVariant) dns = name_servers();
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < a->len; i++) {
		const Link *l = g_ptr_array_index(a, i);
		g_autofree char *address = NULL, *override = NULL, *rest = conf_without(l->name, &address, NULL, &override);
		g_autofree char *speed = net_attr(l->name, "speed");
		g_auto(GStrv) servers = g_strsplit_set(override ? override : "", " \t", -1);
		GVariantBuilder configured;
		g_variant_builder_init(&configured, G_VARIANT_TYPE_STRING_ARRAY);
		for (char **s = servers; *s; s++)
			if (is_ip(*s))
				g_variant_builder_add(&configured, "s", *s);
		gint64 mbit = speed ? g_ascii_strtoll(speed, NULL, 10) : 0;
		GVariantBuilder as;
		g_variant_builder_init(&as, G_VARIANT_TYPE_STRING_ARRAY);
		for (guint j = 0; j < l->addresses->len; j++)
			g_variant_builder_add(&as, "s", g_ptr_array_index(l->addresses, j));
		g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
		dict_add(&b, "name", g_variant_new_string(l->name));
		dict_add(&b, "type", g_variant_new_string(l->type));
		dict_add(&b, "state", g_variant_new_string(l->gateway ? "online" : l->addresses->len ? "limited" : l->carrier ? "connecting" : "offline"));
		dict_add(&b, "mac", g_variant_new_string(l->mac ? l->mac : ""));
		dict_add(&b, "addresses", g_variant_builder_end(&as));
		dict_add(&b, "gateway", g_variant_new_string(l->gateway ? l->gateway : ""));
		dict_add(&b, "dns", dns); /* effective system resolver, not a device override */
		dict_add(&b, "configured_dns", g_variant_builder_end(&configured));
		dict_add(&b, "dhcp", g_variant_new_boolean(!address));
		dict_add(&b, "speed", g_variant_new_uint32(mbit > 0 ? (guint32)mbit : 0));
		g_variant_builder_close(&b);
	}
	return g_variant_builder_end(&b);
}

static void list_devices(Call *c)
{
	call_return(c, g_variant_new("(@aa{sv})", device_list()));
}

/* Failures of iwd in words. */
static void iwd_failed(Call *c, GError *error)
{
	g_autofree char *name = g_dbus_error_get_remote_error(error);
	const char *e = name && g_str_has_prefix(name, IWD ".") ? name + strlen(IWD ".") : "";
	if (!strcmp(e, "InProgress") || !strcmp(e, "Busy"))
		call_fail(c, ERR_BUSY, "Wi-Fi is busy, try again in a moment");
	else if (!strcmp(e, "NotConnected"))
		call_return(c, NULL);
	else if (!strcmp(e, "NoAgent") || !strcmp(e, "Aborted"))
		call_fail(c, ERR_FAILED, "This network needs a password");
	else if (!strcmp(e, "InvalidFormat"))
		call_fail(c, ERR_INVALID, "Wi-Fi passwords have 8 to 63 characters");
	else if (!strcmp(e, "NotFound"))
		call_fail(c, ERR_FAILED, "The network was not found");
	else if (!strcmp(e, "NotConfigured"))
		call_fail(c, ERR_UNAVAILABLE, "This network needs a certificate profile, see iwd.network(5)");
	else if (!strcmp(e, "Failed"))
		call_fail(c, ERR_FAILED, "Could not connect. Is the password right?");
	else
		call_fail(c, ERR_FAILED, "Wi-Fi did not answer as expected");
}

static void iwd_done(GObject *o, GAsyncResult *res, gpointer call)
{
	g_autoptr(GError) error = NULL;
	g_autoptr(GVariant) v = g_dbus_proxy_call_finish(G_DBUS_PROXY(o), res, &error);
	debounce(&nets_soon, 100, fetch_networks);
	if (v)
		call_return(call, NULL);
	else
		iwd_failed(call, error);
}

static GDBusProxy *station_arg(Call *c)
{
	GDBusProxy *st = iwd_find(IWD ".Station");
	if (!st) {
		g_autoptr(GDBusProxy) dev = iwd_find(IWD ".Device");
		call_fail(c, ERR_UNAVAILABLE, dev ? "Wi-Fi is turned off" : "There is no Wi-Fi adapter");
	}
	return st;
}

static void scan_wifi(Call *c)
{
	g_autoptr(GDBusProxy) st = station_arg(c);
	if (!st)
		return;
	if (proxy_bool(st, "Scanning"))
		call_return(c, NULL);
	else
		g_dbus_proxy_call(st, "Scan", NULL, 0, 10000, NULL, iwd_done, c);
}

static void list_wifi(Call *c)
{
	GVariantBuilder b;
	g_variant_builder_init(&b, G_VARIANT_TYPE("aa{sv}"));
	for (guint i = 0; i < nets->len; i++) {
		Net *n = &g_array_index(nets, Net, i);
		g_autoptr(GDBusProxy) p = iwd_at(n->path, IWD ".Network");
		g_autofree char *name = proxy_string(p, "Name"), *type = proxy_string(p, "Type"), *known = proxy_string(p, "KnownNetwork");
		if (!name)
			continue;
		g_variant_builder_open(&b, G_VARIANT_TYPE_VARDICT);
		dict_add(&b, "ssid", g_variant_new_string(name));
		dict_add(&b, "strength", g_variant_new_uint32(n->strength));
		dict_add(&b, "security", g_variant_new_string(type ? type : "psk"));
		dict_add(&b, "known", g_variant_new_boolean(known != NULL));
		dict_add(&b, "connected", g_variant_new_boolean(proxy_bool(p, "Connected")));
		g_variant_builder_close(&b);
	}
	call_return(c, g_variant_new("(aa{sv})", &b));
}

static gboolean valid_ssid(const char *s)
{
	gsize n = strlen(s);
	return n > 0 && n <= 32;
}

static void connected(GObject *o, GAsyncResult *res, gpointer call)
{
	wipe(connecting.passphrase);
	g_clear_pointer(&connecting.passphrase, g_free);
	g_clear_pointer(&connecting.path, g_free);
	connecting.call = NULL;
	iwd_done(o, res, call);
}

static void forgotten(GObject *o, GAsyncResult *res, gpointer network)
{
	g_autoptr(GDBusProxy) p = network;
	g_autoptr(GVariant) r = g_dbus_proxy_call_finish(G_DBUS_PROXY(o), res, NULL);
	g_dbus_proxy_call(p, "Connect", NULL, 0, 60000, NULL, connected, connecting.call);
}

static void connect_wifi(Call *c)
{
	const char *ssid, *pass;
	g_variant_get(c->args, "(&s&s)", &ssid, &pass);
	if (!valid_ssid(ssid)) {
		call_fail(c, ERR_INVALID, "Not the name of a Wi-Fi network");
		return;
	}
	if (*pass && (strlen(pass) < 8 || strlen(pass) > 63 || strpbrk(pass, "\n\r"))) {
		call_fail(c, ERR_INVALID, "Wi-Fi passwords have 8 to 63 characters");
		return;
	}
	if (connecting.call) {
		call_fail(c, ERR_BUSY, "Already connecting to a network");
		return;
	}
	g_autoptr(GDBusProxy) st = station_arg(c);
	if (!st)
		return;
	for (guint i = 0; i < nets->len; i++) {
		Net *n = &g_array_index(nets, Net, i);
		g_autoptr(GDBusProxy) p = iwd_at(n->path, IWD ".Network");
		g_autofree char *name = proxy_string(p, "Name"), *type = proxy_string(p, "Type"), *known = proxy_string(p, "KnownNetwork");
		if (g_strcmp0(name, ssid))
			continue;
		if (!g_strcmp0(type, "8021x") && !known) {
			call_fail(c, ERR_UNAVAILABLE, "This network needs a certificate profile, see iwd.network(5)");
			return;
		}
		if (!g_strcmp0(type, "psk") && !known && !*pass) {
			call_fail(c, ERR_FAILED, "This network needs a password");
			return;
		}
		connecting.call = c;
		connecting.path = g_strdup(n->path);
		connecting.passphrase = g_strdup(pass);
		if (known && *pass) { /* a new password replaces the stored one */
			g_autoptr(GDBusProxy) k = iwd_at(known, IWD ".KnownNetwork");
			if (k) {
				g_dbus_proxy_call(k, "Forget", NULL, 0, 3000, NULL, forgotten, g_steal_pointer(&p));
				refresh();
				return;
			}
		}
		g_dbus_proxy_call(p, "Connect", NULL, 0, 60000, NULL, connected, c);
		refresh();
		return;
	}
	/* Not in the list: perhaps it hides its name. iwd asks for the passphrase
	 * with the object path of the hidden network it creates, so match any. */
	connecting.call = c;
	g_clear_pointer(&connecting.path, g_free);
	connecting.passphrase = g_strdup(pass);
	g_dbus_proxy_call(st, "ConnectHiddenNetwork", g_variant_new("(s)", ssid), 0, 60000, NULL, connected, c);
}

static void disconnect_wifi(Call *c)
{
	g_autoptr(GDBusProxy) st = station_arg(c);
	if (st)
		g_dbus_proxy_call(st, "Disconnect", NULL, 0, 10000, NULL, iwd_done, c);
}

static void forget_wifi(Call *c)
{
	const char *ssid;
	g_variant_get(c->args, "(&s)", &ssid);
	GList *objs = iwd ? g_dbus_object_manager_get_objects(iwd) : NULL;
	g_autoptr(GDBusProxy) found = NULL;
	for (GList *o = objs; o; o = o->next) {
		g_autoptr(GDBusInterface) i = g_dbus_object_get_interface(o->data, IWD ".KnownNetwork");
		g_autofree char *name = i ? proxy_string(G_DBUS_PROXY(i), "Name") : NULL;
		if (!found && !g_strcmp0(name, ssid))
			found = G_DBUS_PROXY(g_steal_pointer(&i));
	}
	g_list_free_full(objs, g_object_unref);
	if (found)
		g_dbus_proxy_call(found, "Forget", NULL, 0, 10000, NULL, iwd_done, c);
	else
		call_fail(c, ERR_INVALID, "This network is not known");
}

static void set_wifi_enabled(Call *c)
{
	gboolean on;
	g_autoptr(GError) error = NULL;
	g_variant_get(c->args, "(b)", &on);
	g_autoptr(GDBusProxy) dev = iwd_find(IWD ".Device");
	if (!dev) {
		call_fail(c, ERR_UNAVAILABLE, "There is no Wi-Fi adapter");
		return;
	}
	if (!conf_set(STATE, "wifi", on ? "on" : "off", &error))
		g_warning("%s", error->message);
	g_dbus_proxy_call(dev, "org.freedesktop.DBus.Properties.Set", g_variant_new("(ssv)", IWD ".Device", "Powered", g_variant_new_boolean(on)),
			  0, 10000, NULL, iwd_done, c);
}

void network_init(void)
{
	static const Method m[] = {
		{ "Network", "ListDevices", FREE, list_devices }, { "Network", "ScanWifi", FREE, scan_wifi },
		{ "Network", "ListWifi", FREE, list_wifi }, { "Network", "ConnectWifi", FREE, connect_wifi },
		{ "Network", "DisconnectWifi", FREE, disconnect_wifi }, { "Network", "ForgetWifi", FREE, forget_wifi },
		{ "Network", "SetWifiEnabled", FREE, set_wifi_enabled }, { "Network", "SetAddressing", ADMIN, set_addressing }, { 0 }
	};
	struct sockaddr_nl sa = { .nl_family = AF_NETLINK,
				  .nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR | RTMGRP_IPV4_ROUTE | RTMGRP_IPV6_ROUTE };
	methods_add(m);
	nets = g_array_new(FALSE, TRUE, sizeof(Net));
	g_array_set_clear_func(nets, clear_net);
	int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_NONBLOCK | SOCK_CLOEXEC, NETLINK_ROUTE);
	if (fd >= 0 && !bind(fd, (struct sockaddr *)&sa, sizeof sa))
		g_unix_fd_add(fd, G_IO_IN | G_IO_ERR, on_netlink, NULL);
	else
		g_warning("no network events: %m");
	watch_path("/etc/resolv.conf", links_changed); /* dhcpcd writes it after the last of those events */
	refresh();
	g_dbus_object_manager_client_new(bus, G_DBUS_OBJECT_MANAGER_CLIENT_FLAGS_DO_NOT_AUTO_START, IWD, "/", NULL, NULL, NULL, NULL, iwd_ready, NULL);
}
