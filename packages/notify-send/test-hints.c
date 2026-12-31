/* Exercise the values passed on to basu, without requiring a running daemon. */
#define main notify_main
#include "notify.c"
#undef main
#undef NDEBUG
#include <assert.h>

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
	return 0;
}
