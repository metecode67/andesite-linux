/*
 * buttons: draws the title bar buttons of the labwc theme.
 *
 *   buttons OUTPUT-DIRECTORY RRGGBB-ACTIVE RRGGBB-INACTIVE
 */
#include <cairo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SIZE = 64 };

static void iconify(cairo_t *c) { cairo_move_to(c, 21, 41); cairo_line_to(c, 43, 41); }
static void max(cairo_t *c) { cairo_rectangle(c, 22, 22, 20, 20); }
static void closex(cairo_t *c)
{
	cairo_move_to(c, 22, 22); cairo_line_to(c, 42, 42);
	cairo_move_to(c, 42, 22); cairo_line_to(c, 22, 42);
}
static void restore(cairo_t *c)
{
	cairo_rectangle(c, 20, 26, 17, 17);
	cairo_move_to(c, 26, 21); cairo_line_to(c, 43, 21); cairo_line_to(c, 43, 38);
}
static void menu(cairo_t *c)
{
	for (int y = 24; y <= 40; y += 8) {
		cairo_move_to(c, 22, y);
		cairo_line_to(c, 42, y);
	}
}

static const struct { const char *name; void (*draw)(cairo_t *); } buttons[] = {
	{"iconify", iconify}, {"max", max}, {"max_toggled", restore}, {"close", closex}, {"menu", menu}};

int main(int argc, char **argv)
{
	if (argc != 4) {
		fprintf(stderr, "usage: buttons OUTPUT-DIRECTORY RRGGBB-ACTIVE RRGGBB-INACTIVE\n");
		return 2;
	}
	for (int state = 0; state < 2; state++) {
		unsigned long rgb = strtoul(argv[2 + state], NULL, 16);
		for (size_t i = 0; i < sizeof buttons / sizeof *buttons; i++) {
			char path[4096];
			snprintf(path, sizeof path, "%s/%s-%s.png", argv[1], buttons[i].name, state ? "inactive" : "active");
			cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, SIZE, SIZE);
			cairo_t *c = cairo_create(s);
			cairo_set_line_width(c, 3.6);
			cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
			cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
			cairo_set_source_rgb(c, (rgb >> 16 & 255) / 255.0, (rgb >> 8 & 255) / 255.0, (rgb & 255) / 255.0);
			buttons[i].draw(c);
			cairo_stroke(c);
			cairo_destroy(c);
			cairo_status_t st = cairo_surface_write_to_png(s, path);
			cairo_surface_destroy(s);
			if (st) {
				fprintf(stderr, "buttons: %s: %s\n", path, cairo_status_to_string(st));
				return 1;
			}
		}
	}
	return 0;
}
