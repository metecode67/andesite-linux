/*
 * notify-send: sends a desktop notification. Takes the common options of the
 * libnotify tool of the same name:
 *
 *   notify-send [-a APP] [-u low|normal|critical] [-t MS] [-i ICON]
 *               [-r ID] [-p] [-h TYPE:NAME:VALUE]... SUMMARY [BODY]
 */
#include <basu/sd-bus.h>
#include <errno.h>
#include <getopt.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_HINTS = 16 };

static int usage(void)
{
	fputs("usage: notify-send [-a app] [-u low|normal|critical] [-t ms] [-i icon] [-r id] [-p]\n"
	      "                   [-h type:name:value]... summary [body]\n", stderr);
	return 2;
}

/* D-Bus uses a uint32 replacement ID and an int32 timeout in milliseconds. */
static int number(const char *s, int64_t min, int64_t max, int64_t *out)
{
	char *end;
	errno = 0;
	long long v = strtoll(s, &end, 10);
	if (errno || end == s || *end || v < min || v > max)
		return 0;
	*out = v;
	return 1;
}

static int add_hint(sd_bus_message *m, char *spec)
{
	char *name = strchr(spec, ':'), *value = name ? strchr(name + 1, ':') : NULL;
	if (!value)
		return -1;
	*name++ = 0, *value++ = 0;
	if (!strcmp(spec, "int"))
		return sd_bus_message_append(m, "{sv}", name, "i", atoi(value));
	if (!strcmp(spec, "byte"))
		return sd_bus_message_append(m, "{sv}", name, "y", atoi(value));
	if (!strcmp(spec, "boolean"))
		return sd_bus_message_append(m, "{sv}", name, "b", !strcmp(value, "true"));
	if (!strcmp(spec, "string"))
		return sd_bus_message_append(m, "{sv}", name, "s", value);
	return -1;
}

int main(int argc, char **argv)
{
	static const struct option longs[] = {
		{"app-name", 1, NULL, 'a'}, {"urgency", 1, NULL, 'u'}, {"expire-time", 1, NULL, 't'},
		{"icon", 1, NULL, 'i'}, {"replace-id", 1, NULL, 'r'}, {"print-id", 0, NULL, 'p'},
		{"hint", 1, NULL, 'h'}, {0, 0, NULL, 0}};
	const char *app = "notify-send", *icon = "";
	char *hints[MAX_HINTS];
	int nhints = 0, urgency = 1, timeout = -1, print = 0, c;
	uint32_t id = 0;
	int64_t value;
	while ((c = getopt_long(argc, argv, "a:u:t:i:r:ph:", longs, NULL)) != -1)
		switch (c) {
		case 'a': app = optarg; break;
		case 'u':
			if (!strcmp(optarg, "low")) urgency = 0;
			else if (!strcmp(optarg, "normal")) urgency = 1;
			else if (!strcmp(optarg, "critical")) urgency = 2;
			else return usage();
			break;
		case 't':
			if (!number(optarg, -1, INT32_MAX, &value))
				return usage();
			timeout = (int)value;
			break;
		case 'i': icon = optarg; break;
		case 'r':
			if (!number(optarg, 0, UINT32_MAX, &value))
				return usage();
			id = (uint32_t)value;
			break;
		case 'p': print = 1; break;
		case 'h':
			if (nhints == MAX_HINTS)
				return usage();
			hints[nhints++] = optarg;
			break;
		default: return usage();
		}
	if (argc - optind < 1 || argc - optind > 2)
		return usage();
	const char *summary = argv[optind], *body = argc - optind == 2 ? argv[optind + 1] : "";

	sd_bus *bus = NULL;
	sd_bus_message *m = NULL, *reply = NULL;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	int r = sd_bus_open_user(&bus);
	if (r < 0)
		goto fail;
	r = sd_bus_message_new_method_call(bus, &m, "org.freedesktop.Notifications", "/org/freedesktop/Notifications",
	                                   "org.freedesktop.Notifications", "Notify");
	if (r < 0 || (r = sd_bus_message_append(m, "susssas", app, id, icon, summary, body, 0)) < 0 ||
	    (r = sd_bus_message_open_container(m, 'a', "{sv}")) < 0 ||
	    (r = sd_bus_message_append(m, "{sv}", "urgency", "y", urgency)) < 0)
		goto fail;
	for (int i = 0; i < nhints; i++)
		if (add_hint(m, hints[i]) < 0) {
			fputs("notify-send: a hint is TYPE:NAME:VALUE, with int, byte, boolean or string\n", stderr);
			return 2;
		}
	if ((r = sd_bus_message_close_container(m)) < 0 || (r = sd_bus_message_append(m, "i", timeout)) < 0 ||
	    (r = sd_bus_call(bus, m, 0, &err, &reply)) < 0 || (r = sd_bus_message_read(reply, "u", &id)) < 0)
		goto fail;
	if (print)
		printf("%u\n", id);
	return 0;
fail:
	fprintf(stderr, "notify-send: %s\n", err.message ? err.message : strerror(-r));
	return 1;
}
