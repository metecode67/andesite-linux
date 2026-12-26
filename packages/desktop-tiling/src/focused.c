/* desktop-focused: reads "swaymsg -t get_tree -r", prints the focused window's area as grim wants it. */
#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>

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

int main(void)
{
	struct json_object *tree = json_object_from_fd_ex(0, 256);
	return tree && visit(tree) ? 0 : 1;
}
