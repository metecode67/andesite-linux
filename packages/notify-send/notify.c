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
#include <strings.h>

enum { MAX_HINTS = 16 };

static int usage(void)
{
	fputs("usage: notify-send [-a app] [-u low|normal|critical] [-t ms] [-i icon] [-r id] [-p]\n"
	      "                   [-h type:name:value]... summary [body]\n", stderr);
	return 2;
}

static int number(const char *s, int base, int64_t min, int64_t max, int64_t *out)
{
	char *end;
	errno = 0;
	long long v = strtoll(s, &end, base);
	if (errno || end == s || *end || v < min || v > max)
		return 0;
	*out = v;
	return 1;
}

struct hint {
	const char *name, *signature;
	union {
		int32_t number;
		const char *string;
	} value;
};

/* Validate options before opening the bus. Only the first two colons are
 * separators: a string value may be empty or contain more colons. */
static int parse_hint(char *spec, struct hint *hint)
{
	char *name = strchr(spec, ':'), *value = name ? strchr(name + 1, ':') : NULL;
	int64_t n;

	if (!value || value == name + 1)
		return 0;
	*name++ = 0, *value++ = 0;
	hint->name = name;
	if (!strcasecmp(spec, "string")) {
		hint->signature = "s";
		hint->value.string = value;
		return 1;
	}
	if (!strcasecmp(spec, "int")) {
		hint->signature = "i";
		if (!number(value, 10, INT32_MIN, INT32_MAX, &n))
			return 0;
	} else if (!strcasecmp(spec, "byte")) {
		hint->signature = "y";
		int base = !strncasecmp(value, "0x", 2) ? 16 : 10;
		if (!number(value, base, 0, UINT8_MAX, &n))
			return 0;
	} else if (!strcasecmp(spec, "boolean")) {
		hint->signature = "b";
		if (!strcasecmp(value, "true"))
			n = 1;
		else if (!strcasecmp(value, "false"))
			n = 0;
		else if (*value && value[strspn(value, "0123456789")] == '\0')
			n = value[strspn(value, "0")] != '\0';
		else
			return 0;
	} else
		return 0;
	hint->value.number = (int32_t)n;
	return 1;
}

static int add_hint(sd_bus_message *m, const struct hint *hint)
{
	if (*hint->signature == 's')
		return sd_bus_message_append(m, "{sv}", hint->name, "s", hint->value.string);
	return sd_bus_message_append(m, "{sv}", hint->name, hint->signature, hint->value.number);
}

/* The D-Bus hints map must have unique keys. Explicit hints override -u,
 * and the last repeated hint wins as in libnotify. All options are already
 * validated; with MAX_HINTS entries, scanning for a later key is bounded. */
static int append_hints(sd_bus_message *m, int urgency, const struct hint *hints, int n)
{
	int r = sd_bus_message_open_container(m, 'a', "{sv}");
	if (r < 0)
		return r;
	int i;
	for (i = 0; i < n; i++)
		if (!strcmp(hints[i].name, "urgency"))
			break;
	if (i == n && (r = sd_bus_message_append(m, "{sv}", "urgency", "y", urgency)) < 0)
		return r;
	for (i = 0; i < n; i++) {
		int j = i + 1;
		while (j < n && strcmp(hints[i].name, hints[j].name))
			j++;
		if (j == n && (r = add_hint(m, &hints[i])) < 0)
			return r;
	}
	return sd_bus_message_close_container(m);
}

int main(int argc, char **argv)
{
	static const struct option longs[] = {
		{"app-name", 1, NULL, 'a'}, {"urgency", 1, NULL, 'u'}, {"expire-time", 1, NULL, 't'},
		{"icon", 1, NULL, 'i'}, {"replace-id", 1, NULL, 'r'}, {"print-id", 0, NULL, 'p'},
		{"hint", 1, NULL, 'h'}, {0, 0, NULL, 0}};
	const char *app = "notify-send", *icon = "";
	struct hint hints[MAX_HINTS];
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
			if (!number(optarg, 10, -1, INT32_MAX, &value))
				return usage();
			timeout = (int)value;
			break;
		case 'i': icon = optarg; break;
		case 'r':
			if (!number(optarg, 10, 0, UINT32_MAX, &value))
				return usage();
			id = (uint32_t)value;
			break;
		case 'p': print = 1; break;
		case 'h':
			if (nhints == MAX_HINTS)
				return usage();
			if (!parse_hint(optarg, &hints[nhints])) {
				fputs("notify-send: expected TYPE:NAME:VALUE with a valid int, byte, boolean or string value\n", stderr);
				return 2;
			}
			nhints++;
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
	    (r = append_hints(m, urgency, hints, nhints)) < 0 ||
	    (r = sd_bus_message_append(m, "i", timeout)) < 0 ||
	    (r = sd_bus_call(bus, m, 0, &err, &reply)) < 0 || (r = sd_bus_message_read(reply, "u", &id)) < 0)
		goto fail;
	if (print)
		printf("%u\n", id);
	return 0;
fail:
	fprintf(stderr, "notify-send: %s\n", err.message ? err.message : strerror(-r));
	return 1;
}
