/* desktop-focused [output]: reads sway's JSON on stdin and prints what grim
 * wants. With no argument it walks "swaymsg -t get_tree -r" for the focused
 * window's area; with "output" it reads "swaymsg -t get_outputs -r" and prints
 * the focused output's name. */
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int get(struct json_object *o, const char *k)
{
	struct json_object *v;
	return json_object_object_get_ex(o, k, &v) ? json_object_get_int(v) : 0;
}

static int visit(struct json_object *n)
{
	struct json_object *v, *rect;
	if (json_object_object_get_ex(n, "focused", &v) && json_object_get_boolean(v) &&
	    json_object_object_get_ex(n, "rect", &rect)) {
		printf("%d,%d %dx%d\n", get(rect, "x"), get(rect, "y"), get(rect, "width"), get(rect, "height"));
		return 1;
	}
	static const char *const kids[] = {"nodes", "floating_nodes"};
	for (int k = 0; k < 2; k++)
		if (json_object_object_get_ex(n, kids[k], &v))
			for (size_t i = 0; i < json_object_array_length(v); i++)
				if (visit(json_object_array_get_idx(v, i)))
					return 1;
	return 0;
}

static int output_name(struct json_object *list)
{
	if (!json_object_is_type(list, json_type_array))
		return 0;
	for (size_t i = 0; i < json_object_array_length(list); i++) {
		struct json_object *o = json_object_array_get_idx(list, i), *v, *name;
		if (json_object_object_get_ex(o, "focused", &v) && json_object_get_boolean(v) &&
		    json_object_object_get_ex(o, "name", &name) && json_object_is_type(name, json_type_string)) {
			puts(json_object_get_string(name));
			return 1;
		}
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct json_object *j = json_object_from_fd_ex(0, 256);
	if (!j)
		return 1;
	int ok = argc > 1 && !strcmp(argv[1], "output") ? output_name(j) : visit(j);
	json_object_put(j);
	return ok ? 0 : 1;
}
