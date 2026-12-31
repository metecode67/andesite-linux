/* Exercise the values passed on to basu, without requiring a running daemon. */
#define main notify_main
#include "notify.c"
#undef main
#undef NDEBUG
#include <assert.h>

/* Use basu itself to write, seal and read the map. No socket is opened. */
static void check_map(void)
{
	char inputs[][40] = {"byte:urgency:0", "boolean:transient:false", "int:counter:-2147483648",
		"string:body:a:b", "byte:urgency:2", "boolean:transient:TRUE", "byte:other:0xff",
		"int:changed:1", "string:changed:", "boolean:resident:00"};
	struct hint h[sizeof inputs / sizeof *inputs];
	for (size_t i = 0; i < sizeof inputs / sizeof *inputs; i++)
		assert(parse_hint(inputs[i], &h[i]));
	const char *keys[] = {"counter", "body", "urgency", "transient", "other", "changed", "resident"};
	const char *types[] = {"i", "s", "y", "b", "y", "s", "b"};
	sd_bus *bus = NULL;
	assert(sd_bus_new(&bus) >= 0);
	sd_bus_close(bus);
	for (int explicit = 0; explicit <= 1; explicit++) {
		sd_bus_message *m = NULL;
		assert(sd_bus_message_new_method_call(bus, &m, "org.freedesktop.Notifications",
			"/org/freedesktop/Notifications", "org.freedesktop.Notifications", "Notify") >= 0);
		assert(append_hints(m, 1, h, explicit ? (int)(sizeof h / sizeof *h) : 0) >= 0);
		assert(sd_bus_message_seal(m, 1, 0) >= 0);
		assert(sd_bus_message_rewind(m, 1) >= 0);
		assert(sd_bus_message_enter_container(m, 'a', "{sv}") > 0);
		size_t n = explicit ? sizeof keys / sizeof *keys : 1;
		for (size_t i = 0; i < n; i++) {
			const char *key, *type, *value;
			int32_t num;
			uint8_t byte;
			int boolean;
			assert(sd_bus_message_enter_container(m, 'e', "sv") > 0);
			assert(sd_bus_message_read(m, "s", &key) > 0);
			assert(sd_bus_message_peek_type(m, NULL, &type) > 0);
			assert(!strcmp(key, explicit ? keys[i] : "urgency"));
			assert(!strcmp(type, explicit ? types[i] : "y"));
			assert(sd_bus_message_enter_container(m, 'v', type) > 0);
			switch (*type) {
			case 'i':
				assert(sd_bus_message_read(m, "i", &num) > 0 && num == INT32_MIN);
				break;
			case 's':
				assert(sd_bus_message_read(m, "s", &value) > 0);
				assert(!strcmp(value, i == 1 ? "a:b" : ""));
				break;
			case 'y':
				assert(sd_bus_message_read(m, "y", &byte) > 0);
				assert(byte == (explicit ? (i == 2 ? 2 : 255) : 1));
				break;
			case 'b':
				assert(sd_bus_message_read(m, "b", &boolean) > 0 && boolean == (i == 3));
				break;
			default:
				assert(0);
			}
			assert(sd_bus_message_exit_container(m) >= 0);
			assert(sd_bus_message_exit_container(m) >= 0);
		}
		assert(sd_bus_message_enter_container(m, 'e', "sv") == 0);
		assert(sd_bus_message_exit_container(m) >= 0);
		sd_bus_message_unref(m);
	}
	sd_bus_unref(bus);
}

int main(void)
{
	struct { char text[40]; const char *sig; int32_t want; } cases[] = {
		{"boolean:test:1", "b", 1}, {"boolean:test:TRUE", "b", 1},
		{"boolean:test:00", "b", 0}, {"boolean:test:false", "b", 0},
		{"boolean:test:020", "b", 1},
		{"int:test:-2147483648", "i", INT32_MIN}, {"int:test:2147483647", "i", INT32_MAX},
		{"byte:test:0xff", "y", 255}, {"byte:test:09", "y", 9},
	};
	for (size_t i = 0; i < sizeof cases / sizeof *cases; i++) {
		struct hint h;
		assert(parse_hint(cases[i].text, &h));
		assert(strcmp(h.name, "test") == 0 && strcmp(h.signature, cases[i].sig) == 0);
		assert(h.value.number == cases[i].want);
	}
	char text[] = "string:test:a:b";
	struct hint h;
	assert(parse_hint(text, &h));
	assert(strcmp(h.signature, "s") == 0 && strcmp(h.value.string, "a:b") == 0);
	check_map();
	return 0;
}
